#include <core_app/numeric_shared_rhythm_frontend.h>
#include <apps/rhythm_replay/src/streaming_timing_adapter.h>
#include <dataflow_runtime/runtime.h>
#include <dsp_graph_adapters/profile.h>
#include <speex_backend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <numbers>
#include <source_location>
#include <tuple>
#include <type_traits>
#include <vector>

#include <core_app/numeric_streaming_rhythm.h>
#include <domain/music/rhythm_projection.h>
#include <dsp_kernels/controlled_accents.h>
#include "../../libs/dataflow_runtime/src/runtime_internal.h"
#include "../../libs/dataflow_runtime/src/operation_kernel_state.h"
#include "../../libs/dataflow_runtime/src/rhythm_accent_source.h"
#include "../support/rhythm_timing_fixture.h"
#include <atomic>
#include <memory>
#include <string>

namespace dataflow_runtime::detail {
// Test-only read-only inspection after one worker turn, never a production hook.
struct StreamingRhythmTestAccess {
    static OperationKernelState& kernel(RuntimeContext& context,domain::NodeId node) {
        const auto at=index(context.impl_->plan->impl_->nodes,node);
        if(at==absent)std::abort();return *std::get<PreparedOperationKernel>(context.impl_->states[at].kernel).value_;
    }
};
}

