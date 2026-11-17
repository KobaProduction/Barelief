#pragma once

#include "graph_test_support.h"
#include <mir_native_runtime/registry.h>
#include <numbers>

namespace mir_classical_test {
namespace routes {
constexpr AubioGeometry geometry{1024,256,48000};
constexpr ClockContract audio_clock{"mir-audit",{2,375},geometry.rate};
constexpr ClockContract dynamics_clock{"mir-audit",{1,100},1600};

inline void annotate_port(domain::ProcessingPort& target,const native::PortDescription& schema,
                         ClockContract clock,const FrameLimits& limits){
    auto value=std::get<NumericContract>(target.contract.view());
    value.clock=clock;
    if(schema.name=="pcm" || schema.name=="samples")value.shape.axes[0]=Axis::Sample;
    if(schema.name=="phase")value.unit=NumericUnit::Radians;
    if(schema.name=="pitch")value.unit=NumericUnit::Hertz;
    target=port(target.id,target.direction==domain::PortDirection::Input,value,limits);
}

inline void annotate_ports(domain::ConfiguredProcessingNode& target,
                          const native::MethodDescription& method,ClockContract clock,const FrameLimits& limits){
    for(std::size_t i=0;i<target.inputs.size();++i)annotate_port(target.inputs[i],method.inputs[i],clock,limits);
    for(std::size_t i=0;i<target.outputs.size();++i)annotate_port(target.outputs[i],method.outputs[i],clock,limits);
}

inline domain::NodeId ingress_id(std::size_t input) noexcept {return 100+domain::NodeId(input);}

inline domain::NumericProcessingGraph definition(const domain::ConfiguredProcessingNode& target,Ratio interval){
    domain::NumericProcessingGraph graph;
    graph.graph_id="mir-audit-"+target.kind;
    graph.execution_interval=interval;
    for(std::size_t i=0;i<target.inputs.size();++i){
        domain::ConfiguredProcessingNode ingress;
        ingress.id=ingress_id(i);
        ingress.kind="NetworkInput";
        ingress.outputs={{0,domain::PortDirection::Output,target.inputs[i].contract}};
        graph.edges.push_back({ingress.id,target.id,0,target.inputs[i].id});
        graph.nodes.push_back(std::move(ingress));
    }
    graph.nodes.push_back(target);
    return graph;
}

template<class T>
bool equals(const NumericView& frame,std::size_t row,T expected) noexcept {
    T value{};
    if(load_element(frame,{0,row,0},value)!=Status::ok)return false;
    if constexpr(std::is_floating_point_v<T>)return value==expected || (std::isnan(value) && std::isnan(expected));
    return value==expected;
}

inline bool matches_vector(const NumericView& frame,std::span<const float> sequence) noexcept {
    if(frame.actual[0]!=sequence.size() || frame.actual[1]!=1)return false;
    for(std::size_t i=0;i<sequence.size();++i)if(!equals(frame,i,sequence[i]))return false;
    return true;
}

inline bool matches(const NumericView& frame,const native::Value& value) noexcept {
    if(const auto* scalar=std::get_if<float>(&value))return equals(frame,0,*scalar);
    if(const auto* scalar=std::get_if<std::uint32_t>(&value))return equals(frame,0,*scalar);
    if(const auto* sequence=std::get_if<std::vector<float>>(&value))return matches_vector(frame,*sequence);
    return false;
}

inline bool same_origin(const FrameStamp& frame,const FrameStamp& input) noexcept {
    return frame.source_sequence==input.source_sequence && frame.producer_epoch==input.producer_epoch &&
           frame.generation==input.generation && frame.timestamp_ticks==input.timestamp_ticks &&
           frame.has_sample_interval==input.has_sample_interval && frame.sample_begin==input.sample_begin &&
           frame.sample_count==input.sample_count;
}

struct Outputs {
    const domain::ConfiguredProcessingNode& target;
    const native::MethodDescription& method;
    const std::vector<native::Output>& expected;
    const FrameStamp& origin;
    std::array<bool,6> ready{};
    std::size_t emitted=0;
    bool failed=false;

    bool match_port(const NumericPortFrameView& event,std::size_t i) const noexcept {
        const auto* frame=std::get_if<NumericView>(&event.frame.payload);
        return frame && frame->contract && expected[i].name==method.outputs[i].name &&
            event.frame.stamp.available && same_origin(event.frame.stamp,origin) &&
            same_physical_contract(event.contract,target.outputs[i].contract.view()) &&
            matches(*frame,expected[i].value);
    }

