// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_adapted_reference_graphs.h>
#include <dataflow_runtime/runtime.h>
#include <dataflow_runtime/numeric_operation_binding.h>
#include <rhythm_graph_adapters/profile.h>
#include <rhythm_graph_adapters/btrack_composition.h>
#include <speex_backend.h>
#include <sinc_backend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <string_view>

namespace adapted_test {
using namespace signal_contracts;using namespace domain;using namespace dataflow_runtime;
inline std::size_t allocations=0;
inline void check(bool ok,const char* why,std::source_location where=std::source_location::current()) {
    if(!ok){std::fprintf(stderr,"FAIL adapted aubio/BTrack %u: %s\n",where.line(),why);std::exit(1);}
}
inline NumericRuntimeProfile profile() {
    constexpr FrameLimits frames{1,1048576,4194304,1048576,4096,65536};
    NumericRuntimeProfile p{{256,1024,64,128,4194304,16777216,frames},
        {{33554432,67108864,67108864,1048576},0,268435456},{1048576,8,4194304,4194304,4194304},{true,true,true}};
    p.music_enabled=true;p.experimental_resampling_enabled=true;p.resampler_backend=&desktop_resampling::speex_backend_factory();
    p.analysis_frame_node=10002;
    return rhythm_graph_adapters::with_reference_operations(std::move(p),{},
        {&desktop_resampling::sinc_backend_factory(),[](const auto*){}});
}
template<class View> inline float number(const View& v,std::size_t i=0) {
    float result=0;check(load_element(v,{0,i,0},result)==Status::ok,"read Float32");return result;
}
template<class T> std::uint64_t integer_bits(const NumericView& v) {
    T x=0;check(load_element(v,{},x)==Status::ok,"integer event value");return std::uint64_t(x);
}
inline std::uint64_t scalar_bits(const NumericView& v) {
    switch(v.contract->dtype){
    case DType::Float32:return std::bit_cast<std::uint32_t>(number(v));
    case DType::UInt8:return integer_bits<std::uint8_t>(v);
    case DType::UInt32:return integer_bits<std::uint32_t>(v);
    case DType::UInt64:return integer_bits<std::uint64_t>(v);
    default:return integer_bits<std::int64_t>(v);
    }
}
struct Seen {
    std::array<std::uint64_t,2048> onset_hash{},aubio_hash{},tracker_hash{},event_hash{};
    std::array<FrameStamp,2048> stamps{};
    std::array<std::uint64_t,2048> frame_tickets{};
    std::array<float,2048> pcm_energy{};
    std::size_t frames=0,onsets=0,aubio_frames=0,decisions=0,comb=0,schedules=0,tatums=0;
    std::string_view phase="initial";
    float last_bpm=0,last_confidence=0,last_aubio_bpm=0,previous_pcm_energy=0;
    bool energy=false,positive_energy=false,expect_aubio_extent=true,context_ready=false;
    void pcm(const NumericView& v) {
        float sum=0;for(std::size_t i=0;i<v.actual[0];++i){const auto x=number(v,i);sum+=x*x;}
        pcm_energy[frames]=positive_energy?std::max(0.f,sum-previous_pcm_energy):sum;previous_pcm_energy=sum;
    }
    void report_causal(const NumericPortFrameView& event) const {
        std::fprintf(stderr,"phase=%.*s callback=%d/%u ticket=%llu last_pcm_ticket=%llu pcm_frames=%zu causal_sequence=%llu producer=%llu sample=%lld\n",
            int(phase.size()),phase.data(),int(event.identity.node),unsigned(event.identity.port),
            static_cast<unsigned long long>(event.causal_ticket),static_cast<unsigned long long>(frames?frame_tickets[frames-1]:0),frames,
            static_cast<unsigned long long>(event.causal_frame.sequence),static_cast<unsigned long long>(event.causal_frame.producer_epoch),
            static_cast<long long>(event.causal_frame.sample_begin));
    }
    std::size_t source_frame(const NumericPortFrameView& event) const {
        const auto end=frame_tickets.begin()+frames;
        const auto ticket=std::lower_bound(frame_tickets.begin(),end,event.causal_ticket);
        const bool matched=ticket!=end && *ticket==event.causal_ticket;
        if(!matched)report_causal(event);
        check(matched,"family publication matches its own PCM frame");
        return std::size_t(ticket-frame_tickets.begin());
    }
    void onset(const NumericPortFrameView& e,const NumericView& v) {
        check(onsets<onset_hash.size(),"bounded evidence");const auto x=number(v);
        if(energy){const auto expected=pcm_energy[source_frame(e)];
            check(std::abs(x-expected)<=1e-4f*std::max(1.f,expected),"BTrack energy/positive difference uses UNWINDOWED PCM");}
        onset_hash[onsets++]=std::bit_cast<std::uint32_t>(x);check(e.frame.stamp.has_sample_interval,"ODF preserves source extent");
    }
    void scalar(const NumericPortFrameView& e,const NumericView& v) {
        if(e.identity.node==13000 && e.identity.port==0)onset(e,v);
        if(e.identity.node==12001 && !e.identity.port){check(e.frame.stamp.has_sample_interval==expect_aubio_extent,"descriptor optional source extent");
            aubio_hash[aubio_frames++]=std::bit_cast<std::uint32_t>(number(v));}
        if(e.identity.node==13005 && e.identity.port==1){last_bpm=number(v);tracker_hash[decisions++]=std::bit_cast<std::uint32_t>(last_bpm);}
        if(e.identity.node==13005 && e.identity.port==8)context_ready=integer_bits<std::uint8_t>(v)!=0;
        aubio_scalar(e,v);
    }
    void aubio_scalar(const NumericPortFrameView& e,const NumericView& v) {
        if(e.identity.node==12004 && e.identity.port==2)schedules+=integer_bits<std::uint8_t>(v);
        if(e.identity.node==12009 && e.identity.port==5)last_confidence=number(v);
        if(e.identity.node==12009 && e.identity.port==4)last_aubio_bpm=number(v);
        if(e.identity.node==12009 && e.identity.port==8){std::uint32_t x=0;check(load_element(v,{},x)==Status::ok,"tatum poll");tatums+=x!=0;}
    }
    void event(const NumericPortFrameView& e,const NumericView& v) {
        if(e.identity.node!=12004 && e.identity.node!=12009 && e.identity.node!=13005)return;
        check(e.frame.stamp.has_sample_interval==(e.identity.node==13005 || expect_aubio_extent),"family event optional source extent");
        const auto key=(std::uint64_t(e.identity.node)<<16)|e.identity.port;
        event_hash[source_frame(e)]+=((key*1099511628211ull)^scalar_bits(v))*1099511628211ull;
    }
    void record_pcm(const NumericPortFrameView& e,const NumericView& v) {
        if(e.frame.stamp.discontinuity)previous_pcm_energy=0;
        check(frames<stamps.size(),"bounded frames");
        const bool increasing=e.causal_ticket && (!frames || e.causal_ticket>frame_tickets[frames-1]);
        if(!increasing)report_causal(e);
        check(increasing,"PCM causal tickets remain strictly increasing through lifecycle changes");
        pcm(v);frame_tickets[frames]=e.causal_ticket;stamps[frames++]=e.frame.stamp;
    }
    void restarted_history(const NumericPortFrameView& e,const NumericView& v) {
        if(!e.frame.stamp.discontinuity)return;
        if(e.identity.node!=12010 && e.identity.node!=13001)return;
        if(e.identity.node==13001 && e.identity.port!=0)return;
        if(e.frame.stamp.sample_begin!=200000 && e.frame.stamp.epoch!=2)return;
        for(std::size_t i=0;i<v.actual[0];++i)check(number(v,i)<.00011f,"gap/epoch cannot retain prior history values");
    }
    static void output(void* user,const NumericPortFrameView& e) {
        if(e.direction!=PortDirection::Output || !e.frame.stamp.available)return;
        check(e.status==Status::ok,"available result status");auto& s=*static_cast<Seen*>(user);const auto& v=std::get<NumericView>(e.frame.payload);
        if(e.identity.node==10003 && !e.identity.port)s.record_pcm(e,v);
        if(e.identity.node==13004 && !e.identity.port)++s.comb;
        if(v.contract->shape.rank==Rank::Vector)s.restarted_history(e,v);
        if(v.contract->shape.rank==Rank::Scalar){s.scalar(e,v);s.event(e,v);}
    }
};
inline void default_point_stamps(examples::Builder& b) {
    for(auto& node:b.graph.nodes){
        auto* parameters=std::get_if<TransformProcessingParameters>(&node.parameters);if(!parameters)continue;
        std::erase_if(parameters->values,[](const auto& setting){return setting.key=="preserve_source_extent";});
    }
}
struct Fixture {
    rhythm_frontend::Profile frontend;
    NumericProcessingGraph graph;NumericContract input;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    Seen seen;std::uint64_t sequence=0,epoch=1,producer_epoch=1;std::int64_t position=0;
    std::array<float,4096> ingress{};
    void (*observer)(void*,const NumericPortFrameView&)=nullptr;void* observer_user=nullptr;
    static void observe(void* user,const NumericPortFrameView& event) {
        auto& f=*static_cast<Fixture*>(user);Seen::output(&f.seen,event);if(f.observer)f.observer(f.observer_user,event);
    }
    Fixture(unsigned a=1,unsigned b=6,rhythm_frontend::Profile f={},std::uint32_t rate=36000,bool extent=true,bool observer=false):frontend(f) {
        auto builder=rhythm_frontend::make(f,rate);aubio_adapted::Config ac;ac.method=rhythm_graph_adapters::preset::AubioDescriptor(a);
        btrack_adapted::Config bc;bc.method=rhythm_graph_adapters::preset::BTrackDescriptor(b);
        aubio_adapted::append(builder,rhythm_frontend::endpoints(),f,ac);btrack_adapted::append(builder,rhythm_frontend::endpoints(),f,bc);
        if(!extent)default_point_stamps(builder);seen.expect_aubio_extent=extent;
        if(observer)rhythm_frontend::append_compact_observer(builder,rhythm_frontend::endpoints(),f);
        graph=builder.finish();input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
        prepare_graph();seen.energy=b<2;seen.positive_energy=b==1;
    }
    explicit Fixture(NumericProcessingGraph standalone,const NumericRuntimeProfile& runtime=profile()):graph(std::move(standalone)) {
        input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());prepare_graph(runtime);
    }
    void prepare_graph(const NumericRuntimeProfile& runtime=profile()) {
        const auto status=PreparedGraph::prepare_numeric(graph,runtime,plan,context);
        if(status!=Status::ok)std::fprintf(stderr,"prepare adapted status=%u\n",unsigned(status));
        check(status==Status::ok,"prepare shared adapted families");
    }
    void feed(std::span<const float> samples,bool gap=false) {
        const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;
        stamp.sequence=++sequence;stamp.producer_epoch=producer_epoch;stamp.epoch=epoch;stamp.timestamp_ticks=position;
        stamp.sample_begin=position;stamp.sample_count=samples.size();stamp.has_sample_interval=true;stamp.discontinuity=gap;
        std::copy(samples.begin(),samples.end(),ingress.begin());
        const NumericView view{&input,std::as_bytes(std::span(ingress)),{&plane,1},{samples.size(),1}};const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{}, {Fixture::observe,nullptr,nullptr,this});
        if(status!=Status::ok)diagnose(status);
        check(status==Status::ok,"process PCM through both adapted families");check(before==allocations,"no hot C++ allocations");position+=std::int64_t(samples.size());
    }
    void diagnose(Status status) {
        std::fprintf(stderr,"ingress status=%u position=%lld\n",unsigned(status),static_cast<long long>(position));
        for(const auto& n:graph.nodes)if(const auto s=plan->node_stats(n.id,*context);s && s->errors)
            std::fprintf(stderr,"error node=%d %s count=%llu\n",int(n.id),n.kind.c_str(),static_cast<unsigned long long>(s->errors));
    }
    void cadence() {
        const auto fft=plan->node_stats(10007,*context),onset=plan->node_stats(13000,*context),decision=plan->node_stats(13005,*context);
        check(fft && fft->calls==seen.frames && !fft->errors,"exactly one shared PCM RFFT per frame");
        // NodeStats counts each input dispatch, including phase/held arrivals.
        // Successful per-frame publications count the actual kernel advances.
        check(onset && decision && !onset->errors && !decision->errors && seen.onsets==seen.frames && seen.decisions==seen.frames,"ODF and predictor advance once per frame");
        check(seen.comb>0 && seen.comb<=seen.frames/rhythm_frontend::grid_refresh_frames(frontend)+1,"comb follows explicit refresh cadence");
    }
};
inline float sample(std::size_t i,std::uint32_t rate) {
    constexpr std::array tones{83.,181.,367.,743.,1499.,3011.,6029.,10007.};
    const double time=double(i)/rate,beat=std::fmod(time,.5),envelope=std::exp(-beat/.012);
    double value=0;for(std::size_t k=0;k<tones.size();++k)value+=.08*envelope*std::sin(6.283185307179586*tones[k]*time+.2*k+.2*std::sin(time*(k+1)));
    return float(value);
}
inline void stream(Fixture& f,std::size_t count,std::size_t packet,bool silent=false) {
    std::array<float,4096> pcm{};
    while(count){
        const auto take=std::min(count,packet);
        for(std::size_t i=0;i<take;++i)pcm[i]=silent?0:sample(std::size_t(f.position)+i,std::uint32_t(f.input.clock.sample_rate));
        f.feed(std::span(pcm).first(take));count-=take;
    }
}
struct ControlOperation {
    struct alignas(8) Buffer {std::array<std::byte,4096> bytes{};};
    ConfiguredProcessingNode node;
    std::unique_ptr<PreparedNumericOperation> processor;
    std::array<NumericBufferContract,4> inputs{};std::array<NumericBufferContract,9> contracts{};
    std::array<PlaneLayout,4> input_planes{};std::array<PlaneLayout,9> output_planes{};
    std::array<Buffer,9> buffers{};std::array<NumericOperationOutput,9> outputs{};
    std::array<float,41> evidence{};float onset=1,bpm=120;std::uint8_t fixed=0;
    ControlOperation() {
        auto graph=btrack_adapted::make({}, {},36000).finish();
        node=*std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==13005;});
        add_controls();prepare();
    }
    void add_controls() {
        auto contract=std::get<NumericContract>(node.inputs[0].contract.view());OwnedProcessingContract tempo,mode;
        check(own_processing_contract(contract,profile().admission.frame,65536,tempo)==Status::ok,"tempo control contract");
        contract.dtype=DType::UInt8;contract.representation.alignment=1;
        check(own_processing_contract(contract,profile().admission.frame,65536,mode)==Status::ok,"fix control contract");
        node.inputs.push_back({11,PortDirection::Input,std::move(tempo)});node.inputs.push_back({12,PortDirection::Input,std::move(mode)});
    }
    void prepare() {
        const auto p=profile();std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const ResolvedProcessingNode n{node.id,node.kind,NodeRole::Processor,ProcessingOperation::NumericExtension,node.inputs,node.outputs,&node.parameters,node.enabled};
        check(p.operation_factory->describe(numeric_operation_node_view(n),descriptor)==Status::ok,"describe explicit control operation");
        check(p.operation_factory->prepare(std::move(descriptor),numeric_operation_profile(p),processor)==Status::ok,"prepare explicit control operation");
        const auto physical=numeric_operation_node(node);
        for(std::size_t i=0;i<physical.inputs.size();++i){
            inputs[i]=physical.inputs[i].contract;
            input_planes[i]={0,{dtype_descriptor(inputs[i].dtype)->bytes,0}};
        }
        for(std::size_t i=0;i<physical.outputs.size();++i)output(i,physical.outputs[i].contract);
    }
    void output(std::size_t i,const NumericBufferContract& contract) {
        contracts[i]=contract;output_planes[i]={0,{dtype_descriptor(contracts[i].dtype)->bytes,0}};
        outputs[i]={node.outputs[i].id,{&contracts[i],buffers[i].bytes,{&output_planes[i],1},{std::size_t(contracts[i].shape.extents[0].maximum),1}}};
    }
    template<class T> NumericOperationInput input(std::size_t i,std::span<const T> values) {
        NumericOperationInput result;result.port=node.inputs[i].id;result.status=Status::ok;
        result.value={&inputs[i],std::as_bytes(values),{&input_planes[i],1},{values.size(),1}};
        if constexpr(std::is_same_v<T,float>)result.contiguous_float32=values;
        return result;
    }
    Status process(bool reset=false,bool enabled=true) {
        const std::array values{input(0,std::span<const float>(&onset,1)),input(1,std::span<const float>(evidence)),
            input(2,std::span<const float>(&bpm,1)),input(3,std::span<const std::uint8_t>(&fixed,1))};
        NumericOperationControl control;control.reset=reset;control.enabled=enabled;const auto before=allocations;
        const auto status=processor->process(values,outputs,control);check(allocations==before,"warm control hot path bounded");return status;
    }
    std::int64_t next_prediction() {
        std::int64_t value=0;check(load_element(outputs[6].value.view(),{},value)==Status::ok,"prediction offset");return value;
    }
};
}