namespace {
using namespace signal_contracts;using namespace domain;using namespace dataflow_runtime;
std::size_t allocations=0;
void check(bool value,const char* message,std::source_location where=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL shared frontend line%u: %s\n",where.line(),message);std::exit(1);}
}
constexpr std::size_t n=4096,bins=n/2+1;
const auto endpoints=rhythm_frontend::endpoints();
NumericRuntimeProfile profile() {
    constexpr FrameLimits frames{1,1048576,4194304,1048576,4096,65536};
    NumericRuntimeProfile p{{256,1024,64,128,4194304,16777216,frames},
        {{33554432,33554432,33554432,1048576},0,134217728},
        {1048576,8,4194304,4194304,4194304},{true,true,true}};
    p.music_enabled=true;p.experimental_resampling_enabled=true;
    p.resampler_backend=&desktop_resampling::speex_backend_factory();
    p.analysis_frame_node=10002;
    return dsp_graph_adapters::with_dsp_operations(std::move(p));
}
float value(const NumericView& view,std::size_t index) {
    float result=0;check(load_element(view,{0,index,0},result)==Status::ok,"read Float32");return result;
}
void diagnose(const NumericProcessingGraph& graph) {
    auto p=profile();NumericProcessingGraph evaluated,executable;
    const auto bound=resolve_numeric_parameter_bindings(graph,p.admission,evaluated,executable);
    std::fprintf(stderr,"binding error=%u node=%d port=%u\n",unsigned(bound.error),int(bound.node),unsigned(bound.port));
    std::vector<RoutingAlias> aliases;NumericProcessingGraph lowered;
    const auto metadata=lower_numeric_metadata_outputs(executable,p.admission,lowered,aliases);
    std::fprintf(stderr,"metadata error=%u node=%d port=%u\n",unsigned(metadata.error),int(metadata.node),unsigned(metadata.port));
    executable=std::move(lowered);
    std::vector<std::size_t> order(executable.nodes.size()*2);ProcessingGraphAdmission admission;
    const auto checked=admit_processing_graph(executable,p.admission,PreparedGraph::numeric_capabilities(p),order,admission);
    std::fprintf(stderr,"admit error=%u node=%d port=%u edge=%zu\n",unsigned(checked.error),int(checked.node),unsigned(checked.port),checked.edge.value_or(SIZE_MAX));
    for(const auto& node:executable.nodes){
        ResolvedProcessingNode resolved;const auto d=resolve_processing_node(node,p.admission,resolved);
        const auto supported=d?PreparedGraph::numeric_capabilities(p).query(PreparedGraph::numeric_capabilities(p).context,resolved,p.resources):ProcessingSupport{};
        std::fprintf(stderr,"node=%d kind=%s resolve=%u supported=%d\n",int(node.id),node.kind.c_str(),unsigned(d.error),supported.supported);
    }
}
template<std::size_t count> void read(const NumericView& view,std::array<float,count>& output) {
    check(view.actual[0]==count,"exact vector extent");
    for(std::size_t i=0;i<count;++i)output[i]=value(view,i);
}
struct WindowEvidence {
    std::uint64_t ticket=0;
    std::array<float,n> pcm{},windowed{};
    std::array<float,bins> re{},im{},magnitude{},power{},phase{},amplitude{};
    std::uint64_t raw(const NumericView& v) {
        read(v,magnitude);
        std::uint64_t hash=1469598103934665603ull;
        for(std::size_t k=0;k<bins;++k){
            const auto expected=std::hypot(double(re[k]),double(im[k]));
            check(std::abs(magnitude[k]-expected)<2e-5*std::max(1.,expected),"raw unnormalised magnitude oracle");
            hash=(hash^std::bit_cast<std::uint32_t>(magnitude[k]))*1099511628211ull;
        }
        return hash;
    }
    void power_oracle(const NumericView& v) {
        read(v,power);
        for(std::size_t k=0;k<bins;++k){
            const auto expected=double(re[k])*re[k]+double(im[k])*im[k];
            check(std::abs(power[k]-expected)<2e-5*std::max(1.,expected),"raw power is norm squared without calibration");
        }
    }
    void useful(const NumericView& v,const std::array<float,bins>& full) {
        check(v.actual[0]==2048,"useful2048 extent");
        for(std::size_t i=0;i<2048;++i)check(value(v,i)==full[i+1],"useful bins omit DC and retain Nyquist");
        const auto& c=v.contract->coordinates[0];check(c.mode==CoordinateMode::Regular,"useful regular coordinate");
        check(c.origin.numerator>0,"useful coordinate starts at bin1, never bin0");
    }
    void calibrated(const NumericView& v) {
        read(v,amplitude);
        for(std::size_t k=0;k<bins;++k){
            const auto norm=std::hypot(double(re[k]),double(im[k]));
            const auto expected=norm*(k && k!=bins-1?2.:1.)/(n/2.);
            check(std::abs(amplitude[k]-expected)<2e-6,"calibration uses periodic Hann sum and real endpoints");
        }
    }
    void phase_oracle(const NumericView& v) {
        read(v,phase);
        for(std::size_t k=0;k<bins;++k){
            const auto expected=re[k]==0 && im[k]==0?0.:std::atan2(double(im[k]),double(re[k]));
            check(std::abs(phase[k]-expected)<2e-6,"raw phase atan2 oracle including endpoints");
        }
    }
    void spectral_output(const NumericPortFrameView& event,const NumericView& v) {
        const auto node=event.identity.node;const auto port=event.identity.port;
        switch(node){
        case 10003:if(!port)read(v,pcm);break;
        case 10006:if(!port)read(v,windowed);break;
        case 10007:if(!port)read(v,re);else if(port==1)read(v,im);break;
        case 10008:if(port==1)phase_oracle(v);else if(port==2)check(value(v,0)==re[0],"signed raw DC matches Re[0]");break;
        case 10009:if(!port)power_oracle(v);break;
        case 10010:if(!port)calibrated(v);break;
        }
    }
    void useful_output(const NumericPortFrameView& event,const NumericView& v) {
        switch(event.identity.node){
        case 10015:useful(v,re);break;
        case 10016:useful(v,im);break;
        case 10017:useful(v,magnitude);break;
        case 10018:useful(v,power);break;
        case 10019:useful(v,phase);break;
        case 10020:useful(v,amplitude);break;
        }
    }
};
struct ReacquiredA1 {
    struct Row {
        FrameStamp stamp,causal;
        std::uint64_t ticket=0;
        unsigned count=0;
        bool nonzero=false;
    };
    Row window,broad,notes,history;
    static FrameStamp coordinates_only(FrameStamp stamp) noexcept {stamp.stream_id={};return stamp;}
    static void admit(Row& row,const NumericPortFrameView& event) noexcept {
        row.stamp=coordinates_only(event.frame.stamp);row.causal=coordinates_only(event.causal_frame);
        row.ticket=event.causal_ticket;++row.count;
    }
    static bool has_value(const NumericView& view,DType dtype,std::size_t width) {
        check(view.contract->dtype==dtype && view.contract->shape.rank==Rank::Vector && view.actual[0]==width,
              "A1 and compact History retain their declared row geometry");
        bool nonzero=false;
        for(std::size_t column=0;column<width;++column){
            std::uint64_t bits=0;check(load_bits(view,{0,column,0},dtype,bits)==Status::ok,"read actual row values");
            nonzero|=dtype==DType::Float32?(bits&0x7fffffffU)!=0:bits!=0;
        }
        return nonzero;
    }
    void output(const NumericPortFrameView& event,const NumericView& view) {
        if(event.identity.port)return;
        if(event.identity.node==10002)admit(window,event);
        if(event.identity.node==11003 || event.identity.node==11004){
            auto& row=event.identity.node==11003?broad:notes;
            admit(row,event);row.nonzero=has_value(view,DType::Float32,48);
        }
    }
    void compact(const NumericHistoryRowView& event) {
        if(event.endpoint.identity.node!=11007 || event.endpoint.identity.port ||
           event.event!=NumericHistoryEventKind::Row || !event.compact.frame.stamp.available)return;
        check(event.endpoint.status==Status::ok && event.capacity==512,"compact History row retains bounded capacity512");
        admit(history,event.endpoint);
        history.stamp=coordinates_only(event.compact.frame.stamp);
        history.nonzero=has_value(std::get<NumericView>(event.compact.frame.payload),DType::UInt8,96);
    }
    static auto location(const FrameStamp& stamp) noexcept {
        return std::tie(stamp.timestamp_ticks,stamp.sample_begin,stamp.sample_count,stamp.has_sample_interval,
                        stamp.source_sequence,stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision);
    }
    void check_fresh(std::int64_t start,std::uint64_t epoch,std::uint64_t generation) const {
        check(window.count==1 && window.ticket && window.stamp.has_sample_interval && window.stamp.sample_count==n &&
              window.stamp.sample_begin==start && window.stamp.timestamp_ticks==start && window.stamp.discontinuity &&
              window.stamp.epoch==epoch && window.stamp.producer_epoch==epoch && window.stamp.generation==generation,
              "the original provider reacquires one complete W at the actual resumed PCM origin");
        for(const auto* row:{&broad,&notes,&history}){
            check(row->count==1 && row->ticket==window.ticket && location(row->stamp)==location(window.stamp) &&
                  row->causal.sequence==window.causal.sequence && location(row->causal)==location(window.causal),
                  "both A1 views and compact History use the same actual W and source proof");
            check(!row->nonzero,"no stale nonzero pre-gap value enters the first fully new zero row");
        }
    }
};
struct Observed {
    // One inline ingress drains before the next starts. A 4096-sample packet
    // in the exercised rates emits fewer than sixteen 600-sample hops.
    std::vector<WindowEvidence> windows=std::vector<WindowEvidence>(16);
    std::array<std::uint64_t,128> signatures{};
    std::array<FrameStamp,128> stamps{};
    std::size_t frames=0,compact=0,pcm_samples=0;std::int64_t expected_origin=0;
    std::uint64_t last_ticket=0;
    ReacquiredA1* reacquisition=nullptr;
    const WindowEvidence& last_window() const {return windows[last_ticket%windows.size()];}
    void record_raw(WindowEvidence& window,const NumericPortFrameView& event,const NumericView& value) {
        const auto& stamp=event.frame.stamp;
        check(frames<stamps.size(),"bounded evidence");
        check(stamp.has_sample_interval && stamp.sample_count==n,"complete frame interval");
        check(stamp.timestamp_ticks==stamp.sample_begin,"Q15 Int16 frame timestamp is first sample");
        if(frames && !stamp.discontinuity)check(stamp.sample_begin-stamps[frames-1].sample_begin==600,"exact hop600");
        last_ticket=event.causal_ticket;signatures[frames]=window.raw(value);stamps[frames++]=stamp;
    }
    void record_spectrum(const NumericPortFrameView& event,const NumericView& value) {
        const auto node=event.identity.node;
        if(node<10003 || node>10020 || node==10004 || node==10005 || (node>10010 && node<10015))return;
        auto& window=windows[event.causal_ticket%windows.size()];
        if(node==10003 && !event.identity.port)window.ticket=event.causal_ticket;
        check(window.ticket==event.causal_ticket,"spectrum refers to its own bounded PCM window");
        if(node==10008 && !event.identity.port)record_raw(window,event,value);
        else window.spectral_output(event,value);
        window.useful_output(event,value);
    }
    static void output(void* user,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output || !event.frame.stamp.available)return;
        check(event.status==Status::ok,"available output has successful status");
        auto& self=*static_cast<Observed*>(user);const auto& v=std::get<NumericView>(event.frame.payload);
        if(self.reacquisition)self.reacquisition->output(event,v);
        if(event.identity.node==endpoints.pcm.node && event.identity.port==endpoints.pcm.port)self.pcm_samples+=v.actual[0];
        self.record_spectrum(event,v);
        if(event.identity.node==11006){check(v.actual[0]==96 && v.contract->dtype==DType::UInt8,"compact96 codes");++self.compact;}
    }
    static void history(void* user,const NumericHistoryRowView& event) {
        static_cast<Observed*>(user)->reacquisition->compact(event);
    }
    NumericRuntimeCallbacks callbacks() {
        return {output,nullptr,reacquisition?history:nullptr,this};
    }
};
struct Fixture {
    NumericProcessingGraph graph;
    NumericContract input;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    Observed seen;std::uint64_t sequence=0,epoch=1,generation=0;std::int64_t position=0;
    std::array<float,4096> ingress{};
    explicit Fixture(std::uint32_t rate=36000,bool observer=false) {
        auto b=rhythm_frontend::make({},rate,4096);
        if(observer)rhythm_frontend::append_compact_observer(b,endpoints);
        graph=b.finish();input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
        const auto status=PreparedGraph::prepare_numeric(graph,profile(),plan,context);
        if(status!=Status::ok){std::fprintf(stderr,"prepare status=%u\n",unsigned(status));diagnose(graph);}
        check(status==Status::ok,"prepare shared frontend through existing executor");
    }
    void feed(std::span<const float> samples,bool discontinuity=false) {
        const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;
        stamp.sequence=++sequence;stamp.producer_epoch=epoch;stamp.epoch=epoch;
        stamp.generation=generation;
        stamp.timestamp_ticks=position;stamp.sample_begin=position;stamp.sample_count=samples.size();
        stamp.has_sample_interval=true;stamp.discontinuity=discontinuity;
        check(samples.size()<=ingress.size(),"bounded input packet");std::copy(samples.begin(),samples.end(),ingress.begin());
        const NumericView view{&input,std::as_bytes(std::span(ingress)),{&plane,1},{samples.size(),1}};
        const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{},seen.callbacks());
        if(status!=Status::ok){
            std::fprintf(stderr,"ingress pos=%lld count=%zu status=%u\n",static_cast<long long>(position),samples.size(),unsigned(status));
            for(const auto& node:graph.nodes)if(const auto stats=plan->node_stats(node.id,*context);stats && stats->errors)
                std::fprintf(stderr,"error node=%d kind=%s errors=%llu\n",int(node.id),node.kind.c_str(),static_cast<unsigned long long>(stats->errors));
        }
        check(status==Status::ok,"process bounded PCM ingress");check(allocations==before,"no hot-path C++ allocations");
        position+=std::int64_t(samples.size());
    }
};
float sample(std::size_t i) {
    return float(.1+.2*std::sin(6.283185307179586*16*i/n)+.075*(i%2?-1:1));
}
void stream(Fixture& f,std::size_t count,std::size_t packet) {
    std::array<float,4096> samples{};
    while(count){
        const auto take=std::min(count,packet);
        for(std::size_t i=0;i<take;++i)samples[i]=sample(std::size_t(f.position)+i);
        f.feed(std::span(samples).first(take));count-=take;
    }
}
void partition_invariance(std::uint32_t rate) {
    Fixture a(rate,true),b(rate,true);stream(a,20000,97);stream(b,20000,4096);
    check(a.seen.frames>10 && a.seen.frames==b.seen.frames,"packet partition frame counts");
    for(std::size_t i=0;i<a.seen.frames;++i){
        check(a.seen.signatures[i]==b.seen.signatures[i],"partition and prefix invariant spectra");
        check(a.seen.stamps[i].sample_begin==b.seen.stamps[i].sample_begin &&
            a.seen.stamps[i].timestamp_ticks==b.seen.stamps[i].timestamp_ticks,"partition invariant observation timestamps");
    }
    check(a.seen.compact==a.seen.frames,"one compact observer row per shared frame");
    DataFrameView history;std::uint64_t filled=0;
    check(a.plan->history(11007,0,*a.context,history,&filled)==Status::ok && filled==a.seen.frames,"compact observer retains actual filled count");
    const auto& matrix=std::get<NumericView>(history.payload);
    check(matrix.actual==std::array<std::size_t,2>{512,96} && matrix.contract->dtype==DType::UInt8,"512x96 UInt8 observer contract");
    const auto stats=a.plan->node_stats(10007,*a.context);
    check(stats && !stats->errors && stats->calls==a.seen.frames,"one PCM RFFT call per complete analysis frame");
}
void oracle() {
    Fixture f;stream(f,n,4096);check(f.seen.frames==1,"first complete frame");
    const auto& window=f.seen.last_window();
    for(const std::size_t k:{0u,1u,16u,2048u}){
        double re=0,im=0;
        for(std::size_t i=0;i<n;++i){const auto angle=6.283185307179586*double(k)*double(i)/n;re+=window.windowed[i]*std::cos(angle);im-=window.windowed[i]*std::sin(angle);}
        check(std::abs(re-window.re[k])<.003 && std::abs(im-window.im[k])<.003,"independent selected-bin DFT oracle including DC/Nyquist");
    }
    check(f.seen.stamps[0].sample_begin==0 && f.seen.stamps[0].timestamp_ticks==0,"Int16 first window origin");
    for(std::size_t i=0;i<n;++i){
        const auto expected=window.pcm[i]*.5*(1-std::cos(6.283185307179586*i/n));
        check(std::abs(window.windowed[i]-expected)<1e-7,"unwindowed PCM and periodic Hann remain separately available");
    }
}
void boundaries() {
    Fixture f;stream(f,1000,97);check(f.seen.frames==0,"startup publishes no incomplete window");
    f.position=20000;std::array<float,3000> silence{};f.feed(silence,true);
    check(f.seen.frames==0,"gap drops partial old window");
    std::array<float,1096> tail{};f.feed(tail);check(f.seen.frames==1,"gap restarts with exactly4096 samples");
    check(f.seen.stamps[0].discontinuity && f.seen.stamps[0].sample_begin==20000,"first post-gap frame has new origin");
    const auto& magnitude=f.seen.last_window().magnitude;
    check(std::all_of(magnitude.begin(),magnitude.end(),[](float x){return x==0;}),"silent frame remains valid zeros");
    const auto before=f.seen.frames;f.epoch=2;f.position=0;f.feed(silence);
    check(f.seen.frames==before,"new epoch never joins old history");f.feed(tail);
    check(f.seen.frames==before+1 && f.seen.stamps[before].producer_epoch==2 && f.seen.stamps[before].discontinuity,"new epoch origin and boundary");
    const auto stats=f.plan->node_stats(10007,*f.context);check(stats && !stats->errors,"no errors on silence/gap/epoch");
}
std::array<rhythm_frontend::Port*,22> profile_ports(rhythm_frontend::Ports& o) {
    return {&o.pcm,&o.unwindowed_pcm,&o.windowed_pcm,&o.coefficients,&o.sample_rate,&o.fft_size,&o.hop_samples,&o.frame_rate,&o.bin_hz,
        &o.real,&o.imaginary,&o.dc,&o.magnitude,&o.power,&o.phase,&o.useful_real,&o.useful_imaginary,&o.useful_magnitude,&o.useful_power,&o.useful_phase,&o.calibrated_amplitude,&o.useful_calibrated_amplitude};
}
void matching(const examples::Builder& b,const rhythm_frontend::Ports& ports,const rhythm_frontend::Profile& p,bool expected,const char* why) {
    const auto nodes=b.graph.nodes.data();const auto edges=b.graph.edges.data();const auto n=b.graph.nodes.size(),e=b.graph.edges.size();const auto before=allocations;
    check(rhythm_frontend::matches_profile(b,ports,p)==expected,why);
    check(b.graph.nodes.data()==nodes && b.graph.edges.data()==edges && b.graph.nodes.size()==n && b.graph.edges.size()==e,"cold matching is const and adds no graph nodes/edges");
    check(allocations==before,"cold profile admission requires no allocation or graph copy");
}
void profile_set(examples::Builder& b,NodeId id,std::string_view key,ProcessingParameterValue value) {
    auto& node=b.node(id);std::vector<ProcessingParameter>* fields=nullptr;
    if(auto* p=std::get_if<TransformProcessingParameters>(&node.parameters))fields=&p->values;
    else if(auto* p=std::get_if<EndpointProcessingParameters>(&node.parameters))fields=&p->values;
    check(fields!=nullptr,"fixture parameters exist");
    for(auto& entry:*fields)if(entry.key==key){entry.value=std::move(value);return;}
    check(false,"fixture parameter key exists");
}
NodeId profile_frame(const examples::Builder& b,rhythm_frontend::Ports o) {
    for(const auto& edge:b.graph.edges)if(edge.to==o.unwindowed_pcm.node && !edge.input_port)return edge.from;
    check(false,"actual converter input identifies its FrameBuffer");return -1;
}
struct ProfileRuntime {
    rhythm_frontend::Profile physical;rhythm_frontend::Ports ports;std::size_t frames=0,windows=0;std::int64_t first=0;
    static void output(void* user,const NumericPortFrameView& e) {
        if(e.direction!=PortDirection::Output || !e.frame.stamp.available)return;auto& s=*static_cast<ProfileRuntime*>(user);
        check(e.status==Status::ok,"admitted actual frontend runs successfully");const auto& v=std::get<NumericView>(e.frame.payload);
        if(e.identity.node==s.ports.coefficients.node && e.identity.port==s.ports.coefficients.port){
            check(v.actual[0]==s.physical.fft_size,"actual window extent follows the admitted physical profile");
            dsp_kernels::WindowFunction fn;check(dsp_kernels::parse_window_function(s.physical.window_function,fn),"canonical window math");
            for(std::size_t i=0;i<v.actual[0];++i)check(std::abs(value(v,i)-dsp_kernels::window_coefficient(i,v.actual[0],fn,s.physical.periodic))<1e-6,"actual coefficients follow admitted window/periodic policy");
            ++s.windows;
        }
        if(e.identity.node!=s.ports.real.node || e.identity.port!=s.ports.real.port)return;
        check(v.actual[0]==s.physical.fft_size/2+1 && e.frame.stamp.sample_count==s.physical.fft_size,"actual full RFFT includes DC/Nyquist at admitted N");
        if(!s.frames)s.first=e.frame.stamp.sample_begin;
        check(e.frame.stamp.sample_begin==s.first+std::int64_t(s.frames*s.physical.hop_samples),"actual FFT clock uses admitted hop, including601");++s.frames;
    }
};
void run_profile(examples::Builder& b,rhythm_frontend::Ports ports,rhythm_frontend::Profile p,std::uint32_t source_rate) {
    matching(b,ports,p,true,"matching actual canonical profile admitted");auto graph=b.finish();
    const auto source=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.kind=="AudioSource";});
    check(source!=graph.nodes.end(),"actual source endpoint");const auto source_id=source->id;
    const auto input=std::get<NumericContract>(source->outputs[0].contract.view());
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph,profile(),plan,context)==Status::ok,"admitted profile cold prepares without invented controls");
    ProfileRuntime seen{p,ports};std::array<float,4096> samples{};samples.fill(.125f);const PlaneLayout plane{0,{sizeof(float),0}};
    const auto count=(std::size_t(p.fft_size+4*p.hop_samples)*source_rate+p.sample_rate-1)/p.sample_rate;std::size_t at=0;std::uint64_t seq=0;
    while(at<count){const auto take=std::min(samples.size(),count-at);FrameStamp stamp;stamp.sequence=++seq;stamp.producer_epoch=stamp.epoch=1;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(at);stamp.has_sample_interval=true;stamp.sample_count=take;
        const NumericView view{&input,std::as_bytes(std::span(samples)),{&plane,1},{take,1}};
        check(plan->process_numeric_ports(source_id,{stamp,view},*context,{}, {ProfileRuntime::output,nullptr,nullptr,&seen})==Status::ok,"real PCM executes admitted physical frontend");at+=take;
    }
    check(seen.frames>=3 && seen.windows>=seen.frames,"matching profile proves actual repeated FFT/window clocks");
}
void profile_matches() {
    const std::array<rhythm_frontend::Profile,4> profiles{{{}, {32000,2048,400,"hamming",false,.2}, {36000,4096,601,"hann",true,.2}, {48000,2048,800,"blackman",true,.2}}};
    for(const auto& p:profiles)for(const auto rate:{36000u,48000u}){auto b=rhythm_frontend::make(p,rate,4096);run_profile(b,rhythm_frontend::endpoints(),p,rate);}
    auto b=rhythm_frontend::make();auto p=rhythm_frontend::Profile{};p.grid_refresh_seconds=.3;matching(b,rhythm_frontend::endpoints(),p,true,"independent grid refresh is not physical framing");
    p.grid_refresh_seconds=std::numeric_limits<double>::quiet_NaN();matching(b,rhythm_frontend::endpoints(),p,true,"physical-only predicate does not validate independent cadence");
}
void profile_mismatches() {
    auto b=rhythm_frontend::make();const auto ports=rhythm_frontend::endpoints();
    for(const auto which:{0,1,2,3,4}){auto p=rhythm_frontend::Profile{};
        if(which==0)p.sample_rate=48000;if(which==1)p.fft_size=2048;if(which==2)p.hop_samples=601;if(which==3)p.window_function="hamming";if(which==4)p.periodic=false;
        matching(b,ports,p,false,"wrong declared Fs/N/hop/window/periodic rejected before family append");
    }
    for(const auto which:{0,1,2,3}){auto p=rhythm_frontend::Profile{};
        if(which==0)p.hop_samples=0;if(which==1)p.fft_size=0;if(which==2)p.sample_rate=0;if(which==3)p.window_function="hanning";
        matching(b,ports,p,false,"invalid physical controls and unsupported aliases are honestly rejected");
    }
    auto p=rhythm_frontend::Profile{};p.window_function="rectangular";auto rectangular=rhythm_frontend::make(p);p.periodic=false;
    matching(rectangular,rhythm_frontend::endpoints(),p,true,"registered rectangular periodic/symmetric windows have identical existing kernel math");
}
void actual_profile_mutations() {
    const auto ports=rhythm_frontend::endpoints();
    for(const auto which:{0,1,2,3,4,5,6,7,8}){auto b=rhythm_frontend::make();const auto frame=profile_frame(b,ports);
        if(which==0)profile_set(b,ports.pcm.node,"output_rate",NumericLiteral{std::uint64_t{48000}});
        if(which==1)profile_set(b,frame,"size",NumericLiteral{std::uint64_t{2048}});
        if(which==2)profile_set(b,frame,"hop_samples",NumericLiteral{std::uint64_t{601}});
        if(which==3)profile_set(b,ports.coefficients.node,"function",std::string{"hamming"});
        if(which==4)profile_set(b,ports.coefficients.node,"periodic",false);
        if(which==5)profile_set(b,ports.hop_samples.node,"value",NumericLiteral{std::uint64_t{601}});
        if(which==6)profile_set(b,ports.frame_rate.node,"value",NumericLiteral{61.});
        if(which==7)profile_set(b,ports.real.node,"fft_size",NumericLiteral{std::uint64_t{2048}});
        if(which==8)profile_set(b,ports.magnitude.node,"include_dc",false);
        matching(b,ports,{},false,"actual controls cannot be hidden behind stale output contracts or supplied profile");
    }
    rhythm_frontend::Profile p;p.hop_samples=601;auto b=rhythm_frontend::make(p);
    profile_set(b,ports.frame_rate.node,"value",NumericLiteral{std::uint64_t{59}});matching(b,ports,p,false,"integer truncation is not a matching fractional frame-rate control");
}
void profile_references() {
    auto b=rhythm_frontend::make();const auto ports=rhythm_frontend::endpoints();
    auto invalid=ports;invalid.hop_samples.node=-1;matching(b,invalid,{},false,"missing control reference");
    invalid=ports;invalid.real.port=60000;matching(b,invalid,{},false,"nonexistent output port");
    invalid=ports;invalid.coefficients.node=INT32_MAX;matching(b,invalid,{},false,"nonexistent window node");
    matching(b,{}, {},false,"incomplete default Ports cannot crash");
    const auto other=rhythm_frontend::append(b,{1,0},{1,sample_rate_output},{},30000);
    invalid=ports;invalid.coefficients=other.coefficients;matching(b,invalid,{},false,"an unrelated identical window is not the referenced actual windowing path");
    invalid=ports;invalid.fft_size=other.fft_size;matching(b,invalid,{},false,"an unrelated identical framing length is not the actual linked control");
    invalid=ports;invalid.real=other.real;matching(b,invalid,{},false,"mixed spectrum and PCM provenance is not a coherent shared frontend");
    ConfiguredProcessingNode unrelated;unrelated.id=29999;unrelated.kind="unrelated";b.graph.nodes.push_back(unrelated);b.graph.nodes.push_back(unrelated);
    matching(b,ports,{},true,"unrelated identity duplication is ignored by physical-only validation");b.graph.nodes.pop_back();b.graph.nodes.pop_back();
    b.graph.nodes.push_back(b.node(ports.coefficients.node));matching(b,ports,{},false,"ambiguous relevant node identities are rejected");b.graph.nodes.pop_back();
    for(auto& edge:b.graph.edges)if(edge.to==ports.windowed_pcm.node && edge.input_port==1)edge.from=other.coefficients.node;
    matching(b,ports,{},false,"altered actual window edge cannot be hidden by stale declared inputs");
}
void profile_arbitrary_ids() {
    auto b=rhythm_frontend::make();auto ports=rhythm_frontend::endpoints();const auto remap=[](NodeId id){return id^NodeId{0x2345};};
    for(auto& node:b.graph.nodes)node.id=remap(node.id);
    for(auto& edge:b.graph.edges){edge.from=remap(edge.from);edge.to=remap(edge.to);}
    for(auto* port:profile_ports(ports))port->node=remap(port->node);std::reverse(b.graph.nodes.begin(),b.graph.nodes.end());
    matching(b,ports,{},true,"physical admission follows endpoints/edges independently of node IDs and storage order");
    auto executable=b;run_profile(executable,ports,{},48000);
    ConfiguredProcessingNode unrelated;unrelated.id=INT32_MAX;unrelated.kind="not-a-processing-kind";b.graph.nodes.push_back(std::move(unrelated));
    b.graph.edges.push_back({INT32_MAX,INT32_MAX-1,0,0});matching(b,ports,{},true,"unrelated incomplete nodes/edges are neither inspected nor mutated");
}

