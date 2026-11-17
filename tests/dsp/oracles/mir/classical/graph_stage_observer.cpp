#include "graph_route_fixture.h"
#include "runner_request.h"
#include <mir_native_execution/reference_registry.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <numeric>

namespace {
namespace cli=mir_reference_cli;
using namespace mir_classical_test;
std::size_t allocations=0;

struct Geometry {
    std::size_t width;
    std::uint32_t rate;
    std::uint32_t hop;

    ClockContract clock() const {
        const auto divisor=std::gcd(hop,rate);
        return {"mir-stage-audit",{hop/divisor,rate/divisor},rate};
    }
};

Geometry geometry(const cli::Request& request,const cli::Action& primary){
    if(request.kind=="mir.aubio.peakpicker")return {1,44100,128};
    check(request.kind=="mir.silvet.compressor","source-backed prepared stage is unknown");
    check(primary.inputs.size()==1,"compressor expects one input");
    check(!std::get<native::Float32Vector>(primary.inputs.front().value).empty(),"empty source trigger");
    return {1,std::uint32_t(std::get<std::int64_t>(request.settings.at("sampleRate"))),1};
}

domain::ConfiguredProcessingNode node(const cli::Request& request,const native::MethodDescription& schema,
                                      const NumericRuntimeProfile& p,Geometry setup){
    domain::ConfiguredProcessingNode target;
    target.kind=schema.kind;
    target.id=1;
    auto& parameters=target.parameters.emplace<domain::TransformProcessingParameters>();
    for(const auto& [key,value]:request.settings){
        const auto literal=std::holds_alternative<float>(value)?NumericLiteral{double(std::get<float>(value))}
                                                              :NumericLiteral{std::get<std::int64_t>(value)};
        parameters.values.push_back({key,literal});
    }
    for(const auto& input:schema.inputs)
        target.inputs.push_back(port(target.inputs.size(),true,contract(input.type,setup.width),p.admission.frame));
    for(const auto& output:schema.outputs){
        const auto width=output.type==native::ValueType::Float32Vector?setup.width:1;
        target.outputs.push_back(port(target.outputs.size(),false,contract(output.type,width),p.admission.frame));
    }
    routes::annotate_ports(target,schema,setup.clock(),p.admission.frame);
    return target;
}

NumericRuntimeProfile audit_profile(){
    auto p=profile();
    p.resources.maximum.stack_bytes=256*1024;
    p.kernels={4096,1,4096,4096,4096};
    check(mir_native_execution::install_reference_graph_operations(p)==Status::ok,"install source graph operations");
    return p;
}

void bind_sample(Buffers& buffers,const cli::Action& action){
    check(action.inputs.size()==1,"prepared stage has one input");
    auto& frame=buffers.in_data.front();
    if(const auto* scalar=std::get_if<float>(&action.inputs.front().value)){
        check(frame.size()==1,"prepared scalar layout");
        frame.front()=*scalar;
    }else{
        const auto& samples=std::get<native::Float32Vector>(action.inputs.front().value);
        check(frame.size()==samples.size(),"prepared source input width differs");
        std::copy(samples.begin(),samples.end(),frame.begin());
    }
}

struct Stage {
    const Geometry setup;
    const NumericRuntimeProfile profile=audit_profile();
    domain::ConfiguredProcessingNode target;
    GraphExecutor graph{profile};
    Buffers buffers;
    native::Session& cold;
    native::Session& partition;
    std::size_t data_frames=0;
    std::size_t graph_packets=0;
    std::uint64_t epoch=1;
    std::size_t resets=0;
    bool restart=false;
    bool finished=false;

    Stage(const cli::Request& request,const cli::Action& first,native::Session& session,native::Session& chunked):
        setup(geometry(request,first)),target(node(request,session.description(),profile,setup)),
        buffers(target),cold(session),partition(chunked){
        // Network ingress keeps its physical packet clock. The independent graph
        // scheduler supports intervals of at least one millisecond.
        const auto cadence=target.kind=="mir.silvet.compressor"?Ratio{1,1000}:setup.clock().tick_seconds;
        const auto spec=routes::definition(target,cadence);
        application::PreparedExecution plan;
        check(graph.prepare_numeric(spec,{profile.admission,profile.resources},plan)==Status::ok,"prepare actual stage graph");
        check(graph.apply(std::move(plan))==Status::ok,"publish actual stage graph");
    }