    static void output(void* raw,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<Outputs*>(raw);
        if(event.identity.node!=self.target.id || event.direction!=domain::PortDirection::Output)return;
        if(event.status==Status::unavailable)return;
        const std::size_t i=event.identity.port;
        if(event.status!=Status::ok || i>=self.expected.size() || self.ready[i] || !self.match_port(event,i)){
            self.failed=true;
            return;
        }
        self.ready[i]=true;
        ++self.emitted;
    }
};

inline double changing_tones(double t,std::uint32_t rate) noexcept {
    constexpr std::array<double,6> frequencies{123,167,214,269,312,398};
    double sample=0;
    const double scale=rate<4000?.6:1.;
    for(std::size_t i=0;i<frequencies.size();++i){
        const double phase=scale*frequencies[i]*t+double(i+2)*12*t*t;
        const double envelope=.065+.017*std::sin(2*std::numbers::pi*(double(i)+2)*t);
        sample+=envelope*std::sin(2*std::numbers::pi*phase);
    }
    return sample;
}

inline float point(std::string_view field,std::size_t packet,std::size_t sample,std::size_t hop,std::uint32_t rate) noexcept {
    if(field=="novelty")return packet%6==3?.7f:.04f;
    if(field=="phase")return float(std::sin(.013*double(sample)+.071*double(packet)));
    const double value=changing_tones(double(packet*hop+sample)/double(rate),rate);
    if(field=="magnitude")return float(.4+std::abs(value));
    return float(value);
}

inline void populate(Buffers& buffers,const native::MethodDescription& method,std::size_t packet,
                     std::size_t hop,std::uint32_t rate){
    for(std::size_t lane=0;lane<buffers.in_data.size();++lane){
        auto& samples=buffers.in_data[lane];
        for(std::size_t i=0;i<samples.size();++i)samples[i]=point(method.inputs[lane].name,packet,i,hop,rate);
    }
}

inline FrameStamp stamp(std::size_t packet,std::size_t hop,std::uint64_t epoch){
    FrameStamp s;
    s.sequence=s.source_sequence=packet+1;
    s.producer_epoch=epoch;
    s.timestamp_ticks=std::int64_t(packet);
    s.sample_begin=std::int64_t(packet*hop);
    s.sample_count=hop;
    s.has_sample_interval=true;
    return s;
}

inline Status send(GraphExecutor& graph,const domain::ConfiguredProcessingNode& target,const Buffers& buffers,
                   std::size_t lane,const FrameStamp& origin,NumericRuntimeCallbacks callbacks) noexcept {
    const auto contract=std::get<NumericContract>(target.inputs[lane].contract.view());
    const auto& input=buffers.in[lane].value;
    const NumericView view{&contract,input.storage,input.planes,input.actual};
    return graph.process_numeric_ports(ingress_id(lane),0,{origin,view},{},callbacks);
}

inline void match_graph_packet(GraphExecutor& graph,const domain::ConfiguredProcessingNode& target,
                               const Buffers& buffers,const native::MethodDescription& method,
                               const native::Result& result,const FrameStamp& origin,bool reverse,
                               const std::size_t& allocations){
    check(result.error.code==native::Code::Ok && result.outputs.size()==method.outputs.size(),"cold output schema");
    check(result.outputs.size()<=6,"fixture maximum prepared outputs");
    Outputs capture{target,method,result.outputs,origin};
    const auto before=allocations;
    for(std::size_t n=0;n<target.inputs.size();++n){
        const auto lane=reverse?target.inputs.size()-n-1:n;
        check(send(graph,target,buffers,lane,origin,{Outputs::output,nullptr,nullptr,&capture})==Status::ok,"deliver payload through actual GraphExecutor");
        if(n+1<target.inputs.size())check(capture.emitted==0,"partial spectral packet must not publish");
    }
    check(!capture.failed && capture.emitted==result.outputs.size(),"complete graph payload, dtype, ports and timeline differ");
    check(before==allocations,"prepared graph execution allocated");
}

inline void graph_packet(GraphExecutor& graph,const domain::ConfiguredProcessingNode& target,Buffers& buffers,
                         native::Session& cold,const FrameStamp& origin,bool reverse,const std::size_t& allocations){
    const auto& method=cold.description();
    const auto event=method.mode==native::Mode::IndependentBatch?native::Event::BatchComplete:native::Event::Continue;
    const auto result=cold.execute(buffers.values(method),event,origin);
    match_graph_packet(graph,target,buffers,method,result,origin,reverse,allocations);
}

inline void reset_cold_route(native::Session& session,bool discontinuity) {
    const auto& schema=session.description();
    if(schema.mode==native::Mode::IndependentBatch){
        check(session.recreate().code==native::Code::Ok,"reopen independent source batch");
    }else if(discontinuity){
        const auto status=schema.native_reset==native::NativeReset::DelegateOnly?session.reset_native():session.recreate();
        check(status.code==native::Code::Ok,"match prepared operation reset with source lifetime");
    }
}

inline void session_packets(GraphExecutor& graph,const domain::ConfiguredProcessingNode& target,
                            native::Session& cold,ClockContract clock,std::size_t hop,std::size_t& allocations){
    Buffers buffers(target);
    for(std::size_t packet=0;packet<48;++packet){
        const bool restart=packet==24;
        reset_cold_route(cold,restart);
        auto time=stamp(packet,hop,packet<24?1:2);
        time.discontinuity=restart;
        populate(buffers,cold.description(),packet,hop,clock.sample_rate);
        graph_packet(graph,target,buffers,cold,time,packet%2!=0,allocations);
    }
    if(cold.description().mode==native::Mode::IndependentBatch)return;
    const auto eof=cold.execute({},native::Event::EndOfStream);
    check(eof.error.code==native::Code::Ok && eof.outputs.empty(),"cold EOF must not synthesize a frame");
}

inline void run(const native::Registry& catalogue,std::string_view kind,const NumericRuntimeProfile& p,
                const domain::ConfiguredProcessingNode& compressor,std::size_t& allocations){
    const bool dynamics=kind==compressor.kind;
    const auto clock=dynamics?dynamics_clock:audio_clock;
    const auto control=dynamics?native::Settings{{"sampleRate",std::int64_t(dynamics_clock.sample_rate)}}:settings(geometry);
    native::Session session;
    check(catalogue.open(kind,control,{4096,4096,8},session).code==native::Code::Ok,"open real registered source");
    auto target=dynamics?compressor:node(session.description(),p,geometry);
    annotate_ports(target,session.description(),clock,p.admission.frame);
    GraphExecutor graph(p);
    application::PreparedExecution prepared;
    check(graph.prepare_numeric(definition(target,clock.tick_seconds),{p.admission,p.resources},prepared)==Status::ok,"prepare graph route");
    check(graph.apply(std::move(prepared))==Status::ok,"activate graph route");
    session_packets(graph,target,session,clock,dynamics?16:geometry.hop,allocations);
}
}
}