void profile_admission_cases() {
    profile_matches();profile_mismatches();actual_profile_mutations();profile_references();profile_arbitrary_ids();
    std::puts("PASS physical profile admission: actual Fs/N/hop/window/periodic, 36/48k native ingress,601/80Hz, runtime geometry, invalid/mixed ports, arbitrary IDs, no mutation/allocation");
}

void configuration() {
    rhythm_frontend::Profile p;check(rhythm_frontend::valid_profile(p),"default profile");
    check(rhythm_frontend::grid_refresh_frames(p)==12,"0.2 seconds =12 frames at60 Hz");
    check(rhythm_frontend::frames_for_seconds(20,p)==1200,"family history is not limited to compact512");
    p.grid_refresh_seconds=.5;check(rhythm_frontend::grid_refresh_frames(p)==30,"configurable grid refresh");
    p.fft_size=4095;check(!rhythm_frontend::valid_profile(p),"reject non-power-of-two FFT");
    p={};p.hop_samples=0;check(!rhythm_frontend::valid_profile(p),"reject zero hop");
    p={};p.window_function="missing";check(!rhythm_frontend::valid_profile(p),"reject unknown window");
    const auto example=rhythm_frontend::example();
    check(std::count_if(example.graph.nodes.begin(),example.graph.nodes.end(),[](const auto& v){return v.kind=="RealFourier";})==1,"standalone frontend has exactly one PCM FFT");
}
Status local_silence(Fixture& f,std::size_t count) {
    FrameStamp stamp;stamp.sequence=1;stamp.producer_epoch=stamp.epoch=f.epoch;
    stamp.timestamp_ticks=stamp.sample_begin=f.position;stamp.sample_count=count;stamp.has_sample_interval=true;
    const auto before=allocations;const auto status=f.plan->advance_unavailable_source(1,stamp,*f.context,{},f.seen.callbacks());
    check(allocations==before,"local silence never allocates C++ memory");
    if(status==Status::ok)f.position+=std::int64_t(count);return status;
}
void available_history(Fixture& f,std::uint64_t expected) {
    DataFrameView frame;std::uint64_t filled=999,ordinal=999;
    const auto status=f.plan->history(11007,0,*f.context,frame,&filled,&ordinal);
    if(status!=Status::ok || filled!=expected)std::fprintf(stderr,"history status=%u filled=%llu expected=%llu ordinal=%llu position=%lld\n",unsigned(status),static_cast<unsigned long long>(filled),static_cast<unsigned long long>(expected),static_cast<unsigned long long>(ordinal),static_cast<long long>(f.position));
    check(status==Status::ok && filled==expected && ordinal==expected,"partial local silence preserves available current rows");
}
void cold_local_progress() {
    Fixture f(36000,true);check(local_silence(f,4096)==Status::ok && f.seen.frames==1,"cold full zero interval reaches actual FFT");available_history(f,1);
    check(local_silence(f,1)==Status::ok && f.seen.frames==1,"cold next partial interval emits no extra frame");available_history(f,1);
    check(local_silence(f,599)==Status::ok && f.seen.frames==2,"cold consecutive intervals complete next hop");available_history(f,2);
}

void warm_local_progress() {
    Fixture f(36000,true);std::array<float,4096> zeros{};f.feed(zeros);available_history(f,1);
    check(local_silence(f,1)==Status::ok && f.seen.frames==1,"first warm partial silence keeps the retained window");available_history(f,1);
    check(local_silence(f,599)==Status::ok && f.seen.frames==2,"consecutive warm silence completes the next hop");available_history(f,2);
}

void feed_zero(Fixture& f,std::size_t count,std::size_t packet=4096,bool boundary=false) {
    std::array<float,4096> zeros{};
    while(count){const auto take=std::min(count,packet);f.feed(std::span(zeros).first(take),boundary);count-=take;boundary=false;}
}
void feed_to_grid(Fixture& f,std::size_t goal,std::size_t packet) {
    while(f.seen.pcm_samples<goal){
        const auto remaining=goal-f.seen.pcm_samples;
        const auto count=std::min(packet,std::max<std::size_t>(1,remaining*f.input.clock.sample_rate/36000));
        feed_zero(f,count,packet);
    }
    check(f.seen.pcm_samples==goal,"actual resampler output reaches the requested N-1/N/N+1 boundary without invented samples");
}
void compare_local(const Fixture& a,const Fixture& b) {
    const auto m=a.seen.pcm_samples,expected=m<n?0:1+(m-n)/600;
    check(m==b.seen.pcm_samples && a.seen.frames==expected && b.seen.frames==expected,"actual PCM extent determines complete windows and one FFT per frame");
    for(std::size_t k=0;k<expected;++k){
        check(a.seen.signatures[k]==b.seen.signatures[k],"shared silence and explicit zeros have identical spectra");
        const auto& x=a.seen.stamps[k];const auto& y=b.seen.stamps[k];
        check(x.sample_begin==y.sample_begin && x.timestamp_ticks==y.timestamp_ticks && x.sample_count==y.sample_count,"shared silence preserves real frame origin and extent");
        check(x.producer_epoch==a.epoch && x.generation==a.generation && x.epoch==a.epoch,"local frame retains the actual provider session");
    }
}
void local_partition(std::uint32_t rate,std::size_t packet,std::size_t goal) {
    Fixture local(rate,true),explicit_zero(rate,true);feed_to_grid(local,goal,packet);feed_to_grid(explicit_zero,goal,packet);
    for(const auto count:{1u,97u,4096u}){
        check(local_silence(local,count)==Status::ok,"every valid variable unavailable count is supported");feed_zero(explicit_zero,count,packet);
        compare_local(local,explicit_zero);available_history(local,local.seen.frames);
    }
    feed_zero(local,601,packet);feed_zero(explicit_zero,601,packet);compare_local(local,explicit_zero);
    available_history(local,local.seen.frames);
}
void local_boundaries(std::uint32_t rate,std::size_t packet) {
    for(const auto kind:{0,1,2,3}){
        Fixture f(rate,true);feed_to_grid(f,n+600,packet);
        if(kind==0)(void)f.plan->clear_ingress(1,*f.context);
        if(kind==1){++f.epoch;f.position=0;}
        if(kind==2){++f.generation;f.position=0;}
        if(kind==3)f.position+=100;
        f.seen={};feed_zero(f,1,packet,kind==3);feed_to_grid(f,n-1,packet);available_history(f,0);
        while(f.seen.pcm_samples<n)check(local_silence(f,1)==Status::ok,"unavailable crosses the real post-boundary completion point");
        check(f.seen.frames==1,"first frame after clear/epoch/generation/gap requires all complete PCM");available_history(f,1);
        feed_to_grid(f,n+600,packet);check(f.seen.frames==2,"available recovery completes the next exact hop");available_history(f,2);
    }
}
void late_provider(std::uint32_t rate,std::size_t packet) {
    ReacquiredA1 a1;
    Fixture f(rate,true),reference(rate,true);
    const bool observe_a1=rate==36000 && packet==4096;
    if(observe_a1){
        f.seen.reacquisition=&a1;stream(f,n,packet);stream(reference,n,packet);
        check(a1.broad.count==1 && a1.notes.count==1 && a1.history.count==1 &&
              a1.broad.nonzero && a1.notes.nonzero && a1.history.nonzero,"old A1 rows really contain nonzero PCM-derived values");
    }else{
        feed_to_grid(f,n,packet);feed_to_grid(reference,n,packet);
    }
    const auto provider_end=f.position;
    check(local_silence(f,4096)==Status::ok,"synthetic interval advances local processing");
    f.position=reference.position=provider_end;f.seen={};reference.seen={};
    a1={};if(observe_a1)f.seen.reacquisition=&a1;
    feed_zero(f,1,packet);feed_zero(reference,1,packet,true);
    feed_to_grid(f,n-1,packet);feed_to_grid(reference,n-1,packet);check(!f.seen.frames,"late overlapping provider data resets rather than appending duplicate positions");
    available_history(f,0);
    if(observe_a1)check(!a1.window.count && !a1.broad.count && !a1.notes.count && !a1.history.count,"no A1 rows before a complete resumed window");
    feed_to_grid(f,n,packet);feed_to_grid(reference,n,packet);compare_local(f,reference);available_history(f,1);
    if(observe_a1)a1.check_fresh(provider_end,f.epoch,f.generation);
}
struct TypedSource {
    NumericProcessingGraph graph;NumericContract input;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    std::vector<std::byte> backing;PlaneLayout plane;std::uint64_t zero=0;std::size_t expected_count=0,calls=0;
    bool known=true,synthetic=false,coordinates=false,interval=true;FrameStamp last;std::size_t width=0,interval_count=0;
    std::uint64_t provider_epoch=7,provider_generation=3;
    explicit TypedSource(DType type,Normalization norm,bool clock=true,bool shared=true,bool fixed=false,bool explicit_coordinates=false,bool two_ports=false):known(clock),coordinates(explicit_coordinates){
        graph=rhythm_frontend::make({},36000,4096).finish();graph.nodes.resize(1);graph.edges.clear();
        auto c=std::get<NumericContract>(graph.nodes[0].outputs[0].contract.view());c.dtype=type;c.representation.normalization=norm;
        if(type==DType::Int32){c.representation.encoding=StorageEncoding::PackedSigned24LE;c.representation.valid_bits=24;c.representation.alignment=1;}
        else c.representation.alignment=dtype_descriptor(type)->alignment;
        c.clock.domain=clock?"typed-source":"";if(fixed)c.shape.extents[0].minimum=4096;
        if(coordinates)c.coordinates[0]={CoordinateMode::ExplicitFloat64LE,NumericUnit::Seconds};
        OwnedProcessingContract owned;check(own_processing_contract(c,profile().admission.frame,16777216,owned)==Status::ok,"own typed source contract");
        graph.nodes[0].outputs={{0,PortDirection::Output,owned}};
        if(two_ports)graph.nodes[0].outputs.push_back({1,PortDirection::Output,std::move(owned)});
        input=std::get<NumericContract>(graph.nodes[0].outputs[0].contract.view());check(storage_width(input,width)==Status::ok,"typed storage width");
        plane={0,{width,0}};backing.resize(4096*width);
        auto data_contract=input;data_contract.coordinates={};
        MutableNumericView view{&data_contract,backing,{&plane,1},{4096,1}};
        check(fill_silence(view,profile().admission.frame)==Status::ok && load_bits(view.view(),{0,0,0},type,zero)==Status::ok,"typed silence oracle");
        auto resources=profile();if(!shared)resources.shared_silence_bytes=0;
        check(PreparedGraph::prepare_numeric(graph,resources,plan,context)==Status::ok,"prepare typed shared/owned source backing");
    }
    static void output(void* user,const NumericPortFrameView& e){
        if(e.direction!=PortDirection::Output || e.identity.node!=1)return;auto& s=*static_cast<TypedSource*>(user);++s.calls;
        const auto& v=std::get<NumericView>(e.frame.payload);s.last=e.frame.stamp;s.last.stream_id={};
        const bool available=!s.synthetic || (s.known && !s.coordinates);
        check(e.status==(available?Status::ok:Status::unavailable) && e.frame.stamp.available==available,"known/unknown clock has honest availability");
        const auto rows=available?s.expected_count:s.input.shape.extents[0].maximum;
        check(v.actual[0]==rows && v.semantic_silence==(s.synthetic && available),"actual typed geometry and semantic-silence flag");
        check(e.frame.stamp.has_sample_interval==s.interval && (!s.interval || e.frame.stamp.sample_count==s.interval_count),"unavailable capacity is separate from the explicit missing sample interval");
        check(e.frame.stamp.stream_id=="typed-source" && e.frame.stamp.epoch==s.provider_epoch && e.frame.stamp.graph_revision==77,"caller epoch/revision/stream provenance stays explicit");
        if(!available){check(v.storage.empty(),"unknown clock or explicit coordinate synthesis exposes no fake payload");return;}
        check(v.storage.size()>=s.expected_count*s.width,"full declared available view has a real read-only backing");
        for(std::size_t k=0;k<s.expected_count;++k){std::uint64_t bits=0;check(load_bits(v,{0,k,0},v.contract->dtype,bits)==Status::ok && bits==s.zero,"all declared elements contain correct typed silence");}
    }
    FrameStamp stamp(std::size_t count,std::int64_t begin,std::uint64_t sequence) const {
        FrameStamp s;s.sequence=sequence;s.producer_epoch=s.epoch=provider_epoch;s.generation=provider_generation;s.graph_revision=77;s.stream_id="typed-source";
        s.has_sample_interval=true;s.sample_begin=s.timestamp_ticks=begin;s.sample_count=count;return s;
    }
    Status advance(std::size_t count,std::int64_t begin,std::uint64_t delta=1,PortId port=0,bool interval=true){
        synthetic=true;this->interval=interval;interval_count=count;expected_count=coordinates || !interval?4096:count;auto s=stamp(count,begin,delta);s.has_sample_interval=interval;s.producer_epoch=999;s.generation=999;
        const auto before=allocations;const auto status=plan->advance_unavailable_source(1,s,*context,{}, {output,nullptr,nullptr,this},port);
        check(allocations==before,"typed unavailable advance has no C++ allocation");return status;
    }
    Status real(std::size_t count,std::int64_t begin,std::uint64_t sequence,PortId port=0){
        synthetic=false;interval=true;interval_count=count;expected_count=count;const auto s=stamp(count,begin,sequence);
        const NumericView view{&input,backing,{&plane,1},{count,1}};const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,port,{s,view},*context,{}, {output,nullptr,nullptr,this});
        check(allocations==before,"actual provider recovery has no C++ allocation");return status;
    }
};
void typed_sources(){
    constexpr std::array types{DType::Float32,DType::Float64,DType::Int16,DType::UInt8,DType::Int32};
    for(const auto type:types)for(const bool shared:{false,true})for(const bool known:{false,true}){
        const auto norm=type==DType::Float32 || type==DType::Float64?Normalization::FloatUnit:type==DType::UInt8?Normalization::UnsignedUnit:Normalization::SignedUnit;
        TypedSource f(type,norm,known,shared);
        check(f.real(1,0,10)==Status::ok,"actual provider establishes typed source watermark");
        check(f.advance(1,1,17)==Status::ok && f.last.sequence==27 && f.last.producer_epoch==7 && f.last.generation==3,"local sequence offset never replaces provider provenance");
        check(f.advance(97,2)==Status::ok && f.last.sequence==11,"consecutive local interval still references actual provider sequence");
        check(f.real(1,99,11)==Status::ok,"next actual provider sequence is accepted after a larger synthetic sequence");
        const auto before=f.calls;check(f.real(1,100,11)==Status::invalid_argument && f.calls==before,"duplicate actual provider remains rejected after local clock progress");
        check(f.advance(4095,100)==Status::ok && f.advance(4096,4195)==Status::ok,"typed valid bound views cover every requested element");
        const auto calls=f.calls;check(f.advance(0,8291)==Status::invalid_argument && f.advance(4097,8291)==Status::invalid_argument && f.calls==calls,"invalid count bounds produce no output or watermark mutation");
        check(f.real(1,8291,12)==Status::ok,"provider recovers after rejected synthetic intervals");
        f.provider_epoch=8;f.provider_generation=4;check(f.real(1,0,1)==Status::ok,"actual producer epoch resets its own sequence");
        check(f.advance(1,1)==Status::ok && f.last.producer_epoch==8 && f.last.generation==4,"local recovery uses the new actual producer");
        f.provider_epoch=7;f.provider_generation=3;check(f.real(1,2,13)==Status::invalid_argument,"synthetic intervals do not unretire an actual old producer");
        f.provider_epoch=8;f.provider_generation=4;check(f.real(1,2,2)==Status::ok,"current producer continues after a rejected retired packet");
    }
    TypedSource fixed(DType::Float32,Normalization::FloatUnit,true,true,true);
    check(fixed.advance(4095,0)==Status::invalid_argument && fixed.advance(4096,0)==Status::ok && fixed.advance(4097,4096)==Status::invalid_argument,"fixed source keeps exact declared count bounds");
    TypedSource explicit_axis(DType::Float32,Normalization::FloatUnit,true,true,false,true);
    check(explicit_axis.advance(1,0)==Status::ok && !explicit_axis.last.available,"explicit axis stays unavailable rather than inventing coordinates");
    TypedSource default_view(DType::Float32,Normalization::FloatUnit);
    check(default_view.advance(0,0,1,0,false)==Status::ok,"absent interval uses the full prepared view without inventing an interval");
}
void source_lanes(){
    TypedSource f(DType::Float32,Normalization::FloatUnit,true,true,false,false,true);
    check(f.real(1,0,10,0)==Status::ok && f.advance(1,1,17,0)==Status::ok,"first lane advances locally");
    check(f.real(1,0,1,1)==Status::ok,"another source output has its independent provider watermark");
    check(f.advance(97,2,1,0)==Status::ok && !f.last.discontinuity,"another port cannot overwrite this lane's processed continuity");
    check(f.real(1,99,11,0)==Status::ok && f.real(1,1,2,1)==Status::ok,"both provider sequences resume independently");
}