    FrameStamp next(){
        auto time=routes::stamp(graph_packets++,setup.hop,epoch);
        time.discontinuity=restart;
        restart=false;
        return time;
    }

    void segment(float sample,float expected,const native::Result& full,bool first){
        buffers.in_data.front().front()=sample;
        const auto time=next();
        const auto observed=partition.execute(buffers.values(partition.description()),native::Event::Continue,time);
        check(observed.error.code==native::Code::Ok && observed.outputs.size()==2,"partitioned compressor shape");
        const auto& waveform=std::get<native::Float32Vector>(observed.outputs[0].value);
        check(waveform.size()==1 && waveform.front()==expected,"repartitioning changed the exact source waveform");
        if(first)check(std::get<float>(observed.outputs[1].value)==std::get<float>(full.outputs[1].value),
                       "chunk start gain changed on fixed-width graph route");
        routes::match_graph_packet(graph,target,buffers,partition.description(),observed,time,false,allocations);
    }

    void compressor(const cli::Action& action){
        const auto full=cold.execute(action.inputs,native::Event::Continue);
        check(full.error.code==native::Code::Ok && full.outputs.size()==2,"original compressor chunk result");
        const auto& inputs=std::get<native::Float32Vector>(action.inputs.front().value);
        const auto& outputs=std::get<native::Float32Vector>(full.outputs.front().value);
        check(inputs.size()==outputs.size(),"source compressor chunk width differs");
        for(std::size_t i=0;i<inputs.size();++i)segment(inputs[i],outputs[i],full,i==0);
    }

    void process(const cli::Action& action){
        if(target.kind=="mir.silvet.compressor")compressor(action);
        else {
            bind_sample(buffers,action);
            const auto time=next();
            const auto answer=cold.execute(action.inputs,native::Event::Continue,time);
            routes::match_graph_packet(graph,target,buffers,cold.description(),answer,time,false,allocations);
        }
        ++data_frames;
    }

    void restart_source(cli::ActionKind action){
        const auto status=action==cli::ActionKind::Reset?cold.reset_native():cold.recreate();
        check(status.code==native::Code::Ok,"restart registered source");
        if(target.kind=="mir.silvet.compressor")
            check(partition.reset_native().code==native::Code::Ok,"restart fixed-frame source before next input");
        ++epoch;
        ++resets;
        restart=true;
    }

    void advance(const cli::Action& action){
        check(!finished,"operand after source EOF");
        switch(action.kind){
            case cli::ActionKind::Continue:process(action);break;
            case cli::ActionKind::Reset:case cli::ActionKind::Recreate:
                restart_source(action.kind);
                break;
            case cli::ActionKind::EndOfStream:{
                const auto eof=cold.execute({},native::Event::EndOfStream);
                check(eof.error.code==native::Code::Ok && eof.outputs.empty(),"registered EOF");
                finished=true;
                break;
            }
            default:check(false,"stage fixture needs a continuing source");
        }
    }
};

void run(const cli::Request& request){
    std::shared_ptr<const native::Registry> registry;
    check(mir_native_execution::make_reference_registry(registry).code==native::Code::Ok,"create actual Registry");
    native::Session cold;
    check(registry->open(request.kind,request.settings,cli::execution_limits,cold).code==native::Code::Ok,"open actual source stage");
    native::Session partition;
    if(request.kind=="mir.silvet.compressor")
        check(registry->open(request.kind,request.settings,cli::execution_limits,partition).code==native::Code::Ok,
              "open same compressor at fixed Graph frame width");
    auto actions=request.actions();
    const auto first=cli::read_next_action(actions);
    check(first && first->kind==cli::ActionKind::Continue,"graph source starts with data");
    Stage stage(request,*first,cold,partition);
    stage.advance(*first);
    while(const auto next=cli::read_next_action(actions))stage.advance(*next);
    std::printf("PASS %s original_calls=%zu graph_packets=%zu restarts=%zu registry_eof=%d\n",
                request.kind.c_str(),stage.data_frames,stage.graph_packets,stage.resets,stage.finished);
}
}

void* operator new(std::size_t size){
    ++allocations;
    if(void* memory=std::malloc(size?size:1))return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {std::free(memory);}
void operator delete(void* memory,std::size_t) noexcept {std::free(memory);}

int main(int argc,char** argv){
    if(argc!=2)return 2;
    try {
        run(cli::Request(argv[1]));
        return 0;
    } catch(const std::exception& error){
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
}
