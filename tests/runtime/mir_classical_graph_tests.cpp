#include "mir_test_cases.h"
#include <algorithm>
#include <domain/graph/admission.h>
// Real B prepared operations via common MIR routing; hot allocation trap + cold parity.
#include "graph_test_support.h"
#include "graph_route_fixture.h"
#include <mir_classical_ports/gist/pipeline.h>
#include <native_kiss_backend.h>
#include <mir_native_execution/reference_registry.h>
#include <mir_graph_adapters/placement.h>
#include <iostream>
#include <new>
namespace {
std::size_t allocations=0;using namespace mir_classical_test;
void resources(const NumericOperationFactory& factory,const NumericOperationNodeView& node,const NumericOperationProfile& profile,const PreparedNumericOperation& operation){
    auto before=allocations;auto expected=factory.assess(node,profile);check(allocations==before && expected.supported,"pure prepared assessment");
    domain::ProcessingResources actual;check(operation.owned_resources(actual),"actual resource query");
    check(actual.plan_bytes<=expected.resources.plan_bytes && actual.scratch_bytes<=expected.resources.scratch_bytes && actual.stack_bytes<=expected.resources.stack_bytes,"actual fits admission");
}
void ordered_frames(PreparedNumericOperation& operation,native::Processor& cold,const native::MethodDescription& description,Buffers& buffers){
    for(std::size_t frame=0;frame<32;++frame){buffers.signal(frame);auto values=buffers.values(description);auto expected=cold.process(values,native::Event::Continue);
        auto before=allocations;check(operation.process(buffers.in,buffers.out,{})==Status::ok,"prepared source frame");check(allocations==before,"source process is allocation free");compare(expected,buffers);}
}
void reset_with_frame(PreparedNumericOperation& operation,Buffers& buffers){
    auto fresh=operation.clone();
    auto expected=buffers.out_data;
    const auto before=allocations;
    NumericOperationControl reset;
    reset.reset=true;
    fresh->reset();
    check(fresh->process(buffers.in,buffers.out,{})==Status::ok,"fresh prepared frame");
    for(std::size_t i=0;i<expected.size();++i)
        std::copy(buffers.out_data[i].begin(),buffers.out_data[i].end(),expected[i].begin());
    check(operation.process(buffers.in,buffers.out,reset)==Status::ok,"reset accepts accompanying frame");
    for(const auto& output:buffers.out)check(output.status==Status::ok,"reset publishes accompanying frame");
    check(expected==buffers.out_data,"reset frame matches fresh prepared output");
    check(operation.process({},buffers.out,reset)==Status::ok,"standalone reset succeeds");
    for(const auto& output:buffers.out)check(output.status==Status::unavailable,"standalone reset publishes no frame");
    check(allocations==before,"reset and frame do not allocate");
}
void lifecycle(PreparedNumericOperation& operation,Buffers& buffers){
    auto clone=operation.clone();auto expected=buffers.out_data;auto before=allocations;
    check(clone->copy_state_from(operation)==Status::ok,"prepared compatible state transfer");
    check(operation.process(buffers.in,buffers.out,{})==Status::ok,"source continues after state transfer");
    for(std::size_t i=0;i<expected.size();++i)std::copy(buffers.out_data[i].begin(),buffers.out_data[i].end(),expected[i].begin());
    check(clone->process(buffers.in,buffers.out,{})==Status::ok,"copied state processes");
    check(expected==buffers.out_data,"copied semantic state continues bit exactly");
    clone->reset();check(clone->process({},buffers.out,{NumericOperationEvent::EndOfStream})==Status::ok,"EOF has no fabricated source frame");
    check(allocations==before,"state copy/process/reset/EOF allocate nothing");
    reset_with_frame(operation,buffers);
}
void one(const NumericOperationFactory& factory,const mir_graph_adapters::OperationRegistration& r,const native::Factory& source,const NumericRuntimeProfile& profile){
    auto d=source.describe(r.kind);auto n=node(d,profile);auto resolved=numeric_operation_node(n);
    std::shared_ptr<const NumericOperationDescriptor> descriptor;check(factory.describe(resolved,descriptor)==Status::ok,"common graph routing describes source");
    std::unique_ptr<PreparedNumericOperation> operation;check(factory.prepare(descriptor,numeric_operation_profile(profile),operation)==Status::ok,"common graph routing prepares source");
    resources(factory,resolved,numeric_operation_profile(profile),*operation);auto cold=source.create(r.kind,settings());Buffers buffers(n);ordered_frames(*operation,*cold,d,buffers);lifecycle(*operation,buffers);
}
void all(){
    auto p=profile();auto registrations=mir_classical_graph::aubio_registrations();
    for(const auto* kind:{"mir.aubio.pitch.yin","mir.aubio.onset.energy","mir.aubio.spectral_whitening"})
        check(std::any_of(registrations.begin(),registrations.end(),[&](const auto& entry){return entry.kind==kind;}),
              kind);
    check(mir_graph_adapters::install_mir_operations(p,registrations)==Status::ok,"install into unchanged common numeric runtime");
    auto native_entries=mir_classical_bindings::aubio_registrations();for(const auto& r:registrations)one(*p.operation_factory,r,*native_entries.front().factory,p);
}
domain::ConfiguredProcessingNode compressor_node(const NumericRuntimeProfile& p) {
    auto audio=contract(native::ValueType::Float32Vector,16);
    auto gain=contract(native::ValueType::Float32,1);
    audio.clock=gain.clock={"audio",{1,100},1600};
    domain::ConfiguredProcessingNode n;
    n.id=2;n.kind="mir.silvet.compressor";
    n.parameters=domain::TransformProcessingParameters{{{"sampleRate",NumericLiteral{std::int64_t(1600)}}}};
    n.inputs={port(0,true,audio,p.admission.frame)};
    n.outputs={port(0,false,audio,p.admission.frame),port(1,false,gain,p.admission.frame)};
    return n;
}
void compare_compressor(PreparedNumericOperation& prepared,native::Session& cold,Buffers& buffers) {
    for(std::size_t frame=0;frame<6;++frame){
        buffers.signal(frame);
        const std::array input{native::NamedValue{"samples",buffers.in_data[0]}};
        const auto expected=cold.execute(input,native::Event::Continue);
        check(expected.error.code==native::Code::Ok,"cold compressor frame");
        const auto before=allocations;
        check(prepared.process(buffers.in,buffers.out,{})==Status::ok,"prepared compressor frame");
        check(allocations==before,"prepared compressor allocation free");
        compare(expected.outputs,buffers);
    }
}
struct GraphCapture {
    std::size_t published=0;
    static void output(void* raw,const NumericPortFrameView& event) {
        if(event.identity.node!=2 || event.status!=Status::ok)return;
        auto& self=*static_cast<GraphCapture*>(raw);
        if(event.identity.port==1){
            float gain=0;
            const auto& numeric=std::get<NumericView>(event.frame.payload);
            check(load_element(numeric,{0,0,0},gain)==Status::ok && gain==1.f,"first prepared graph gain");
        }
        ++self.published;
    }
};
domain::NumericProcessingGraph compressor_graph(const domain::ConfiguredProcessingNode& n) {
    domain::ConfiguredProcessingNode ingress;
    ingress.id=1;ingress.kind="NetworkInput";
    ingress.outputs={{0,domain::PortDirection::Output,n.inputs[0].contract}};
    domain::NumericProcessingGraph graph;
    graph.graph_id="mir-reference-compressor";graph.execution_interval={1,100};
    graph.nodes={std::move(ingress),n};graph.edges={{1,2,0,0}};
    return graph;
}
void compressor_graph_frame(GraphExecutor& executor,const domain::ConfiguredProcessingNode& node,Buffers& buffers,
                            std::uint64_t sequence,bool discontinuity) {
    const auto& input=buffers.in.front().value;
    const auto contract=std::get<NumericContract>(node.inputs.front().contract.view());
    const NumericView delivered{&contract,input.storage,input.planes,input.actual};
    FrameStamp stamp;
    stamp.sequence=stamp.source_sequence=sequence;
    stamp.producer_epoch=1;
    stamp.discontinuity=discontinuity;
    GraphCapture captured;
    const auto before=allocations;
    check(executor.process_numeric_ports(1,{stamp,delivered},{},{GraphCapture::output,nullptr,nullptr,&captured})
        ==Status::ok && captured.published==2,"real compressor graph publishes both outputs");
    check(allocations==before,"compressor graph frame allocates nothing");
}
void prepare_compressor_graph(NumericRuntimeProfile p,const domain::ConfiguredProcessingNode& n) {
    p.kernels={1024,1,4096,4096,4096};
    auto graph=compressor_graph(n);
    GraphExecutor executor(p);application::PreparedExecution prepared;
    check(executor.prepare_numeric(graph,{p.admission,p.resources},prepared)==Status::ok,"real compressor graph prepares");
    check(executor.apply(std::move(prepared))==Status::ok,"real compressor graph applies");
    Buffers buffers(n);
    buffers.signal(1);
    compressor_graph_frame(executor,n,buffers,1,false);
    compressor_graph_frame(executor,n,buffers,2,true);
    graph.nodes.back().kind="mir.silvet.unknown";
    check(executor.prepare_numeric(graph,{p.admission,p.resources},prepared)!=Status::ok,"unknown MIR kind fails profile admission");
    p.operation_factory.reset();
    GraphExecutor stock(p);
    check(stock.prepare_numeric(compressor_graph(n),{p.admission,p.resources},prepared)!=Status::ok,"stock profile lacks MIR");
}
void compressor_port_order(const NumericRuntimeProfile& p,domain::ConfiguredProcessingNode n) {
    std::swap(n.outputs[0],n.outputs[1]);
    const auto resolved=numeric_operation_node(n);
    check(!p.operation_factory->assess(resolved,numeric_operation_profile(p)).supported,"reversed compressor descriptors fail assessment");
}
void compressor_refuses_changed_channel(const NumericRuntimeProfile& p,domain::ConfiguredProcessingNode n) {
    auto audio=std::get<NumericContract>(n.outputs.front().contract.view());
    const std::uint32_t other_channel=audio.channel_order[0]+1;
    audio.channel_order=std::span(&other_channel,1);
    n.outputs.front()=port(0,false,audio,p.admission.frame);
    GraphExecutor executor(p);
    application::PreparedExecution prepared;
    check(executor.prepare_numeric(compressor_graph(n),{p.admission,p.resources},prepared)!=Status::ok,
          "matching audio storage cannot disguise changed output channel identity");
}
void compressor() {
    auto p=profile();
    p.resources.maximum.stack_bytes=128*1024;
    check(mir_native_execution::install_reference_graph_operations(p)==Status::ok,"install reference Graph operations");
    const auto n=compressor_node(p);
    prepare_compressor_graph(p,n);
    compressor_port_order(p,n);
    compressor_refuses_changed_channel(p,n);
    const auto resolved=numeric_operation_node(n);
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    std::unique_ptr<PreparedNumericOperation> operation;
    check(p.operation_factory->describe(resolved,descriptor)==Status::ok,"describe opted-in compressor");
    check(p.operation_factory->prepare(descriptor,numeric_operation_profile(p),operation)==Status::ok,"prepare opted-in compressor");
    resources(*p.operation_factory,resolved,numeric_operation_profile(p),*operation);
    std::shared_ptr<const native::Registry> registry;
    check(mir_native_execution::make_reference_registry(registry).code==native::Code::Ok,"open typed reference registry");
    native::Session session;
    check(registry->open(n.kind,{{"sampleRate",std::int64_t(1600)}},{256,256,8},session).code==native::Code::Ok,"open cold compressor");
    Buffers buffers(n);
    compare_compressor(*operation,session,buffers);
    lifecycle(*operation,buffers);
}
Status validate_placement(const NumericRuntimeProfile& profile,const domain::ConfiguredProcessingNode& node) {
    domain::ResolvedProcessingNode resolved;
    check(bool(domain::resolve_processing_node(node,profile.admission,resolved)),"canonical explicit extension resolves");
    return PreparedGraph::validate_numeric_extension(resolved,profile);
}
void authored_pitch_contract(const NumericRuntimeProfile& p,domain::ConfiguredProcessingNode pitch) {
    check(bool(domain::derive_processing_node_contracts(pitch,p.admission)),"explicit extension contracts survive ordinary editor derivation");
    auto& fields=std::get<domain::TransformProcessingParameters>(pitch.parameters).values;
    for(auto& field:fields)if(field.key=="sample_rate")field.value=NumericLiteral{std::uint64_t(44100)};
    check(validate_placement(p,pitch)!=Status::ok,"known PCM sample rate cannot contradict pitch setting");
    for(auto& field:fields)if(field.key=="sample_rate")field.value=NumericLiteral{std::uint64_t(48000)};
    fields.push_back({"unit",std::string("midi")});
    check(validate_placement(p,pitch)!=Status::ok,"MIDI does not publish Hertz-labelled pitch");
}
void authored_mir_placements() {
    auto p=profile();
    p.admission.frame.max_elements=4096;
    check(mir_native_execution::install_reference_graph_operations(p)==Status::ok,"prepared reference profile");
    const domain::NodeFactorySettings settings;
    domain::ConfiguredProcessingNode source;
    check(bool(domain::make_processing_node("AudioSource",0,p.admission,source,settings)),"stock PCM editor contract");
    auto pcm=source.outputs.front();
    pcm.direction=domain::PortDirection::Input;
    const mir_graph_adapters::OperationPlacement placement{settings,pcm,p.admission};
    for(const auto& entry:mir_native_execution::reference_prepared_registrations()){
        if(!entry.placement_default)continue;
        domain::ConfiguredProcessingNode created;
        check(entry.placement_default(entry.kind,placement,created),"source owner prepares default DTO");
        check(validate_placement(p,created)==Status::ok,"declared default fits its source and graph metadata policy");
        if(entry.musical_analysis)authored_pitch_contract(p,created);
    }
}
void prepared_routes() {
    auto p=profile();
    p.resources.maximum.stack_bytes=256*1024;
    p.kernels={4096,1,4096,4096,4096};
    check(mir_native_execution::install_reference_graph_operations(p)==Status::ok,"install actual reference graph profile");
    std::shared_ptr<const native::Registry> catalogue;
    check(mir_native_execution::make_reference_registry(catalogue).code==native::Code::Ok,"make actual native registry");
    const auto compressor=compressor_node(p);
    const auto& registrations=mir_native_execution::reference_prepared_registrations();
    check(!registrations.empty(),"graph registry must contain prepared routes");
    std::size_t failures=0;
    for(const auto& route:registrations){
        try{
            routes::run(*catalogue,route.kind,p,compressor,allocations);
            std::printf("PASS %s profile=prepared graph_frames=48 restart=true\n",route.kind.c_str());
        }catch(const std::exception& error){
            ++failures;
            std::fprintf(stderr,"FAIL %s: %s\n",route.kind.c_str(),error.what());
        }
    }
    check(failures==0,"one or more prepared routes failed");
}
void gist_borrowing(){
    using Pipeline=mir_classical_ports::gist::Pipeline<float>;using Factory=mir_fourier::NativeFourierBackendFactory;
    static_assert(std::is_constructible_v<Pipeline,int,int,const Factory&>);
    static_assert(!std::is_constructible_v<Pipeline,int,int,const Factory&&>);
    auto factory=mir_fourier::make_native_kiss_backend(128);Pipeline pipeline(64,48000,*factory);
    std::vector<float> pcm(64,.1f);check(pipeline.process(pcm),"valid borrowed provider processes");
    pipeline.setAudioFrameSize(128);pcm.resize(128);check(pipeline.process(pcm),"valid provider survives source resize");
    pipeline.setAudioFrameSize(64);pcm.resize(64);check(pipeline.process(pcm),"source resize remains supported");
}
}
void* operator new(std::size_t n){++allocations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept {std::free(p);}void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc,argv,{
        {"--aubio-prepared-lifecycle", all},
        {"--silvet-graph-and-port-order", compressor},
        {"--source-owned-placement", authored_mir_placements},
        {"--prepared-routes", prepared_routes},
        {"--gist-borrowed-provider", gist_borrowing},
    });
}