void local_real_data(std::uint32_t rate,std::size_t packet) {
    Fixture f(rate,true),reference(rate,true);feed_to_grid(f,n,packet);feed_to_grid(reference,n,packet);
    check(local_silence(f,4096)==Status::ok,"local silence is a real processed interval");feed_zero(reference,4096,packet);
    std::array<float,4096> signal;signal.fill(.125f);
    for(std::size_t remaining=4096;remaining;){const auto take=std::min(remaining,packet);f.feed(std::span(signal).first(take));reference.feed(std::span(signal).first(take));remaining-=take;}
    compare_local(f,reference);const auto& magnitude=f.seen.last_window().magnitude;
    check(*std::max_element(magnitude.begin(),magnitude.end())>1,"available real data replaces local zero payload rather than retaining silence");
}
void local_apply(std::uint32_t rate) {
    Fixture f(rate,true);feed_to_grid(f,n,97);check(local_silence(f,97)==Status::ok,"local progress before compatible Apply");
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> state;
    check(PreparedGraph::prepare_numeric(f.graph,profile(),next,state,f.plan.get(),f.context.get())==Status::ok,"compatible Apply preserves source provider and local progress");
    f.plan=std::move(next);f.context=std::move(state);available_history(f,f.seen.frames);
    f.position+=13;f.seen={};feed_zero(f,1,97);feed_to_grid(f,n-1,97);check(!f.seen.frames,"a real post-Apply gap invalidates retained partial windows");
    available_history(f,0);feed_to_grid(f,n,97);check(f.seen.frames==1,"first post-Apply gap window uses only the new full interval");available_history(f,1);
}

void unavailable_source_cases() {
    Fixture f(36000,true);std::array<float,4096> zero{};
    for(std::size_t left=24000;left;){const auto take=std::min(left,zero.size());f.feed(std::span(zero).first(take));left-=take;}
    (void)f.plan->clear_ingress(1,*f.context);f.seen={};
    for(std::size_t left=4095;left;){const auto take=std::min(left,std::size_t{97});f.feed(std::span(zero).first(take));left-=take;}
    check(f.seen.frames==0,"4095 real samples cannot invent a complete frame");
    FrameStamp stamp;stamp.sequence=1;stamp.producer_epoch=stamp.epoch=1;
    stamp.timestamp_ticks=stamp.sample_begin=f.position;stamp.sample_count=1;stamp.has_sample_interval=true;
    const auto before=allocations;const auto status=f.plan->advance_unavailable_source(1,stamp,*f.context,{}, {Observed::output,nullptr,nullptr,&f.seen});
    std::printf("unavailable source boundary position=%lld count=1 status=%u frames=%zu allocations=%zu\n",static_cast<long long>(f.position),unsigned(status),f.seen.frames,allocations-before);
    check(status==Status::ok && f.seen.frames==1,"known-clock shared silence completes a real4095 plus zero1 frame");
    check(allocations==before,"unavailable source allocates no memory");
    cold_local_progress();
    warm_local_progress();
    for(const auto rate:{36000u,48000u})for(const auto packet:{97u,4096u}){
        for(const auto goal:{4095u,4096u,4097u})local_partition(rate,packet,goal);
        local_boundaries(rate,packet);late_provider(rate,packet);local_real_data(rate,packet);
    }
    local_apply(36000);local_apply(48000);
    typed_sources();source_lanes();
    std::puts("PASS unavailable: full backing, cold/warm progress, N-1/N/N+1, 36/48k, 97/4096, clear/epoch/gap/recovery, typed/unknown sources, provider watermarks and lanes, no allocations");
}

