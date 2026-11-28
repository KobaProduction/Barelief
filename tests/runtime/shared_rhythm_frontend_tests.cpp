#include <core_app/numeric_shared_rhythm_frontend.h>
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
#include <source_location>
#include <vector>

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
struct Observed {
    // One inline ingress drains before the next starts. A 4096-sample packet
    // in the exercised rates emits fewer than sixteen 600-sample hops.
    std::vector<WindowEvidence> windows=std::vector<WindowEvidence>(16);
    std::array<std::uint64_t,128> signatures{};
    std::array<FrameStamp,128> stamps{};
    std::size_t frames=0,compact=0,pcm_samples=0;std::int64_t expected_origin=0;
    std::uint64_t last_ticket=0;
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
        if(event.identity.node==endpoints.pcm.node && event.identity.port==endpoints.pcm.port)self.pcm_samples+=v.actual[0];
        self.record_spectrum(event,v);
        if(event.identity.node==11006){check(v.actual[0]==96 && v.contract->dtype==DType::UInt8,"compact96 codes");++self.compact;}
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
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{}, {Observed::output,nullptr,nullptr,&seen});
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
    const auto before=allocations;const auto status=f.plan->advance_unavailable_source(1,stamp,*f.context,{}, {Observed::output,nullptr,nullptr,&f.seen});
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
    Fixture f(rate,true),reference(rate,true);feed_to_grid(f,n,packet);feed_to_grid(reference,n,packet);const auto provider_end=f.position;
    check(local_silence(f,4096)==Status::ok,"synthetic interval advances local processing");
    f.position=reference.position=provider_end;f.seen={};reference.seen={};
    feed_zero(f,1,packet);feed_zero(reference,1,packet,true);
    feed_to_grid(f,n-1,packet);feed_to_grid(reference,n-1,packet);check(!f.seen.frames,"late overlapping provider data resets rather than appending duplicate positions");
    available_history(f,0);feed_to_grid(f,n,packet);feed_to_grid(reference,n,packet);compare_local(f,reference);available_history(f,1);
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
}
void* operator new(std::size_t size) {++allocations;if(auto* p=std::malloc(size?size:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete[](void* p) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(int argc,char** argv) {
    if(argc>1 && std::string_view(argv[1])=="--profile"){profile_admission_cases();return 0;}
    if(argc>1){unavailable_source_cases();return 0;}
    configuration();oracle();partition_invariance(36000);partition_invariance(48000);boundaries();empty_and_resources();unavailable_source_cases();profile_admission_cases();
    std::puts("PASS shared frontend: one RFFT, raw/calibrated endpoints, compact observer, Q15 timestamps, packet/prefix, gap/epoch, unavailable/recovery, no allocations");
}