void empty_and_resources() {
    Fixture f;const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;stamp.has_sample_interval=true;
    const NumericView empty{&f.input,std::as_bytes(std::span(f.ingress)),{&plane,1},{0,1}};
    const auto status=f.plan->process_numeric_ports(1,{stamp,empty},*f.context,{}, {Observed::output,nullptr,nullptr,&f.seen});
    check(status!=Status::ok && f.seen.frames==0,"empty ingress rejected without invented PCM or zero result");
    stream(f,4095,97);check(f.seen.frames==0,"short EOF leaves incomplete window unpublished");
    auto p=profile();p.admission.max_nodes=5;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(f.graph,p,plan,context)==Status::exhausted && !plan && !context,"explicit resource limits reject atomically");
}
// Controlled source-model integration, not real-audio instrument recognition or
// perceived A3. The generator's schedule is used only to construct PCM here.
namespace r=dsp_kernels::rhythm;
using C1Access=dataflow_runtime::detail::StreamingRhythmTestAccess;
using rhythm_replay::detail::StreamingTimingAdapter;
using rhythm_replay::detail::StreamingIngressStatus;
constexpr NodeId c1_analyzer=12001;
constexpr std::size_t c1_source_rate=48000,c1_samples=8*c1_source_rate;
struct C1ManualExecutor final:ReadyTaskExecutor {
    void ready(ReadyTaskQueue&) noexcept override {}
    void completed() noexcept override {}
};
struct C1Clock {
    struct Root {std::uint64_t ticket=0,end=0,offer=0;};
    std::array<Root,4> roots{};
    std::atomic<std::uint64_t> now{UINT64_C(100000000000)};
    static r::ClockReading sample(const void* raw) noexcept {
        auto& self=*const_cast<C1Clock*>(static_cast<const C1Clock*>(raw));return {self.now.fetch_add(1000),1,7,0};
    }
    static bool dependency(const void* raw,std::uint64_t context,std::uint64_t ticket,const FrameStamp&,r::DependencyTiming& value) noexcept {
        const auto& self=*static_cast<const C1Clock*>(raw);
        for(const auto& root:self.roots)if(root.ticket==ticket){
            // End remains ORIGINAL48k ingress samples. No claimed flag64 window
            // coverage or physical qualification is synthesized by this test.
            value={context,ticket,root.end,root.offer,7,0,1};return true;
        }
        return false;
    }
    void accept(std::uint64_t ticket,const FrameStamp& stamp,r::ClockReading offer) {
        const auto at=std::find_if(roots.begin(),roots.end(),[](const auto& root){return !root.ticket;});
        check(at!=roots.end(),"bounded C1 source receipts");*at={ticket,std::uint64_t(stamp.sample_begin)+stamp.sample_count,offer.ns};
    }
    void terminal(std::uint64_t ticket) {
        const auto at=std::find_if(roots.begin(),roots.end(),[ticket](const auto& root){return root.ticket==ticket;});
        check(at!=roots.end(),"C1 terminal belongs to an accepted source");*at={};
    }
    const Root& accepted_root() const {
        const Root* active=nullptr;
        for(const auto& root:roots)if(root.ticket){check(!active,"one C1 source root active during serialized drain");active=&root;}
        check(active,"callback belongs to a retained accepted ingress root");return *active;
    }
};
std::shared_ptr<const StreamingRhythmTimingPort> c1_streaming_port(const std::shared_ptr<C1Clock>& clock,const NumericContract& feature) {
    auto port=std::make_shared<StreamingRhythmTimingPort>();
    port->timing.policy.mapping={1,1,1,1,1,0,0,UINT64_MAX,0,0,1,0,0,0,8191};
    port->timing.clock={C1Clock::sample,clock.get(),clock};port->source_clock_domain=feature.clock.domain;
    port->source_tick_seconds=feature.clock.tick_seconds;port->source_sample_rate=36000;port->kernel_profile=101;
    port->resolve_dependency=C1Clock::dependency;port->user=clock.get();port->owner=clock;port->prepared_context_generation=41;
    port->reserved_bytes=sizeof(C1Clock)+sizeof(StreamingRhythmTimingPort);return port;
}
enum class C1Authority { Scripted, Default, WithLeases, NoIoiLease };
std::shared_ptr<const StreamingRhythmTimingPort> c1_virtual_port(const std::shared_ptr<C1Clock>& clock,const NumericContract& feature,
    std::shared_ptr<StreamingTimingAdapter>& adapter,C1Authority authority) {
    const auto origin=clock->now.load();
    const rhythm_replay::detail::StreamingClockFixture fixture{
        {C1Clock::sample,clock.get(),clock},{1,1,1,1,1,origin,origin,UINT64_MAX,0,0,1,0,0,0,8191}};
    adapter=StreamingTimingAdapter::prepare(clock->roots.size(),41,&fixture);
    check(bool(adapter),"prepare the standard Streaming source ledger with a virtual monotonic provider");
    const auto base=adapter->port(feature.clock,1);
    check(bool(base),"bind standard Streaming dependency lookup and window coverage");
    if(authority==C1Authority::Default)return base;
    auto port=std::make_shared<StreamingRhythmTimingPort>(*base);
    auto& policy=port->timing.policy;
    const auto oracle=rhythm_timing_test::preparation().policy;
    policy.required_lead_s=oracle.required_lead_s;
    policy.visibility_boundary=oracle.visibility_boundary;
    policy.visibility_lag_bound_s=oracle.visibility_lag_bound_s;
    // The test releases eight seconds of PCM, with one additional second
    // budgeted for virtual issue/visibility. Each witness starts in this span.
    policy.leases.fill(9.);
    if(authority==C1Authority::NoIoiLease)policy.leases[unsigned(r::Primitive::IOIGroup)].reset();
    return port;
}
r::ClockReading c1_virtual_offer(C1Clock& clock,StreamingTimingAdapter& adapter,std::uint64_t source_end) {
    const auto due=adapter.origin_ns()+(source_end*UINT64_C(1000000000)+c1_source_rate-1)/c1_source_rate;
    check(clock.now.load()<=due,"virtual packet release does not outrun the declared monotonic schedule");
    clock.now.store(due);
    return adapter.offer_entry(source_end,c1_source_rate,false);
}
void c1_setting(examples::Builder& builder,std::string key,ProcessingParameterValue value) {
    auto& fields=std::get<TransformProcessingParameters>(builder.node(c1_analyzer).parameters).values;
    const auto at=std::find_if(fields.begin(),fields.end(),[&](const auto& field){return field.key==key;});
    if(at!=fields.end())at->value=std::move(value);else fields.push_back({std::move(key),std::move(value)});
}
void c1_route(examples::Builder& builder,unsigned index,unsigned first,unsigned count,const char* kind,unsigned provenance,unsigned group) {
    const auto prefix="accent_"+std::to_string(index)+"_";
    c1_setting(builder,prefix+"first",NumericLiteral{std::uint64_t(first)});
    c1_setting(builder,prefix+"count",NumericLiteral{std::uint64_t(count)});
    c1_setting(builder,prefix+"kind",std::string{kind});
    c1_setting(builder,prefix+"provenance",NumericLiteral{std::uint64_t(provenance)});
    c1_setting(builder,prefix+"group",NumericLiteral{std::uint64_t(group)});
}
NumericProcessingGraph c1_graph(bool positive,bool duplicate,bool contextual=false) {
    auto builder=rhythm_frontend::make({},48000,4096);streaming_rhythm::append(builder,endpoints,{},12000);
    if(contextual)return builder.finish();
    c1_setting(builder,"accent_source_model",std::string{"controlled-signatures.v1"});
    c1_setting(builder,"accent_channel_count",NumericLiteral{std::uint64_t(positive || duplicate?2:1)});
    c1_route(builder,0,0,1,"Bass",101,1);
    if(positive)c1_route(builder,1,32,33,"Hat",201,2);else c1_route(builder,1,0,1,"Bass",102,1);
    return builder.finish();
}
constexpr std::size_t c1_pcm_hop=c1_source_rate/60;
double c1_attack_envelope(std::size_t offset) {
    constexpr auto hop=c1_pcm_hop;
    constexpr auto pi=std::numbers::pi_v<double>;
    if(offset<2*hop)return .5-.5*std::cos(pi*double(offset)/(2*hop));
    if(offset<3*hop)return 1;
    return .5+.5*std::cos(pi*double(offset-3*hop)/hop);
}
double c1_burst(std::size_t sample,std::size_t start,double frequency,std::size_t period=c1_source_rate/2) {
    if(sample<start)return 0;
    const auto offset=(sample-start)%period;
    if(offset>=4*c1_pcm_hop)return 0;
    const auto phase=2*std::numbers::pi_v<double>*frequency*double(offset)/c1_source_rate;
    return .90*c1_attack_envelope(offset)*std::sin(phase);
}
float c1_pcm(std::size_t sample,bool positive) {
    // FFT-bin-centered carriers and a two-hop attack exercise the existing
    // onset detector through the causal Hann window at its calibrated mass.
    constexpr double low=12*36000./4096,high=1024*36000./4096;
    auto value=c1_burst(sample,c1_source_rate/2,low);
    if(positive)value+=c1_burst(sample,3*c1_source_rate/4,high);
    return float(std::nearbyint(32767*value)/32768);
}
float c1_change_pcm(std::size_t sample) {
    constexpr double low=12*36000./4096,high=1024*36000./4096;
    constexpr std::size_t anchor=4*c1_source_rate,new_period=3*c1_source_rate/5;
    const auto bass=sample<anchor+4*c1_pcm_hop?c1_burst(sample,c1_source_rate/2,low):
        c1_burst(sample,anchor+new_period,low,new_period);
    const auto hat=sample<anchor?c1_burst(sample,3*c1_source_rate/4,high):
        c1_burst(sample,anchor+new_period/2,high,new_period);
    const auto sample16=static_cast<std::int16_t>(std::nearbyint(32767*(bass+hat)));
    return float(sample16)/32768;
}
std::uint64_t c1_hash(std::uint64_t hash,std::uint64_t value) {return (hash^value)*UINT64_C(1099511628211);}
std::uint64_t c1_accent_hash(std::uint64_t hash,const r::Accent& event,std::uint16_t mask) {
    hash=c1_hash(hash,std::bit_cast<std::uint64_t>(event.t_obs));hash=c1_hash(hash,std::bit_cast<std::uint32_t>(event.strength));
    hash=c1_hash(hash,unsigned(event.kind));hash=c1_hash(hash,event.provenance);hash=c1_hash(hash,event.group);hash=c1_hash(hash,mask);
    hash=c1_hash(hash,event.t_support.has_value());if(event.t_support)hash=c1_hash(hash,std::bit_cast<std::uint64_t>(*event.t_support));return hash;
}
struct C1Record {
    std::uint64_t source_end=0,window_end=0,hash=0,epoch=0,sequence=0,ticket=0,source_ticket=0,analysis_version=0;
    std::size_t event_count=0;
    std::optional<double> grid_phase,grid_period,next_beat;
};
namespace projection=domain::rhythm_projection;
constexpr std::array c1_decision_ports{projection::Port::Estimates,projection::Port::State,
    projection::Port::Changes,projection::Port::Diagnostics};
struct C1DecisionKey {
    std::uint64_t source_end=0,window_end=0,epoch=0,sequence=0,source_ticket=0,window_ticket=0,analysis_version=0;
    unsigned disposition=0,reason=0;
    bool operator==(const C1DecisionKey&) const=default;
};
struct C1DecisionRow {
    C1DecisionKey key;
    std::array<double,6*projection::estimates.size()> estimates{};
    std::array<double,projection::state.size()> state{};
    std::array<double,2*projection::changes.size()> changes{};
    std::array<std::uint64_t,projection::diagnostics.size()> diagnostics{};
    std::array<double,2*projection::changes.size()> raw_changes{};
    std::optional<double> raw_grid_period,raw_grid_phase;
    std::optional<double> content_end_lower_s;
    std::uint64_t source_offer_ns=0,callback_ns=0;
    unsigned complete=0,available=0,raw_grid_status=0,raw_grid_reason=0,raw_tempo_status=0;
    bool operator==(const C1DecisionRow&) const=default;
};
template<class T,std::size_t N>
void c1_decision_values(std::array<T,N>& target,const NumericView& view,std::size_t width) {
    check(view.actual[0]==N/width && view.actual[1]==width,"actual decision port shape");
    for(std::size_t i=0;i<N;++i)
        check(load_element(view,{0,i/width,i%width},target[i])==Status::ok,"read actual decision port value");
}
void c1_read_decision(C1DecisionRow& row,const NumericView& view,projection::Port port) {
    switch(port) {
    case projection::Port::Estimates:c1_decision_values(row.estimates,view,projection::estimates.size());break;
    case projection::Port::State:c1_decision_values(row.state,view,1);break;
    case projection::Port::Changes:c1_decision_values(row.changes,view,projection::changes.size());break;
    case projection::Port::Diagnostics:c1_decision_values(row.diagnostics,view,1);break;
    default:check(false,"recognized decision port");
    }
}
C1DecisionKey c1_decision_key(const NumericPortFrameView& event,const RuntimeContext& context,const C1Clock& clock) {
    const auto& stamp=event.frame.stamp;
    const auto& root=clock.accepted_root();
    check(stamp.has_sample_interval && stamp.sample_begin>=0 && stamp.sample_count==4096,"decision belongs to an actual full FFT window");
    const auto window_end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;
    check(event.causal_ticket && 4*window_end<=3*root.end,"accepted RAW48k prefix covers the decision's W36");
    const auto streaming=context.streaming_publication_receipt(event.publication);
    if(streaming)check(streaming->outer.frame_epoch==stamp.epoch && streaming->outer.frame_sequence==stamp.sequence,"own streaming publication receipt");
    return {root.end,window_end,stamp.epoch,stamp.sequence,root.ticket,event.causal_ticket,
        streaming?streaming->header.analysis_version:0,streaming?unsigned(streaming->header.disposition):0,
        streaming?unsigned(streaming->header.streaming_reason):0};
}
std::array<double,projection::changes.size()> c1_raw_change(const r::Change& change) {
    return {double(change.present),double(change.acoustic_only),change.from_bpm,change.to_bpm,
        change.point_s,change.confirm_s,change.spread,double(change.group),double(change.intervals)};
}
void c1_decision_raw(C1DecisionRow& row,RuntimeContext& context) {
    const auto& raw=C1Access::kernel(context,c1_analyzer).rhythm->output();
    row.raw_grid_status=unsigned(raw.rhythm_grid.status);row.raw_grid_reason=unsigned(raw.rhythm_grid.reason);
    row.raw_tempo_status=unsigned(raw.tempo.status);row.raw_grid_period=raw.grid_period_s;row.raw_grid_phase=raw.grid_phase_s;
    const auto current=c1_raw_change(raw.change),previous=c1_raw_change(raw.previous_episode);
    std::copy(current.begin(),current.end(),row.raw_changes.begin());
    std::copy(previous.begin(),previous.end(),row.raw_changes.begin()+current.size());
}
void c1_decision_timing(C1DecisionRow& row,const NumericPortFrameView& event,const C1Clock& clock,
    const StreamingTimingAdapter& adapter,const StreamingRhythmTimingPort& port) {
    const auto context=adapter.ledger().context_generation();
    const auto source=adapter.ledger().find(context,row.key.source_ticket);
    check(source && source->accepted_source_end==row.key.source_end,"published window retains the original Streaming ledger entry");
    r::DependencyTiming dependency;
    check(port.resolve_dependency(port.user,context,source->ticket,event.frame.stamp,dependency) &&
        dependency.flags==127 && dependency.accepted_source_end==row.key.source_end,
        "standard Streaming resolver certifies the delivered W36 interval within the accepted RAW48k prefix");
    const auto& policy=port.timing.policy;
    const auto& mapping=policy.mapping;
    const auto content=window_content_time(event.frame.stamp,port.source_sample_rate,policy.window,
        {mapping.source_origin_sample,mapping.source_origin_s,mapping.coordinate_error_s});
    check(content.available() && content.bounds_known,"published window retains corrected content bounds");
    row.content_end_lower_s=content.end_bounds.lower;
    check(row.available==15 && row.key.disposition==unsigned(StreamingOutcomeDisposition::Issued),"virtual Streaming actually publishes the complete decision cohort");
    check(row.diagnostics[17]==row.key.analysis_version && (row.diagnostics[19]&256),
        "published payload carries its sealed analysis version and owner linearization clock");
    row.source_offer_ns=source->offer_monotonic_ns;
    row.callback_ns=C1Clock::sample(&clock).ns;
    check(row.source_offer_ns<=row.diagnostics[24] && row.diagnostics[24]<=row.callback_ns,
        "actual virtual source offer, owner linearization and callback are ordered");
}
struct C1DecisionCapture {
    std::vector<C1DecisionRow> rows=std::vector<C1DecisionRow>(512);
    std::size_t used=0;
    const StreamingTimingAdapter* adapter=nullptr;
    const StreamingRhythmTimingPort* timing_port=nullptr;
    void record(const NumericPortFrameView& event,RuntimeContext& context,const C1Clock& clock) {
        const auto port=projection::Port(event.identity.port);
        const auto at=std::find(c1_decision_ports.begin(),c1_decision_ports.end(),port);
        if(at==c1_decision_ports.end())return;
        const auto bit=1U<<std::size_t(at-c1_decision_ports.begin());
        const auto key=c1_decision_key(event,context,clock);
        check(used<rows.size() && key.sequence==used+1,"bounded sequential decision cohorts");
        auto& row=rows[used];
        check(!(row.complete&bit) && (!row.complete || row.key==key),"join decision ports on the same publication and source");
        row.key=key;row.complete|=bit;
        check(event.status==Status::ok || event.status==Status::unavailable,"actual decision port availability");
        if(event.status==Status::ok && event.frame.stamp.available){
            const auto* view=std::get_if<NumericView>(&event.frame.payload);
            check(view,"actual numeric decision payload");c1_read_decision(row,*view,port);row.available|=bit;
        }
        if(row.complete!=15)return;
        if(adapter)c1_decision_timing(row,event,clock,*adapter,*timing_port);
        c1_decision_raw(row,context);++used;
    }
};
struct C1OctaveCandidate {
    std::array<double,projection::alternatives.size()> published{};
    r::Hierarchy accent;
    std::optional<double> tactus_phase,tactus_t_obs;
};
struct C1OctaveRow {
    C1DecisionKey key;
    std::array<double,projection::octave.size()> octave{};
    std::array<C1OctaveCandidate,42> candidates{};
    std::size_t count=0;
    unsigned complete=0,tempo_status=0,tempo_reason=0,schedule=0,reset=0;
    std::optional<double> last_acf_t_obs;
    r::ClippingStatistics clipping;
};
void c1_octave_alternatives(C1OctaveRow& row,const NumericView& view) {
    const auto columns=projection::alternatives.size();
    check(view.actual[0]<=row.candidates.size() && view.actual[1]==columns,"published Alternatives13 shape");
    row.count=view.actual[0];
    for(std::size_t i=0;i<row.count;++i)
        for(std::size_t j=0;j<columns;++j)
            check(load_element(view,{0,i,j},row.candidates[i].published[j])==Status::ok,"published alternative value");
}
void c1_octave_raw(C1OctaveRow& row,const r::Analyzer& analyzer) {
    const auto& raw=analyzer.output();
    check(row.count==raw.candidate_count && row.octave[1]==unsigned(raw.octave.status) &&
        row.octave[2]==unsigned(raw.octave.reason),"same public and internal octave cohort");
    for(std::size_t i=0;i<row.count;++i){
        const auto& source=raw.candidates[i];
        auto& target=row.candidates[i];
        check(target.published[1]==source.bpm && target.published[2]==source.period_s && target.published[3]==source.score,
            "same public alternative and internal candidate");
        target.accent=source.accent;
        target.tactus_phase=source.tactus_phase;
        target.tactus_t_obs=source.tactus_t_obs;
    }
    row.tempo_status=unsigned(raw.tempo.status);row.tempo_reason=unsigned(raw.tempo.reason);
    row.schedule=unsigned(raw.schedule);row.reset=unsigned(raw.reset);
    row.last_acf_t_obs=raw.last_acf_t_obs;row.clipping=analyzer.clipping_statistics();
}
struct C1OctaveCapture {
    std::vector<C1OctaveRow> rows=std::vector<C1OctaveRow>(512);
    std::size_t used=0;
    void record(const NumericPortFrameView& event,RuntimeContext& context,const C1Clock& clock) {
        const auto port=projection::Port(event.identity.port);
        if(port!=projection::Port::Alternatives && port!=projection::Port::Octave)return;
        const auto key=c1_decision_key(event,context,clock);
        check(used<rows.size() && key.sequence==used+1,"bounded sequential octave cohorts");
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        check(view && event.status==Status::ok && event.frame.stamp.available,"actual octave diagnostic payload");
        const auto bit=port==projection::Port::Alternatives?1U:2U;
        auto& row=rows[used];
        check(!(row.complete&bit) && (!row.complete || row.key==key),"same delivered octave and alternatives key");
        row.key=key;row.complete|=bit;
        if(port==projection::Port::Alternatives)c1_octave_alternatives(row,*view);
        else c1_decision_values(row.octave,*view,1);
        if(row.complete!=3)return;
        c1_octave_raw(row,*C1Access::kernel(context,c1_analyzer).rhythm);++used;
    }
};
struct ContextualGapCapture {
    StreamingPublicationReceipt key;
    r::ContextualAccent current;
    std::array<r::ContextualAccent,10> attacks{};
    std::uint64_t ingress=0,version=0;
    unsigned complete=0,used=0,empty=0,gaps=0;
    static void receive(void* raw,const StreamingPublicationReceipt& key,std::uint64_t ingress,
                        std::uint64_t owner,const r::ContextualAccent& estimate) noexcept {
        auto& self=*static_cast<ContextualGapCapture*>(raw);
        check(!self.complete && key.header.disposition==StreamingOutcomeDisposition::Issued &&
              key.header.key_presence_mask==15 && key.header.prepared_context_generation==41 &&
              key.header.analysis_version==self.version+1 && key.header.kernel_profile==2 && key.outer.frame_epoch==1,
              "contextual sidecar receives a new complete issued K in the same bound source epoch");
        check(estimate.result_ready_ns && *estimate.result_ready_ns<=owner,"sidecar readiness is bounded by the actual owner clock");
        self.key=key;self.current=estimate;self.ingress=ingress;self.version=key.header.analysis_version;
    }
    void acoustic(const NumericPortFrameView& event) const {
        const auto& view=std::get<NumericView>(event.frame.payload);
        check(event.status==Status::ok && event.frame.stamp.available && view.actual[0]==unsigned(bool(current.event_sequence)),
              "issued acoustic p14/p15 carries the exact presence of the contextual candidate");
        if(!current.event_sequence)return;
        if(event.identity.port==unsigned(projection::Port::Events)){
            std::array<double,projection::events.size()> values{};c1_decision_values(values,view,values.size());
            check(current.t_obs==values[0] && values[2]==unsigned(r::Kind::Unknown) && values[4]==0,
                  "context uses the same ordinary group0 acoustic event on p14");
        }else{
            std::array<std::uint64_t,1> value{};c1_decision_values(value,view,1);
            check(value.front()==current.event_sequence,"exact UInt64 p15 agrees with the sidecar event identity");
        }
    }
    void record(const NumericPortFrameView& event,const RuntimeContext& context,const C1Clock& clock) {
        const auto receipt=context.streaming_publication_receipt(event.publication);
        const auto& root=clock.accepted_root();
        check(receipt && *receipt==key && ingress==root.ticket && event.causal_ticket && event.identity.port<20,
              "all twenty existing outputs agree with the sidecar K and accepted RAW root");
        const auto bit=1U<<event.identity.port;check(!(complete&bit),"owner publishes each expected port once per K");complete|=bit;
        if(event.identity.port==unsigned(projection::Port::Events) || event.identity.port==unsigned(projection::Port::EventSequence))acoustic(event);
        if(complete!=(1U<<20)-1)return;
        complete=0;
        if(version>1 && event.frame.stamp.discontinuity)++gaps;
        if(current.event_sequence){
            check(used<attacks.size() && (!used || current.event_sequence>attacks[used-1].event_sequence),
                  "same-epoch acoustic IDs are unique across the real PCM break");
            attacks[used++]=current;
        }else{
            check(current.status==r::ContextualAccentStatus::NoFinalizedCandidate && !current.salience,
                  "a window without a finalized candidate remains distinct from an evaluated or unproved candidate");
            ++empty;
        }
    }
};
struct C1Capture {
    RuntimeContext* context=nullptr;C1Clock* clock=nullptr;bool streaming=false;
    StreamingTimingAdapter* adapter=nullptr;
    C1DecisionCapture* decisions=nullptr;
    C1OctaveCapture* octaves=nullptr;
    ContextualGapCapture* contextual=nullptr;
    std::array<C1Record,512> rows{};std::array<r::Accent,256> events{};
    std::array<std::uint16_t,256> event_routes{};
    std::size_t frames=0,event_count=0,hierarchies=0,bass=0,hat=0;std::uint64_t offered_end=0;
    std::size_t grid_frames=0;
    std::uint64_t first_grid_source_end=0;
    void inspect_grid(const r::Output& output,std::uint64_t source_end) {
        if(output.rhythm_grid.status!=r::Status::Determined)return;
        if(!grid_frames)first_grid_source_end=source_end;
        ++grid_frames;
        check(output.grid_period_s==.5 && output.grid_phase_s.has_value(),"resolved grid follows the controlled half-second source");
    }
    void inspect_hierarchy(const r::Output& output) {
        for(std::size_t i=0;i<output.candidate_count;++i)if(output.candidates[i].accent.available){
            const auto& hierarchy=output.candidates[i].accent;
            check(hierarchy.strong_count>=3 && hierarchy.weak_count>=2,"actual hierarchy satisfies existing event count gates");++hierarchies;
        }
    }
    std::uint64_t store_events(const r::Output& output,std::span<const r::Accent> observations,std::span<const std::uint16_t> routes,double observed) {
        check(output.event_count==observations.size() && routes.size()==observations.size(),"actual source-owned Accent batch reaches Analyzer once");
        std::uint64_t hash=UINT64_C(1469598103934665603);
        for(std::size_t i=0;i<observations.size();++i){
            const auto& actual=output.events[i].observation;const auto& owned=observations[i];
            check(actual.t_obs==owned.t_obs && actual.strength==owned.strength && actual.kind==owned.kind,"actual measured Accent values reach raw output");
            check(actual.provenance==owned.provenance && actual.group==owned.group && actual.t_support==owned.t_support,"original controlled provenance/support retained");
            check(actual.t_support && actual.t_obs<=*actual.t_support && *actual.t_support<=observed,"informative confirmation is causal content, not physical readiness");
            check(event_count<events.size(),"bounded C1 event evidence");events[event_count]=actual;event_routes[event_count++]=routes[i];
            bass+=actual.kind==r::Kind::Bass;hat+=actual.kind==r::Kind::Hat;hash=c1_accent_hash(hash,actual,routes[i]);
        }
        return hash;
    }
    void record(const NumericPortFrameView& event) {
        check(frames<rows.size(),"bounded C1 frame evidence");const auto& stamp=event.frame.stamp;
        check(stamp.has_sample_interval && stamp.sample_begin>=0 && stamp.sample_count==4096,"actual C1 full FFT window");
        check(event.causal_ticket && event.causal_frame.has_sample_interval && event.causal_frame.sample_begin>=0,"C1 output retains its rebased36k window cause");
        // analysis_frame_node rebases causal_frame to the36k window. The
        // original48k ingress remains in the single accepted root until END.
        const auto source_end=clock->accepted_root().end;
        const auto window_end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;
        check(source_end==offered_end && window_end*4<=source_end*3,"retained accepted48k prefix covers36k window, without a physical timing certificate");
        const auto& kernel=C1Access::kernel(*context,c1_analyzer);const auto& raw=kernel.rhythm->output();
        check(raw.history_frames==frames+1,"serialized callback inspects its own current Analyzer update");
        const auto observations=dataflow_runtime::detail::rhythm_accent_observations(kernel);
        const auto routes=dataflow_runtime::detail::rhythm_accent_contributions(kernel);
        const auto observed=(double(stamp.sample_begin)+(streaming?2048:0))/36000;
        const auto hash=store_events(raw,observations,routes,observed);inspect_hierarchy(raw);
        inspect_grid(raw,source_end);
        const auto receipt=context->streaming_publication_receipt(event.publication);
        rows[frames++]={source_end,window_end,hash,stamp.epoch,stamp.sequence,event.causal_ticket,clock->accepted_root().ticket,
            receipt?receipt->header.analysis_version:0,raw.event_count,raw.grid_phase_s,raw.grid_period_s,raw.next_beat_s};
    }
    static void receive(void* raw,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output || event.identity.node!=c1_analyzer)return;
        auto& self=*static_cast<C1Capture*>(raw);
        if(self.decisions){self.decisions->record(event,*self.context,*self.clock);return;}
        if(self.octaves){self.octaves->record(event,*self.context,*self.clock);return;}
        if(self.contextual){self.contextual->record(event,*self.context,*self.clock);return;}
        if(event.identity.port!=0)return;
        check(event.status==Status::ok || event.status==Status::unavailable,"C1 normal output status");
        if(self.streaming){
            const auto receipt=self.context->streaming_publication_receipt(event.publication);
            check(receipt && (receipt->header.flags&std::uint32_t(StreamingOutcomeFlag::AnalysisAccepted)),"real Streaming frame path accepted the observation");
            check(receipt->header.disposition==StreamingOutcomeDisposition::Issued || receipt->header.disposition==StreamingOutcomeDisposition::IssuedUnavailable,"Streaming C1 cohort issued without hidden refusal");
        }
        self.record(event);
    }
    static void terminal(void* raw,const NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<C1Capture*>(raw);
        check(event.status==Status::ok,"C1 ingress terminates successfully");
        if(self.adapter)check(self.adapter->terminal(event.ticket)==StreamingIngressStatus::Ok,"Streaming ledger retires its accepted root");
        self.clock->terminal(event.ticket);
    }
    NumericRuntimeCallbacks callbacks() {return {receive,nullptr,nullptr,this,terminal};}
};
struct C1Fixture {
    C1ManualExecutor workers;std::shared_ptr<C1Clock> clock=std::make_shared<C1Clock>();
    NumericProcessingGraph graph;NumericContract input;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    std::shared_ptr<StreamingTimingAdapter> adapter;
    std::shared_ptr<const StreamingRhythmTimingPort> timing_port;
    C1Capture seen;std::array<float,4096> ingress{};std::size_t position=0;std::uint64_t sequence=0;
    explicit C1Fixture(bool positive,bool duplicate,bool streaming,C1Authority authority=C1Authority::Scripted,
        ContextualGapCapture* contextual=nullptr):graph(c1_graph(positive,duplicate,contextual!=nullptr)) {
        input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());auto settings=profile();
        settings.ready_task_executor=&workers;settings.ready_task_workers=1;settings.ready_task_slots=4;
        if(contextual)settings.streaming_contextual_accent={ContextualGapCapture::receive,contextual};
        if(streaming){
            const auto at=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==c1_analyzer;});
            check(at!=graph.nodes.end(),"configured C1 Analyzer exists");
            const auto feature=std::get<NumericContract>(at->inputs[0].contract.view());
            timing_port=authority==C1Authority::Scripted?c1_streaming_port(clock,feature):c1_virtual_port(clock,feature,adapter,authority);
            settings.streaming_rhythm_timing=timing_port;
        }
        check(PreparedGraph::prepare_numeric(graph,settings,plan,context)==Status::ok,"prepare ordinary shared PCM C1 graph");
        seen.context=context.get();seen.clock=clock.get();seen.streaming=streaming;seen.adapter=adapter.get();seen.contextual=contextual;
    }
    void drain() {
        for(unsigned turns=0;context->has_pending_tasks();++turns){
            check(turns<8192,"bounded C1 inline execution");context->ready_task_queue()->run_one();
            check(plan->commit_ready_tasks(*context,{},seen.callbacks())==Status::ok,"C1 owner drains each computed task");
        }
    }
    void feed(std::span<const float> samples,bool discontinuity=false) {
        check(!samples.empty() && samples.size()<=ingress.size(),"bounded C1 PCM packet");std::copy(samples.begin(),samples.end(),ingress.begin());
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=1;stamp.sequence=++sequence;
        stamp.sample_begin=stamp.timestamp_ticks=std::int64_t(position);stamp.sample_count=samples.size();stamp.has_sample_interval=true;
        stamp.discontinuity=discontinuity;
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&input,std::as_bytes(std::span(ingress)),{&plane,1},{samples.size(),1}};
        seen.offered_end=position+samples.size();
        const auto offer=adapter?c1_virtual_offer(*clock,*adapter,seen.offered_end):C1Clock::sample(clock.get());
        const auto before=allocations;
        const auto submission=plan->submit_numeric_ports(1,0,{stamp,view},*context,{},seen.callbacks());
        check(submission.admission==NumericAdmission::Accepted,"actual C1 PCM source ingress accepted");
        if(adapter)check(adapter->accepted(submission.ticket,stamp,offer)==StreamingIngressStatus::Ok,"standard Streaming ledger binds actual RAW48k ingress");
        clock->accept(submission.ticket,stamp,offer);drain();
        check(allocations==before,"no C1 hot-path C++ allocations");position+=samples.size();
    }
};
std::vector<float> contextual_gap_segment() {
    constexpr std::array attacks{60000U,72000U,84000U,96000U,120000U};
    std::array<float,1680> burst{};std::uint32_t noise=19;
    for(auto& value:burst){
        noise=1664525U*noise+1013904223U;
        value=float(int(noise>>16)/2-16384)/32768.f;
    }
    std::vector<float> samples(3*c1_source_rate);
    for(const auto start:attacks)std::copy(burst.begin(),burst.end(),samples.begin()+start);
    return samples;
}
void check_contextual_episode(std::span<const r::ContextualAccent,5> events) {
    for(const auto& event:events.first<4>())
        check(event.status==r::ContextualAccentStatus::ContextUnavailable && event.event_sequence && !event.salience,
              "each actual first-four candidate lacks sufficient contextual history after warmup or discontinuity");
    const auto& predicted=events.back();
    check(predicted.status==r::ContextualAccentStatus::Predicted && predicted.salience &&
          std::abs(*predicted.salience-1./3)<1e-12 && predicted.t_support && predicted.t_obs && predicted.t_support>=predicted.t_obs &&
          predicted.source_offer_ns && predicted.input_ready_ns && predicted.source_offer_ns<=predicted.input_ready_ns &&
          predicted.input_ready_ns<=predicted.result_ready_ns,"fifth real candidate regains the expected causal prediction and timing proof");
    for(std::size_t index=0;index<events.size();++index)
        check(events[index].event_sequence==predicted.supporting_events[index],"prediction uses exactly its own uninterrupted five-event episode");
}
void contextual_gap_from_pcm() {
    ContextualGapCapture capture;C1Fixture fixture(false,false,true,C1Authority::Default,&capture);
    const auto pcm=contextual_gap_segment();
    for(const bool boundary:{false,true})for(std::size_t offset=0;offset<pcm.size();offset+=4096)
        fixture.feed(std::span(pcm).subspan(offset,std::min<std::size_t>(4096,pcm.size()-offset)),boundary && offset==0);
    check(capture.used==capture.attacks.size() && !capture.complete && capture.empty && capture.gaps==1 &&
          fixture.adapter->ledger().accepted_samples()==2*pcm.size() && !fixture.adapter->ledger().active(),
          "one real interruption between two complete accepted same-provider PCM segments");
    check_contextual_episode(std::span(capture.attacks).first<5>());
    check_contextual_episode(std::span(capture.attacks).last<5>());
    check(capture.attacks[4].window_start_sample && capture.attacks[4].window_start_sample<3*36000 &&
          capture.attacks[5].window_start_sample && capture.attacks[5].window_start_sample>=3*36000,
          "the certified episodes fall on their own sides of the actual boundary");
}
void c1_stream(C1Fixture& fixture,bool positive,std::size_t zero_after=c1_samples,std::span<const float> pcm={}) {
    std::array<float,4096> input{};
    while(fixture.position<c1_samples){
        auto end=std::min(c1_samples,fixture.position+input.size());
        for(const auto cut:{std::size_t{24000},std::size_t{192000}})if(fixture.position<cut)end=std::min(end,cut);
        const auto count=end-fixture.position;
        for(std::size_t i=0;i<count;++i){
            const auto at=fixture.position+i;input[i]=at<zero_after?(pcm.empty()?c1_pcm(at,positive):pcm[at]):0;
        }
        fixture.feed(std::span(input).first(count));
    }
}
void c1_positive_contract(const C1Fixture& fixture) {
    check(fixture.seen.frames>400 && fixture.seen.bass>=3 && fixture.seen.hat>=2,"real PCM yields both declared source roles");
    check(fixture.seen.hierarchies>0,"actual PCM classified evidence reaches existing Hierarchy gates");
    check(fixture.seen.grid_frames && fixture.seen.first_grid_source_end>72000,
        "controlled PCM anchors a grid after at least three observed Bass pulses");
    for(std::size_t i=0;i<fixture.seen.event_count;++i){
        const auto& event=fixture.seen.events[i];
        if(event.kind==r::Kind::Bass)check(event.group==1 && event.provenance==101 && fixture.seen.event_routes[i]==1,"Bass controlled component retained");
        else check(event.kind==r::Kind::Hat && event.group==2 && event.provenance==201 && fixture.seen.event_routes[i]==2,"Hat controlled component retained");
    }
}
void c1_same_source_contract(const C1Fixture& single,const C1Fixture& duplicate) {
    check(single.seen.event_count>0 && single.seen.event_count==duplicate.seen.event_count,"two views of one actual source do not double acoustic event count");
    check(!single.seen.hat && !duplicate.seen.hat && !single.seen.hierarchies && !duplicate.seen.hierarchies,"one physical source yields no independent weak group");
    check(!single.seen.grid_frames && !duplicate.seen.grid_frames,"a single group cannot promote an anchored grid");
    for(std::size_t i=0;i<single.seen.event_count;++i){
        const auto& a=single.seen.events[i];const auto& b=duplicate.seen.events[i];
        check(a.t_obs==b.t_obs && a.strength==b.strength && a.kind==b.kind,"fusion retains the measured single-source acoustic occurrence");
        check(a.provenance==101 && b.provenance==101 && a.group==1 && b.group==1,"view IDs never fabricate independent source groups");
        check(single.seen.event_routes[i]==1 && duplicate.seen.event_routes[i]==3,"owned masks retain both views separately from event count");
    }
}
void c1_prefix_contract(const C1Fixture& baseline,const C1Fixture& altered,std::size_t cut) {
    std::size_t compared=0,events=0,grids=0;
    for(std::size_t i=0;i<baseline.seen.frames;++i){
        const auto& a=baseline.seen.rows[i];if(a.source_end>cut || a.window_end*4>cut*3)break;
        check(i<altered.seen.frames,"altered future retains the complete actually consumed prefix");const auto& b=altered.seen.rows[i];
        check(a.source_end==b.source_end && a.window_end==b.window_end && a.hash==b.hash && a.event_count==b.event_count,"C1 common prefix invariant uses actual ingress/window cutoff, not informative support alone");
        check(a.grid_phase==b.grid_phase && a.grid_period==b.grid_period && a.next_beat==b.next_beat,
            "changed future leaves actual grid and predictions unchanged in the consumed prefix");
        ++compared;events+=a.event_count;
        grids+=a.grid_phase.has_value();
    }
    check(compared>0,"causal prefix comparison reached actual FFT frames");
    if(cut==24000)check(!events && !grids,"unconsumed first attack at .5s cannot produce an event or grid");
    else check(events>0 && grids>0,"long prefix comparison includes actual classified events and grids");
    check(baseline.seen.event_count>altered.seen.event_count,"changed future is nonvacuous while prefix stays identical");
}
void c1_trace(const C1Fixture& fixture,const char* scenario) {
    const auto& capture=fixture.seen;
    std::printf("C1_SUMMARY {\"scenario\":\"%s\",\"streaming\":%u,\"frames\":%zu,\"events\":%zu,\"hierarchies\":%zu}\n",
        scenario,unsigned(capture.streaming),capture.frames,capture.event_count,capture.hierarchies);
    std::printf("C1_GRID {\"scenario\":\"%s\",\"streaming\":%u,\"frames\":%zu,\"first_source_end\":%llu}\n",
        scenario,unsigned(capture.streaming),capture.grid_frames,static_cast<unsigned long long>(capture.first_grid_source_end));
    for(std::size_t i=0;i<capture.event_count;++i){
        const auto& event=capture.events[i];
        std::printf("C1_ACCENT {\"scenario\":\"%s\",\"streaming\":%u,\"index\":%zu,\"t_obs\":%.17g,\"strength\":%.9g,\"kind\":%u,\"provenance\":%u,\"group\":%u,\"t_support\":%.17g,\"routes\":%u}\n",
            scenario,unsigned(capture.streaming),i,event.t_obs,double(event.strength),unsigned(event.kind),event.provenance,event.group,
            event.t_support.value_or(-1),unsigned(capture.event_routes[i]));
    }
    for(std::size_t i=0;i<capture.frames;++i){
        const auto& row=capture.rows[i];
        std::printf("C1_FRAME {\"scenario\":\"%s\",\"streaming\":%u,\"index\":%zu,\"source_end\":%llu,\"window_end\":%llu,\"epoch\":%llu,\"sequence\":%llu,\"window_causal_ticket\":%llu,\"accepted_source_ticket\":%llu,\"analysis_version\":%llu,\"hash\":%llu,\"events\":%zu}\n",
            scenario,unsigned(capture.streaming),i,static_cast<unsigned long long>(row.source_end),static_cast<unsigned long long>(row.window_end),
            static_cast<unsigned long long>(row.epoch),static_cast<unsigned long long>(row.sequence),static_cast<unsigned long long>(row.ticket),static_cast<unsigned long long>(row.source_ticket),
            static_cast<unsigned long long>(row.analysis_version),static_cast<unsigned long long>(row.hash),row.event_count);
    }
}
std::vector<float> c1_pcm_file(const char* path) {
    auto* file=std::fopen(path,"rb");check(file,"open explicit C1 Float32 PCM evidence");
    std::vector<float> result(c1_samples);const auto count=std::fread(result.data(),sizeof(float),result.size(),file);
    const auto extra=std::fgetc(file);std::fclose(file);
    check(count==result.size() && extra==EOF,"exact eight-second mono48k Float32 extent");
    check(std::all_of(result.begin(),result.end(),[](float value){return std::isfinite(value) && std::abs(value)<=1;}),"finite normalized C1 PCM");
    return result;
}
template<class T,std::size_t N>
void c1_emit_array(const std::array<T,N>& values,bool available) {
    if(!available){std::printf("null");return;}
    std::putchar('[');
    for(std::size_t i=0;i<N;++i){
        if(i)std::putchar(',');
        if constexpr(std::is_same_v<T,double>)std::printf("%.17g",values[i]);
        else std::printf("%llu",static_cast<unsigned long long>(values[i]));
    }
    std::putchar(']');
}
void c1_emit_optional(std::optional<double> value) {
    if(value)std::printf("%.17g",*value);
    else std::printf("null");
}
void c1_emit_decision(const C1DecisionRow& row,const char* scenario,bool streaming) {
    const auto& key=row.key;
    const std::array identity{key.source_end,key.window_end,key.epoch,key.sequence,key.source_ticket,key.window_ticket,key.analysis_version};
    std::printf("C1_DECISION {\"scenario\":\"%s\",\"streaming\":%u,\"identity\":",scenario,unsigned(streaming));
    c1_emit_array(identity,true);
    std::printf(",\"disposition\":%u,\"streaming_reason\":%u,\"raw_grid\":%u,\"raw_grid_reason\":%u,\"raw_tempo\":%u",
        key.disposition,key.reason,row.raw_grid_status,row.raw_grid_reason,row.raw_tempo_status);
    std::printf(",\"raw_grid_period\":");c1_emit_optional(row.raw_grid_period);
    std::printf(",\"raw_grid_phase\":");c1_emit_optional(row.raw_grid_phase);
    if(row.callback_ns){
        std::printf(",\"source_offer_ns\":%llu,\"callback_ns\":%llu,\"content_end_lower_s\":",
            static_cast<unsigned long long>(row.source_offer_ns),static_cast<unsigned long long>(row.callback_ns));
        c1_emit_optional(row.content_end_lower_s);
    }
    std::printf(",\"raw_changes\":");c1_emit_array(row.raw_changes,true);
    std::printf(",\"estimates\":");c1_emit_array(row.estimates,row.available&1);
    std::printf(",\"state\":");c1_emit_array(row.state,row.available&2);
    std::printf(",\"changes\":");c1_emit_array(row.changes,row.available&4);
    std::printf(",\"diagnostics\":");c1_emit_array(row.diagnostics,row.available&8);std::puts("}");
}
std::vector<C1DecisionRow> c1_decision_run(std::span<const float> pcm,bool streaming,std::size_t cut,const char* scenario) {
    C1DecisionCapture capture;
    {
        C1Fixture fixture(true,false,streaming);
        fixture.seen.decisions=&capture;
        c1_stream(fixture,true,cut,pcm);
    }
    capture.rows.resize(capture.used);
    check(capture.rows.size()>400,"actual decision trace spans the complete PCM run");
    for(const auto& row:capture.rows)c1_emit_decision(row,scenario,streaming);
    return std::move(capture.rows);
}
void c1_decision_prefix(std::span<const C1DecisionRow> baseline,std::span<const C1DecisionRow> altered,std::size_t cut) {
    check(baseline.size()==altered.size(),"future alteration preserves trace length");
    std::size_t checked=0;bool later_difference=false;
    for(std::size_t i=0;i<baseline.size();++i){
        const auto& key=baseline[i].key;
        if(key.source_end<=cut && 4*key.window_end<=3*cut){
            check(baseline[i]==altered[i],"actual published decision is identical before the accepted PCM cutoff");++checked;
        }else later_difference|=baseline[i]!=altered[i];
    }
    check(checked && later_difference,"decision prefix is compared and changed suffix changes the trace");
}
void controlled_c1_decisions(std::span<const float> constant,std::span<const float> dynamic) {
    std::puts("C1_DECISION_IDENTITY [\"source_end_48k\",\"window_end_36k\",\"epoch\",\"sequence\",\"source_ticket\",\"window_ticket\",\"analysis_version\"]");
    for(const bool streaming:{false,true}){
        const auto baseline=c1_decision_run(constant,streaming,c1_samples,"constant");
        const auto early=c1_decision_run(constant,streaming,24000,"prefix-24000");c1_decision_prefix(baseline,early,24000);
        const auto later=c1_decision_run(constant,streaming,192000,"prefix-192000");c1_decision_prefix(baseline,later,192000);
        c1_decision_run(dynamic,streaming,c1_samples,"change");
    }
}
struct C1VirtualRun {
    std::vector<C1DecisionRow> rows;
    std::uint64_t clock_origin_ns;
};
C1VirtualRun c1_qualified_run(std::span<const float> pcm,C1Authority authority) {
    C1DecisionCapture capture;
    C1Fixture fixture(true,false,true,authority);
    capture.adapter=fixture.adapter.get();capture.timing_port=fixture.timing_port.get();
    fixture.seen.decisions=&capture;
    c1_stream(fixture,true,c1_samples,pcm);
    const auto& ledger=fixture.adapter->ledger();
    check(ledger.accepted_samples()==c1_samples && ledger.active()==0,"virtual run drains the exact Streaming PCM input");
    capture.rows.resize(capture.used);
    return {std::move(capture.rows),fixture.adapter->origin_ns()};
}
double c1_virtual_time(std::uint64_t ns,std::uint64_t origin) {
    check(ns>=origin,"Streaming time is in the pinned virtual clock epoch");
    return double(ns-origin)/1e9;
}
bool c1_state_has(const C1DecisionRow& row,unsigned bit) {
    return (std::uint32_t(row.state[0])&bit)!=0;
}
void c1_check_default_authority(const C1DecisionRow& yes,const C1DecisionRow& no) {
    constexpr auto grid=2*projection::estimates.size();
    check(yes.key==no.key && yes.raw_grid_status==no.raw_grid_status && yes.raw_changes==no.raw_changes &&
        yes.raw_grid_period==no.raw_grid_period && yes.raw_grid_phase==no.raw_grid_phase,
        "caller timing authority keeps the same causal PCM and raw decisions");
    check(no.estimates[grid+1]==unsigned(projection::Status::Unknown) && !c1_state_has(no,1U<<4) &&
        no.changes[0]==0 && no.changes[9]==0,"default authority cannot qualify any grid, forecast or change");
}
void c1_check_change_episode(std::span<const double> change,const C1DecisionRow& row,double owner) {
    check(change[1]==0 && change[2]==120 && change[3]==100 && change[7]==1 && change[8]==3,
        "actual published episode confirms a typed 120 to 100 BPM change after three intervals");
    check(row.key.source_end>=278400 && row.content_end_lower_s && *row.content_end_lower_s>=5.8,
        "published tempo change uses PCM including the third new interval");
    check(change[4]<change[5] && change[5]<=owner && std::abs(change[5]-change[4]-1.8)<1e-6,
        "Changes17 preserves distinct point and observed confirmation clocks");
}
void c1_check_timely(const C1DecisionRow& row,double owner) {
    constexpr auto grid=2*projection::estimates.size();
    constexpr std::size_t grid_clocks=35+20;
    constexpr unsigned fields=projection::state_forecast_target_nominal_s | projection::state_publication_upper_s |
        projection::state_forecast_target_lower_s | projection::state_forecast_lead_lower_s;
    check(row.estimates[grid+1]==unsigned(projection::Status::Determined) &&
        row.estimates[grid+18]==unsigned(projection::TemporalStatus::CertifiedFresh) &&
        row.diagnostics[31]==unsigned(projection::ForecastDisposition::Timely) &&
        row.diagnostics[34]==unsigned(projection::ForecastHorizonCertificate::CertifiedPredictedGrid),
        "qualified State16 belongs to a fresh, horizon-certified grid");
    check((std::uint32_t(row.state[0])&fields)==fields && row.state[5]==row.state[12] &&
        row.state[15]>=owner && row.state[16]>row.state[15] && row.state[21]>=.17,
        "actual target and published lead bounds satisfy the caller's .17s owner deadline");
    const auto* receipts=row.diagnostics.data()+grid_clocks;
    check((receipts[7]&15)==15 && receipts[1]<=receipts[2] && receipts[2]<=receipts[3] && receipts[3]<=row.diagnostics[24],
        "forecast carries the ordered source, materialized input and result-ready clocks of the sealed grid");
}
double c1_change_truth_tick(double target) {
    constexpr std::array ticks{.5,1.,1.5,2.,2.5,3.,3.5,4.,4.6,5.2,5.8,6.4,7.,7.6};
    return *std::min_element(ticks.begin(),ticks.end(),[target](double a,double b){
        return std::abs(a-target)<std::abs(b-target);
    });
}
struct C1QualificationSummary {
    std::size_t grids=0,timely=0,matched_after_change=0,late=0,episode_rows=0;
    std::uint64_t first_target_sequence=0,first_late_sequence=0,first_change_sequence=0;
    std::uint64_t first_change_source_end=0;
    double first_change_owner_s=0,first_target_s=0,first_target_owner_s=0,first_target_truth_s=0;
    std::array<double,projection::changes.size()> episode{};
};
void c1_record_target(C1QualificationSummary& summary,const C1DecisionRow& row,double owner,double callback) {
    if(row.diagnostics[31]==unsigned(projection::ForecastDisposition::Late)){
        check(!c1_state_has(row,1U<<4),"proved late Streaming forecast does not leak as next beat");
        if(!summary.late)summary.first_late_sequence=row.key.sequence;
        ++summary.late;
    }
    if(!c1_state_has(row,1U<<4))return;
    c1_check_timely(row,owner);++summary.timely;
    const auto truth=c1_change_truth_tick(row.state[5]);
    // The nearest pulse must be in its own cell. The smallest spacing is .5s.
    if(truth<=5.8 || std::abs(row.state[5]-truth)>=.25)return;
    if(callback>=std::min(truth,row.state[5]) || double(row.key.source_end)/c1_source_rate>=truth)return;
    if(!summary.matched_after_change){
        summary.first_target_s=row.state[5];summary.first_target_owner_s=owner;
        summary.first_target_sequence=row.key.sequence;summary.first_target_truth_s=truth;
    }
    ++summary.matched_after_change;
}
void c1_record_change(C1QualificationSummary& summary,const C1DecisionRow& row,double owner) {
    for(const auto at:{0U,9U})if(row.changes[at]){
        const auto change=std::span(row.changes).subspan(at,9);
        c1_check_change_episode(change,row,owner);
        if(!summary.episode_rows){
            summary.first_change_source_end=row.key.source_end;summary.first_change_owner_s=owner;
            summary.first_change_sequence=row.key.sequence;
            std::copy(change.begin(),change.end(),summary.episode.begin());
        }else check(std::equal(change.begin(),change.end(),summary.episode.begin()),"current and previous roles preserve the same change episode");
        ++summary.episode_rows;
    }
}
C1QualificationSummary c1_check_qualification(const C1VirtualRun& qualified,const C1VirtualRun& defaults,const C1VirtualRun& no_ioi) {
    constexpr auto grid=2*projection::estimates.size();
    check(qualified.rows.size()>400 && qualified.rows.size()==defaults.rows.size() &&
        qualified.rows.size()==no_ioi.rows.size(),"all authority profiles publish the entire PCM cohort sequence");
    C1QualificationSummary summary;
    for(std::size_t i=0;i<qualified.rows.size();++i){
        const auto& row=qualified.rows[i];
        c1_check_default_authority(row,defaults.rows[i]);
        const auto& missing=no_ioi.rows[i];
        check(row.key==missing.key && row.raw_grid_status==missing.raw_grid_status && row.raw_changes==missing.raw_changes,
            "withholding the IOI lease leaves the same accepted input and raw evidence");
        check(missing.estimates[grid+1]==unsigned(projection::Status::Unknown) && !c1_state_has(missing,1U<<4),
            "an unknown IOI expiry cannot qualify an anchored grid or recovered forecast");
        const auto owner=c1_virtual_time(row.diagnostics[24],qualified.clock_origin_ns);
        const auto callback=c1_virtual_time(row.callback_ns,qualified.clock_origin_ns);
        check(callback<9,"virtual receipt and visibility stay inside the declared lease design");
        summary.grids+=row.estimates[grid+1]==unsigned(projection::Status::Determined);
        c1_record_target(summary,row,owner,callback);
        c1_record_change(summary,row,owner);
    }
    return summary;
}
void c1_emit_qualification(const C1VirtualRun& qualified,const C1VirtualRun& defaults,const C1VirtualRun& no_ioi,
    const C1QualificationSummary& summary) {
    std::printf("C1_NATIVE_EVIDENCE virtual_clock_origin_ns=%llu first_target_truth_s=%.9f\n",
        static_cast<unsigned long long>(qualified.clock_origin_ns),summary.first_target_truth_s);
    for(const auto sequence:{summary.first_target_sequence,summary.first_late_sequence,summary.first_change_sequence}){
        if(!sequence)continue;
        c1_emit_decision(qualified.rows[sequence-1],"caller-policy",true);
        c1_emit_decision(defaults.rows[sequence-1],"default-policy",true);
    }
    if(summary.first_target_sequence)
        c1_emit_decision(no_ioi.rows[summary.first_target_sequence-1],"no-ioi-lease",true);
}
void controlled_c1_streaming_qualification() {
    std::vector<float> pcm(c1_samples);
    std::uint64_t input_hash=UINT64_C(1469598103934665603);
    for(std::size_t i=0;i<pcm.size();++i){
        pcm[i]=c1_change_pcm(i);
        input_hash=c1_hash(input_hash,std::bit_cast<std::uint32_t>(pcm[i]));
    }
    const auto qualified=c1_qualified_run(pcm,C1Authority::WithLeases);
    const auto defaults=c1_qualified_run(pcm,C1Authority::Default);
    const auto no_ioi=c1_qualified_run(pcm,C1Authority::NoIoiLease);
    const auto summary=c1_check_qualification(qualified,defaults,no_ioi);
    c1_emit_qualification(qualified,defaults,no_ioi,summary);
    std::printf("C1_NATIVE_QUALIFICATION input_hash=%llu frames=%zu grids=%zu timely=%zu late=%zu matched_after_change=%zu change_rows=%zu "
        "first_change_source_end=%llu first_change_owner_s=%.9f point_s=%.9f confirm_s=%.9f first_target_s=%.9f first_target_owner_s=%.9f\n",
        static_cast<unsigned long long>(input_hash),qualified.rows.size(),summary.grids,summary.timely,summary.late,
        summary.matched_after_change,summary.episode_rows,static_cast<unsigned long long>(summary.first_change_source_end),
        summary.first_change_owner_s,summary.episode[4],summary.episode[5],summary.first_target_s,summary.first_target_owner_s);
    check(summary.grids && summary.timely && summary.matched_after_change && summary.episode_rows,
        "controlled PCM actually reaches an authorized Streaming grid, a future beat and the confirmed change");
}
void c1_emit_octave_candidate(const C1OctaveCandidate& candidate) {
    const auto& accent=candidate.accent;
    std::printf("{\"alternative\":");c1_emit_array(candidate.published,true);
    const std::array values{double(accent.available),double(accent.score),double(accent.fit),double(accent.coverage),
        double(accent.weak_offbeat),double(accent.groups),double(accent.strong_count),double(accent.weak_count)};
    std::printf(",\"hierarchy\":");c1_emit_array(values,true);
    std::printf(",\"accent_phase\":");c1_emit_optional(accent.phase);
    std::printf(",\"tactus_phase\":");c1_emit_optional(candidate.tactus_phase);
    std::printf(",\"tactus_t_obs\":");c1_emit_optional(candidate.tactus_t_obs);std::putchar('}');
}
void c1_emit_octave(const C1OctaveRow& row) {
    const auto& key=row.key;
    const std::array identity{key.source_end,key.window_end,key.epoch,key.sequence,key.source_ticket,key.window_ticket};
    std::printf("C1_OCTAVE {\"identity\":");c1_emit_array(identity,true);
    std::printf(",\"octave\":");c1_emit_array(row.octave,true);
    std::printf(",\"tempo_status\":%u,\"tempo_reason\":%u,\"schedule\":%u,\"reset\":%u",
        row.tempo_status,row.tempo_reason,row.schedule,row.reset);
    std::printf(",\"clipped_frames\":%llu,\"clipped_values\":%llu,\"maximum_before_clamp\":%.9g",
        static_cast<unsigned long long>(row.clipping.clipped_frames),static_cast<unsigned long long>(row.clipping.clipped_values),
        double(row.clipping.maximum_before_clamp));
    std::printf(",\"last_acf_t_obs\":");c1_emit_optional(row.last_acf_t_obs);
    std::printf(",\"candidates\":[");
    for(std::size_t i=0;i<row.count;++i){
        if(i)std::putchar(',');
        c1_emit_octave_candidate(row.candidates[i]);
    }
    std::puts("]}");
}
void controlled_c1_octave(std::span<const float> pcm) {
    C1OctaveCapture capture;
    C1Fixture fixture(true,false,false);
    fixture.seen.octaves=&capture;
    c1_stream(fixture,true,c1_samples,pcm);
    check(capture.used>400,"complete constant-PCM octave trace");
    for(const auto& row:std::span(capture.rows).first(capture.used))c1_emit_octave(row);
}
void controlled_c1_pcm_both_frame_paths(std::span<const float> positive_pcm={},std::span<const float> negative_pcm={},bool trace=false) {
    for(const bool streaming:{false,true}){
        C1Fixture positive(true,false,streaming);c1_stream(positive,true,c1_samples,positive_pcm);c1_positive_contract(positive);
        C1Fixture single(false,false,streaming),duplicate(false,true,streaming);
        c1_stream(single,false,c1_samples,negative_pcm);c1_stream(duplicate,false,c1_samples,negative_pcm);c1_same_source_contract(single,duplicate);
        if(trace){c1_trace(positive,"two-components");c1_trace(single,"one-component-one-view");c1_trace(duplicate,"one-component-two-views");}
        for(const auto cut:{std::size_t{24000},std::size_t{192000}}){
            C1Fixture altered(true,false,streaming);c1_stream(altered,true,cut,positive_pcm);c1_prefix_contract(positive,altered,cut);
        }
    }
}

}
void* operator new(std::size_t size) {++allocations;if(auto* p=std::malloc(size?size:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete[](void* p) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(int argc,char** argv) {
    if(argc==2 && std::string_view(argv[1])=="--contextual-gap"){
        contextual_gap_from_pcm();return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="--a1-reacquisition"){
        late_provider(36000,4096);return 0;
    }
    if(argc==2 && std::string_view(argv[1])=="--c1-streaming-qualification"){
        controlled_c1_streaming_qualification();return 0;
    }
    if(argc==3 && std::string_view(argv[1])=="--c1-octave"){
        const auto pcm=c1_pcm_file(argv[2]);
        controlled_c1_octave(pcm);return 0;
    }
    if(argc==4 && std::string_view(argv[1])=="--c1-decisions"){
        const auto constant=c1_pcm_file(argv[2]),dynamic=c1_pcm_file(argv[3]);
        controlled_c1_decisions(constant,dynamic);return 0;
    }
    if(argc==4 && std::string_view(argv[1])=="--c1-pcm"){
        const auto positive=c1_pcm_file(argv[2]),negative=c1_pcm_file(argv[3]);
        controlled_c1_pcm_both_frame_paths(positive,negative,true);return 0;
    }
    if(argc>1 && std::string_view(argv[1])=="--profile"){profile_admission_cases();return 0;}
    if(argc>1){unavailable_source_cases();return 0;}
    controlled_c1_pcm_both_frame_paths();
    configuration();oracle();partition_invariance(36000);partition_invariance(48000);boundaries();empty_and_resources();unavailable_source_cases();profile_admission_cases();
    std::puts("PASS shared frontend: one RFFT, raw/calibrated endpoints, compact observer, Q15 timestamps, packet/prefix, gap/epoch, unavailable/recovery, no allocations");
}
