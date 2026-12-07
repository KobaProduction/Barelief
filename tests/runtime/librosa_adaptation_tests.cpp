#include <graph_core/detail/frame_bridge.h>
#include <core_app/numeric_librosa_rhythm.h>
#include <dataflow_runtime/runtime.h>
#include <dataflow_runtime/numeric_operation_binding.h>
#include <dsp_graph_adapters/profile.h>
#include <domain/numeric/sequence_operations.h>
#include <dsp_kernels/onset_strength_sequence.h>
#include <dsp_kernels/tempogram_sequence.h>
#include <dsp_kernels/tempo_estimator.h>
#include <dsp_kernels/envelope_local_pulse.h>
#include <dsp_kernels/beat_tracker.h>
#include <speex_backend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <limits>
#include <source_location>
#include <stdexcept>

namespace {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;
constexpr double tau=6.2831853071795864769;
std::size_t allocations=0;
void check(bool value,const char* message,std::source_location at=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL Librosa line%u: %s\n",at.line(),message);std::exit(1);}
}
NumericRuntimeProfile profile(std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows={}) {
    constexpr FrameLimits frames{1,4194304,16777216,4194304,4096,16777216};
    NumericRuntimeProfile p{{256,1024,64,128,16777216,67108864,frames},
        {{134217728,268435456,134217728,1048576},0,536870912},
        {4194304,8,16777216,16777216,16777216},{true,true,true}};
    p.music_enabled=true;p.experimental_resampling_enabled=true;p.resampler_backend=&desktop_resampling::speex_backend_factory();
    return dsp_graph_adapters::with_dsp_operations(std::move(p),{},std::move(rows));
}
float read(const NumericView& v,std::size_t row,std::size_t column=0) {
    float result=0;check(load_element(v,{0,row,column},result)==Status::ok,"read Float32");return result;
}
double time_value(const NumericView& v,std::size_t index) {
    const auto bytes=v.coordinates.axes[0];if(index>=bytes.size()/8)return -999;
    std::uint64_t bits=0;for(std::size_t i=0;i<8;++i)bits|=std::uint64_t(std::to_integer<unsigned>(bytes[index*8+i]))<<(8*i);
    return std::bit_cast<double>(bits);
}
struct Seen {
    rhythm_frontend::Profile frontend;
    librosa_rhythm::SnapshotExtent extent;
    std::array<std::uint64_t,256> pulse_hash{},odf_hash{};
    std::array<std::size_t,256> pulse_lengths{};
    std::array<float,256> tempi{};
    std::array<std::uint64_t,256> onset_indices{};
    std::size_t pulses=0,odfs=0,spectra=0,onsets=0,beats=0,backtracks=0,score_rows=0;
    float last_tempo=0,maximum_pulse=0;std::uint64_t epoch=0;
    bool aggregated=true;std::size_t lags=120,diagnostics=0;
    bool observe_tempograms=false;
    std::array<std::size_t,16> tempogram_ports{};
    std::uint64_t tempogram_hash=1469598103934665603ull;
    void mix(std::uint64_t value) noexcept {tempogram_hash=(tempogram_hash^value)*1099511628211ull;}
    void tempogram(const NumericPortFrameView& event) {
        using signal_contracts::NumericView;
        const auto index=std::size_t(event.identity.node-12009)*8+event.identity.port;
        check(index<tempogram_ports.size(),"every Tempogram output has its declared port");
        mix(index);mix(unsigned(event.status));mix(event.frame.stamp.sequence);
        mix(event.frame.stamp.producer_epoch);mix(std::uint64_t(event.frame.stamp.timestamp_ticks));
        ++tempogram_ports[index];
        if(!event.frame.stamp.available)return;
        const auto& value=std::get<NumericView>(event.frame.payload);
        mix(value.actual[0]);mix(value.actual[1]);
        for(std::size_t row=0;row<value.actual[0];++row)
            for(std::size_t column=0;column<value.actual[1];++column)
                mix(std::bit_cast<std::uint32_t>(read(value,row,column)));
        for(const auto axis:value.coordinates.axes)for(const auto byte:axis)mix(std::to_integer<unsigned>(byte));
    }
    void diagnostic(const NumericPortFrameView& event) {
        const auto& v=std::get<NumericView>(event.frame.payload);
        if(event.identity.port==1)check(v.actual[0]==lags && std::isinf(read(v,0)),"candidate grid includes explicit lag0 infinity");
        else check(v.actual==std::array<std::size_t,2>{aggregated?1:extent.frames,lags},"diagnostic matrices have exact actual snapshot shape");
        ++diagnostics;
    }
    void odf(const NumericView& v) {
        check(odfs<odf_hash.size(),"bounded ODF observations");std::uint64_t hash=1469598103934665603ull;
        for(std::size_t i=0;i<v.actual[0];++i)hash=(hash^std::bit_cast<std::uint32_t>(read(v,i)))*1099511628211ull;
        odf_hash[odfs++]=hash;
    }
    void pulse(const NumericView& v) {
        check(pulses<pulse_hash.size(),"bounded pulse observations");std::uint64_t hash=1469598103934665603ull;maximum_pulse=0;
        for(std::size_t i=0;i<v.actual[0];++i){const auto x=read(v,i);check(std::isfinite(x) && x>=0 && x<=1.00001f,"normalized finite pulse");maximum_pulse=std::max(maximum_pulse,x);hash=(hash^std::bit_cast<std::uint32_t>(x))*1099511628211ull;}
        pulse_lengths[pulses]=v.actual[0];pulse_hash[pulses++]=hash;
    }
    void mask(const NumericView& v) {
        beats=0;for(std::size_t i=0;i<v.actual[0];++i){std::uint8_t value=0;check(load_element(v,{0,i,0},value)==Status::ok,"read beat mask");beats+=value;}
    }
    void events(const NumericView& v,bool backtrack) {
        check(v.actual[0]<=onset_indices.size(),"bounded observed onset events");
        if(backtrack)check(v.actual[0]==onsets,"backtracking preserves the sparse event count");
        for(std::size_t i=0;i<v.actual[0];++i){std::uint64_t index=0;check(load_element(v,{0,i,0},index)==Status::ok,"read sparse frame index");
            if(backtrack)check(index<=onset_indices[i],"backtracking never uses a future minimum");else onset_indices[i]=index;}
        if(backtrack)backtracks=v.actual[0];else onsets=v.actual[0];
    }
    void beat_diagnostic(const NumericPortFrameView& event) {
        const auto& v=std::get<NumericView>(event.frame.payload);
        for(std::size_t i=0;i<v.actual[0];++i){
            if(event.identity.port!=3)check(std::isfinite(read(v,i)),"DP score is finite");
            else {std::int32_t link=-1;check(load_element(v,{0,i,0},link)==Status::ok && link>=-1 && link<std::int64_t(i),"DP backlink points to an earlier frame");}
        }
        ++score_rows;
    }
    bool auxiliary(const NumericPortFrameView& event) {
        if(!event.identity.port)return false;
        if(!event.frame.stamp.available)return true;
        if(event.identity.node==12011 && event.identity.port<4)diagnostic(event);
        if(event.identity.node==12013 && event.identity.port<4)beat_diagnostic(event);
        return true;
    }
    static void output(void* context,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output)return;
        auto& s=*static_cast<Seen*>(context);const auto id=event.identity.node;
        if(s.observe_tempograms && (id==12009 || id==12010))s.tempogram(event);
        if(s.auxiliary(event))return;
        if(id<12000 || id>12014){if(id==10007 && event.frame.stamp.available)++s.spectra;return;}
        if(!event.frame.stamp.available)return;
        check(event.status==Status::ok,"available family output successful");const auto& v=std::get<NumericView>(event.frame.payload);
        if(id==12003){const auto valid=librosa_rhythm::snapshot_extent(std::get<graph_core::frames::NumericView>(graph_core::frames::detail::own_view({{},v}).payload),s.frontend,s.extent);
            if(!valid)std::fprintf(stderr,"extent rows%zu bytes%zu first%.9f last%.9f fs%u hop%u epoch%llu\n",v.actual[0],v.coordinates.axes[0].size(),time_value(v,0),time_value(v,v.actual[0]?v.actual[0]-1:0),s.frontend.sample_rate,s.frontend.hop_samples,static_cast<unsigned long long>(event.frame.stamp.producer_epoch));
            check(valid,"explicit snapshot extent from actual history times");}
        if(id==12006)s.odf(v);
        if(id==12007 || id==12008)s.events(v,id==12008);
        if(id==12011){s.last_tempo=read(v,0);s.tempi[s.pulses]=s.last_tempo;}
        if(id==12013)s.mask(v);
        if(id==12014){s.pulse(v);s.epoch=event.frame.stamp.producer_epoch;}
    }
};
librosa_rhythm::Config settings() {
    librosa_rhythm::Config c;c.history_seconds=4;c.tempogram_seconds=2;c.mel_bands=24;return c;
}
void diagnose(const NumericProcessingGraph& graph) {
    auto p=profile();NumericProcessingGraph evaluated,executable;
    const auto d=resolve_numeric_parameter_bindings(graph,p.admission,evaluated,executable);
    std::fprintf(stderr,"bindings error%u node%d port%u\n",unsigned(d.error),int(d.node),unsigned(d.port));
    for(const auto& n:executable.nodes){ResolvedProcessingNode r;const auto resolved=resolve_processing_node(n,p.admission,r);auto cap=PreparedGraph::numeric_capabilities(p);
        const auto support=resolved?cap.query(cap.context,r,p.resources):ProcessingSupport{};
        if(support.supported)continue;
        const bool kernel=resolved && p.operation_factory &&
            p.operation_factory->assess(numeric_operation_node_view(r),numeric_operation_profile(p)).supported;
        std::fprintf(stderr,"unsupported node%d %s resolve%u operation-assessment=%d\n",int(n.id),n.kind.c_str(),unsigned(resolved.error),int(kernel));
        for(const auto* ports:{&n.inputs,&n.outputs})for(const auto& port:*ports){
            const auto value=port.contract.view();const auto* c=std::get_if<NumericContract>(&value);if(!c)continue;
            std::fprintf(stderr,"port %u direction %u dtype %u rank %u extent %llu..%llu x %llu..%llu\n",unsigned(port.id),unsigned(port.direction),
                unsigned(c->dtype),unsigned(c->shape.rank),static_cast<unsigned long long>(c->shape.extents[0].minimum),
                static_cast<unsigned long long>(c->shape.extents[0].maximum),static_cast<unsigned long long>(c->shape.extents[1].minimum),
                static_cast<unsigned long long>(c->shape.extents[1].maximum));
        }
    }
}
struct Fixture {
    NumericProcessingGraph graph;NumericContract input;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    NumericRuntimeProfile runtime;
    Seen seen;std::uint64_t sequence=0,epoch=1,generation=0;std::int64_t position=0;
    std::array<float,4096> packet{};
    void errors(Status status) const {
        std::fprintf(stderr,"ingress position%lld status%u\n",static_cast<long long>(position),unsigned(status));
        for(const auto& node:graph.nodes)if(const auto s=plan->node_stats(node.id,*context);s && s->errors)
            std::fprintf(stderr,"error node%d %s count%llu\n",int(node.id),node.kind.c_str(),static_cast<unsigned long long>(s->errors));
    }
    explicit Fixture(rhythm_frontend::Profile p={},librosa_rhythm::Config c=settings(),std::uint32_t source_rate=36000,
                     std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows={}) {
        seen.frontend=p;seen.aggregated=c.tempo_aggregation!=0;seen.lags=rhythm_frontend::frames_for_seconds(c.tempogram_seconds,p);
        auto b=librosa_rhythm::make(p,c,source_rate);graph=b.finish();input=std::get<NumericContract>(graph.nodes.front().outputs.front().contract.view());
        runtime=profile(std::move(rows));
        const auto status=PreparedGraph::prepare_numeric(graph,runtime,plan,context);
        if(status!=Status::ok){std::fprintf(stderr,"prepare status%u\n",unsigned(status));diagnose(graph);}
        check(status==Status::ok,"prepare adapted composition");
    }
    void feed(std::span<const float> samples,bool gap=false,bool available=true) {
        check(samples.size()<=packet.size(),"packet bound");std::copy(samples.begin(),samples.end(),packet.begin());
        const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;stamp.sequence=++sequence;stamp.epoch=epoch;stamp.producer_epoch=epoch;stamp.generation=generation;
        stamp.timestamp_ticks=position;stamp.sample_begin=position;stamp.sample_count=samples.size();stamp.has_sample_interval=true;stamp.discontinuity=gap;stamp.available=available;
        const NumericView input_view{&input,std::as_bytes(std::span(packet)),{&plane,1},{samples.size(),1}};const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{stamp,input_view},*context,{}, {Seen::output,nullptr,nullptr,&seen});
        if(!samples.empty() && status!=Status::ok)errors(status);
        check(samples.empty()?status!=Status::ok:status==Status::ok,"empty ingress rejected; nonempty PCM processed");check(allocations==before,"no C++ allocations on hot path");position+=std::int64_t(samples.size());
    }
    void apply_same_graph() {
        std::shared_ptr<const PreparedGraph> next;
        std::unique_ptr<RuntimeContext> next_state;
        check(PreparedGraph::prepare_numeric(graph,runtime,next,next_state,plan.get(),context.get())==Status::ok,
            "prepare identical graph with retained factory and row executor");
        plan=std::move(next);context=std::move(next_state);
    }
    void healthy() const {
        for(const auto& n:graph.nodes)if(const auto s=plan->node_stats(n.id,*context);s && s->errors){std::fprintf(stderr,"node%d %s errors%llu\n",int(n.id),n.kind.c_str(),static_cast<unsigned long long>(s->errors));check(false,"no node errors");}
        const auto fft=plan->node_stats(10007,*context);check(fft && fft->calls==seen.spectra,"one PCM FFT per complete frame");
    }
    void empty_history(bool provenance=false) const {
        DataFrameView frame;std::uint64_t filled=99,ordinal=99;
        check(plan->history(12002,0,*context,frame,&filled,&ordinal)==Status::ok,"known-clock empty history is available");
        check(filled==0 && ordinal==0 && std::get<NumericView>(frame.payload).actual[0]==0,"empty history contains no old rows or padded observations");
        if(provenance)check(frame.stamp.producer_epoch==epoch && frame.stamp.generation==generation,"empty query already belongs to the current source session");
    }
    void advance_zeros(std::size_t count) {
        FrameStamp stamp;stamp.sequence=1;stamp.producer_epoch=epoch;stamp.epoch=epoch;stamp.generation=generation;
        stamp.timestamp_ticks=stamp.sample_begin=position;stamp.sample_count=count;stamp.has_sample_interval=true;
        const auto before=allocations;
        const auto status=plan->advance_unavailable_source(1,stamp,*context,{}, {Seen::output,nullptr,nullptr,&seen});
        if(status!=Status::ok){errors(status);std::fprintf(stderr,"unavailable count%zu sourcebounds%llu..%llu\n",count,static_cast<unsigned long long>(input.shape.extents[0].minimum),static_cast<unsigned long long>(input.shape.extents[0].maximum));}
        check(status==Status::ok,"known-clock unavailable source advances typed zero PCM");
        check(before==allocations,"unavailable advancement uses prepared storage");position+=std::int64_t(count);
    }
};
float sample(std::size_t i,std::uint32_t fs,float bpm) {
    const double beat=double(i)/fs*bpm/60,phase=beat-std::floor(beat),envelope=phase<.07?std::exp(-phase*45):0;
    double value=0;for(std::size_t tone=0;tone<6;++tone)value+=std::sin(tau*(180+tone*251)*double(i)/fs+.1*tone);
    return float(.09*envelope*value);
}
void stream(Fixture& f,std::size_t count,std::size_t packet,float bpm=120,bool silent=false) {
    std::array<float,4096> values{};
    while(count){const auto n=std::min(count,packet);for(std::size_t i=0;i<n;++i)values[i]=silent?0:sample(std::size_t(f.position)+i,f.input.clock.sample_rate,bpm);
        f.feed(std::span(values).first(n));count-=n;}
}
void partition_case(std::uint32_t rate) {
    auto cached=settings();cached.reuse_pulse_windows=true;
    Fixture a({},cached,rate),b({},settings(),rate);stream(a,rate*3,97);stream(b,rate*3,4096);
    if(a.seen.pulses<=3 || a.seen.pulses!=b.seen.pulses){std::fprintf(stderr,"snapshots a%zu b%zu ODFa%zu b%zu spectra%zu\n",a.seen.pulses,b.seen.pulses,a.seen.odfs,b.seen.odfs,a.seen.spectra);a.healthy();b.healthy();}
    check(a.seen.pulses>3 && a.seen.pulses==b.seen.pulses,"partition-invariant snapshot counts");
    for(std::size_t i=0;i<a.seen.pulses;++i){check(a.seen.pulse_hash[i]==b.seen.pulse_hash[i],"partition-invariant pulse");check(a.seen.odf_hash[i]==b.seen.odf_hash[i],"partition-invariant ODF");}
    const auto prefix=a.seen.pulses;stream(a,rate*2,307);stream(b,rate*2,4096);
    for(std::size_t i=0;i<prefix;++i)check(a.seen.pulse_hash[i]==b.seen.pulse_hash[i],"later suffix does not alter published prefix");
    check(a.seen.pulse_lengths[a.seen.pulses-1]==240,"history bound is derived from four seconds");
    check(a.seen.extent.origin_seconds>0 && a.seen.extent.processed_until_seconds>a.seen.extent.frame_grid_end_seconds,"sliding origin and processed PCM extent remain explicit");
    check(a.seen.last_tempo>90 && a.seen.last_tempo<150 && a.seen.beats>=4,"known120 rhythm reaches tempo and beat path");
    check(a.seen.maximum_pulse>.99f,"nonzero pulse normalized to one");a.healthy();b.healthy();
    check(a.seen.diagnostics==3*a.seen.pulses,"every tempo publishes complete diagnostics bundle");
    check(a.seen.onsets>0 && a.seen.onsets==a.seen.backtracks && a.seen.score_rows==3*a.seen.pulses,"onsets/backtracking and all DP diagnostics are published");
}
void partitions_and_prefixes(){for(const auto rate:{36000u,48000u})partition_case(rate);}
void silence_short_gap_epoch(std::uint32_t rate,std::size_t packet) {
    Fixture f({},settings(),rate);f.feed({});stream(f,1000,97);check(!f.seen.spectra,"short PCM has no fabricated analysis frame");
    f.position=rate;std::array<float,4096> silence{};f.feed(silence,true);stream(f,15000,packet,120,true);
    check(f.seen.pulses>0 && f.seen.last_tempo==0 && f.seen.onsets==0 && f.seen.beats==0 && f.seen.maximum_pulse==0,"silence has no detections or beat evidence");
    f.epoch=2;f.generation=1;f.position=0;const auto before=f.seen.pulses;stream(f,97,97,120,true);f.empty_history(true);stream(f,16000-97,packet,120,true);
    check(f.seen.pulses>before && f.seen.epoch==2,"new epoch publishes fresh snapshot");
    check(f.seen.pulse_lengths[f.seen.pulses-1]<30,"epoch resets bounded family history");f.healthy();
}
void reset_unavailable_eof() {
    Fixture f;stream(f,24000,4096);const auto pulses=f.seen.pulses;
    const auto cleared=f.plan->clear_ingress(1,*f.context);check(!cleared.empty(),"explicit ingress reset clears prepared descendants");f.empty_history();
    const auto spectra=f.seen.spectra;stream(f,4095,97,120,true);check(f.seen.spectra==spectra && f.seen.pulses==pulses,"reset and short EOF produce no fabricated complete frame");
    f.advance_zeros(1);check(f.seen.spectra==spectra+1,"known unavailable sample completes a typed-zero boundary frame");
    for(std::size_t i=0;i<10;++i)f.advance_zeros(4096);
    check(f.seen.pulses>pulses && f.seen.last_tempo==0 && f.seen.onsets==0 && f.seen.beats==0 && f.seen.maximum_pulse==0,"unavailable continuation carries no old rhythm result");
    const auto resumed=f.seen.spectra;stream(f,600,97);check(f.seen.spectra==resumed+1,"real provider recovery preserves the next hop after warm fallback");f.healthy();
}
void availability_recovery() {
    Fixture f;f.advance_zeros(4095);check(f.seen.spectra==0,"cold unavailable prefix does not fabricate a PCM window");f.empty_history();
    f.advance_zeros(1);check(f.seen.spectra==1,"cold unavailable last sample completes exactly one window");
    f.advance_zeros(1);check(f.seen.spectra==1,"consecutive missing sample retains the completed history");
    f.advance_zeros(599);check(f.seen.spectra==2,"consecutive local intervals complete the next exact hop");
    f.advance_zeros(4096);const auto spectra=f.seen.spectra;stream(f,600,97);
    check(f.sequence==7 && f.seen.spectra==spectra+1,"actual provider resumes its own sequence and continuous sample grid");
    f.epoch=2;f.generation=1;f.position=0;stream(f,97,97,120,true);f.empty_history(true);
    stream(f,16000-97,4096,120,true);check(f.seen.epoch==2 && f.seen.last_tempo==0 && f.seen.beats==0,"actual new session clears fallback rhythm history");f.healthy();
}
void rejects_frontend(examples::Builder& b,rhythm_frontend::Ports f,rhythm_frontend::Profile p) {
    const auto nodes=b.graph.nodes.data();const auto edges=b.graph.edges.data();const auto n=b.graph.nodes.size(),e=b.graph.edges.size();bool rejected=false;
    try{librosa_rhythm::append(b,f,p,settings());}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"public append rejects mismatched physical frontend");
    check(b.graph.nodes.data()==nodes && b.graph.edges.data()==edges && b.graph.nodes.size()==n && b.graph.edges.size()==e,"rejected append does not mutate graph storage or counts");
}
void profile_admission() {
    auto b=rhythm_frontend::make({},48000);const auto f=rhythm_frontend::endpoints();rhythm_frontend::Profile p;
    p.sample_rate=32000;rejects_frontend(b,f,p);p={};p.fft_size=2048;rejects_frontend(b,f,p);
    p={};p.hop_samples=601;rejects_frontend(b,f,p);p={};p.window_function="hamming";rejects_frontend(b,f,p);
    p={};p.periodic=false;rejects_frontend(b,f,p);p={};auto mixed=f;mixed.power=f.magnitude;rejects_frontend(b,mixed,p);
    p.grid_refresh_seconds=.3;auto c=settings();c.history_seconds=3;c.tempogram_seconds=1.5;
    librosa_rhythm::append(b,f,p,c);std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(b.finish(),profile(),plan,context)==Status::ok,"native48k and independent family history/cadence remain admissible");
}

void boundary_matrix(){for(const auto rate:{36000u,48000u})for(const auto packet:{97u,4096u})silence_short_gap_epoch(rate,packet);reset_unavailable_eof();availability_recovery();}
void default_and_fractional_profiles() {
    Fixture defaults({},librosa_rhythm::Config{});stream(defaults,12000,4096);
    check(defaults.seen.pulses>=2 && defaults.seen.lags==480,"full default128-Mel and eight-second tempogram run at actual60Hz");defaults.healthy();
    rhythm_frontend::Profile p;p.hop_samples=601;
    Fixture fractional(p);stream(fractional,18000,97);
    check(fractional.seen.pulses>1 && fractional.seen.odfs==fractional.seen.pulses,"noninteger feature clock processes multirow snapshots");fractional.healthy();
}
void configurable_variants() {
    auto c=settings();c.detrend=true;c.onset_aggregation=2;c.tempo_aggregation=0;
    check(librosa_rhythm::selected_acf_evidence(c)==librosa_rhythm::AcfEvidence::ComplexMagnitude,"Auto resolves the signed-ODF evidence representation explicitly");
    auto invalid=c;invalid.acf_evidence=librosa_rhythm::AcfEvidence::Real;
    check(!librosa_rhythm::valid_config(invalid,{}),"signed detrend plus explicit Real scoring is rejected before processing");
    c.peak_settings=examples::transform({{"delta",NumericLiteral{.05f}},{"wait",NumericLiteral{std::uint64_t{1}}}});
    Fixture f({},c);stream(f,36000,4096);
    check(f.seen.pulses>2 && f.seen.odfs==f.seen.pulses,"detrended sum onset and per-frame tempo recipe runs");f.healthy();
}

void runtime_tempo_transition() {
    Fixture f;stream(f,36000*3,4096,120);
    check(f.seen.last_tempo>110 && f.seen.last_tempo<130,"initial streaming tempo120");
    stream(f,36000*4,4096,180);
    check(f.seen.last_tempo>170 && f.seen.last_tempo<190,"sliding snapshot adapts to tempo180 after old context expires");
    check(f.seen.beats>=7 && f.seen.maximum_pulse>.99f,"DP and normalized PLP remain available across the transition");
    f.healthy();
}
NumericProcessingGraph beat_only_graph() {
    auto config=settings();config.tempo_aggregation=0;
    const auto complete=librosa_rhythm::make({},config,36000).finish();NumericProcessingGraph graph;graph.graph_id="librosa-beat-silence";
    const auto found=std::find_if(complete.nodes.begin(),complete.nodes.end(),[](const auto& n){return n.id==12013;});
    check(found!=complete.nodes.end(),"existing DP operation in adapted graph");auto beat=*found;
    std::erase_if(beat.inputs,[](const auto& p){return p.id>1;});
    for(NodeId id=1;id<=2;++id){ConfiguredProcessingNode source;check(bool(make_processing_node("NetworkInput",id,profile().admission,source)),"create isolated numeric source");source.inputs.clear();
        source.outputs={{0,PortDirection::Output,beat.inputs[std::size_t(id-1)].contract}};graph.nodes.push_back(std::move(source));graph.edges.push_back({id,12013,0,PortId(id-1)});}
    graph.nodes.push_back(std::move(beat));return graph;
}
Status feed_vector(const PreparedGraph& plan,RuntimeContext& context,NodeId id,const NumericContract& contract,std::span<const float> samples,Seen& seen) {
    std::array<float,240> backing{};check(samples.size()<=backing.size(),"bounded explicit DP source backing");
    std::copy(samples.begin(),samples.end(),backing.begin());
    const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;stamp.sequence=1;stamp.epoch=stamp.producer_epoch=1;
    stamp.has_sample_interval=contract.clock.sample_rate!=0;if(stamp.has_sample_interval)stamp.sample_count=samples.size();
    const NumericView value{&contract,std::as_bytes(std::span(backing)),{&plane,1},{samples.size(),1}};
    check(validate_view({stamp,value},profile().admission.frame)==Status::ok,"valid explicit numeric DP input view");
    const auto before=allocations;
    const auto status=plan.process_numeric_ports(id,{stamp,value},context,{}, {Seen::output,nullptr,nullptr,&seen});
    check(allocations==before,"explicit DP processing uses prepared storage");return status;
}
void per_frame_silence_case(std::size_t count,bool positive,bool mixed=false) {
    const auto graph=beat_only_graph();std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    const auto prepared=PreparedGraph::prepare_numeric(graph,profile(),plan,context);
    if(prepared!=Status::ok){std::fprintf(stderr,"isolated DP prepare status%u\n",unsigned(prepared));diagnose(graph);}
    check(prepared==Status::ok,"prepare existing isolated DP adapter");
    const auto envelope_port=plan->port_contract(1,PortDirection::Output,0),bpm_port=plan->port_contract(2,PortDirection::Output,0);
    check(envelope_port.has_value() && bpm_port.has_value(),"prepared explicit source contracts");
    const auto envelope_contract=std::get<NumericContract>(*envelope_port),bpm_contract=std::get<NumericContract>(*bpm_port);
    std::array<float,13> envelope{};std::array<float,14> bpm{};if(positive)bpm.fill(120);if(mixed)bpm[0]=120;Seen seen;
    const auto held=feed_vector(*plan,*context,2,bpm_contract,std::span(bpm).first(count),seen);
    if(held!=Status::ok && held!=Status::would_block && held!=Status::unavailable)std::fprintf(stderr,"BPM retention status%u\n",unsigned(held));
    check(held==Status::ok || held==Status::would_block || held==Status::unavailable,"explicit BPM vector waits for the envelope trigger without an arithmetic failure");
    const auto status=feed_vector(*plan,*context,1,envelope_contract,envelope,seen);
    const bool valid=!mixed && (count==1 || count==envelope.size());
    check(status==(valid?Status::ok:Status::invalid_argument),"actual scalar/per-frame BPM geometry is checked before silence or positive processing");
    check(valid?seen.beats==0 && seen.score_rows==3:seen.score_rows==0,"valid silence publishes diagnostics; malformed geometry publishes none");
}
void per_frame_silence(){
    for(const auto count:{1u,2u,12u,13u,14u})for(const bool positive:{false,true})per_frame_silence_case(count,positive);
    per_frame_silence_case(13,false,true);
}
librosa_rhythm::Config grid_settings(const rhythm_frontend::Profile& p,std::size_t length,float maximum=320) {
    auto c=settings();c.history_seconds=1;c.maximum_bpm=maximum;
    c.tempogram_seconds=(double(length)-.25)*p.hop_samples/p.sample_rate;
    check(rhythm_frontend::frames_for_seconds(c.tempogram_seconds,p)==length,"test requests exact cold lag geometry");return c;
}
void reject_grid(const rhythm_frontend::Profile& p,const librosa_rhythm::Config& c) {
    check(!librosa_rhythm::valid_config(c,p),"unsupported tempo grid rejected by public admission");
    auto b=rhythm_frontend::make(p,p.sample_rate);const auto nodes=b.graph.nodes.size(),edges=b.graph.edges.size();bool rejected=false;
    try{librosa_rhythm::append(b,rhythm_frontend::endpoints(),p,c);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected && nodes==b.graph.nodes.size() && edges==b.graph.edges.size(),"cold tempo rejection precedes any family graph mutation");
}
void grid_boundary(const rhythm_frontend::Profile& p) {
    const float scale=60.f*(float(p.sample_rate)/float(p.hop_samples));std::size_t first=1;
    while(scale/float(first)>=320)++first;
    reject_grid(p,grid_settings(p,first));
    const auto c=grid_settings(p,first+1);check(librosa_rhythm::valid_config(c,p),"first supported grid accepted at actual feature rate");
    for(const auto packet:{97u,4096u}){
        Fixture f(p,c,p.sample_rate);stream(f,p.sample_rate,packet);
        check(f.seen.pulses>0 && f.seen.last_tempo>0 && f.seen.last_tempo<c.maximum_bpm,"first admissible tempo grid runs without above-maximum BPM");f.healthy();
    }
    const float boundary=scale/float(first);
    reject_grid(p,grid_settings(p,first+1,boundary));
    check(librosa_rhythm::valid_config(grid_settings(p,first+1,std::nextafter(boundary,std::numeric_limits<float>::infinity())),p),"strict source cutoff admits next Float32 maximum above candidate");
    reject_grid(p,grid_settings(p,first+1,std::nextafter(boundary,0.f)));
    reject_grid(p,grid_settings(p,2,scale));
    check(librosa_rhythm::valid_config(grid_settings(p,3,scale),p),"lag2 boundary is supported by DP");
    reject_grid(p,grid_settings(p,3,std::nextafter(scale,std::numeric_limits<float>::infinity())));
}
void tempo_grid_geometry() {
    for(const auto seconds:{.05,.1,.2}){auto c=settings();c.history_seconds=1;c.tempogram_seconds=seconds;reject_grid({},c);}
    grid_boundary({});rhythm_frontend::Profile alternate;alternate.sample_rate=32000;alternate.fft_size=2048;alternate.hop_samples=400;grid_boundary(alternate);
    rhythm_frontend::Profile fractional;fractional.hop_samples=601;grid_boundary(fractional);
}
NumericProcessingGraph prior_graph(const rhythm_frontend::Profile& p,std::size_t length,std::uint32_t aggregation) {
    auto c=grid_settings(p,length);c.history_seconds=2;c.log_prior={2,0};c.tempo_aggregation=aggregation;
    auto b=rhythm_frontend::make(p,p.sample_rate);auto contract=std::get<NumericContract>(b.output(1).view());
    contract.clock={};contract.semantic=Semantic::Numeric;contract.quantity=Quantity::Unspecified;contract.unit=NumericUnit::Values;
    contract.shape={Rank::Vector,{Axis::Declared,Axis::None},{ExtentBounds{length,length},ExtentBounds{1,1}}};contract.coordinates={};contract.representation.normalization=Normalization::None;
    ConfiguredProcessingNode source;check(bool(make_processing_node("NetworkInput",2,profile().admission,source)),"explicit prior source");source.inputs.clear();OwnedProcessingContract owned;
    check(own_processing_contract(contract,profile().admission.frame,65536,owned)==Status::ok,"own explicit lag prior contract");
    source.outputs={{0,PortDirection::Output,std::move(owned)}};b.graph.nodes.push_back(std::move(source));
    librosa_rhythm::append(b,rhythm_frontend::endpoints(),p,c);return b.finish();
}
NumericRuntimeProfile prior_profile() {
    auto result=profile();
    // Full-width tempogram payload and task leases use 297,624,335 bytes at
    // the widest measured lag grid. Keep the combined 512 MiB peak unchanged.
    result.resources.maximum.payload_bytes=320*1024*1024;
    return result;
}
struct PriorFixture {
    NumericProcessingGraph graph;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    NumericContract pcm_contract,prior_contract;Seen seen;std::vector<float> prior;std::uint64_t sequence=0;
    explicit PriorFixture(const rhythm_frontend::Profile& p,std::size_t length,std::size_t lag,std::uint32_t aggregation):graph(prior_graph(p,length,aggregation)),prior(length,-1000.f) {
        check(PreparedGraph::prepare_numeric(graph,prior_profile(),plan,context)==Status::ok,"prepare entire selectable tempo lag range");
        pcm_contract=std::get<NumericContract>(*plan->port_contract(1,PortDirection::Output,0));prior_contract=std::get<NumericContract>(*plan->port_contract(2,PortDirection::Output,0));
        prior.at(lag)=0;seen.frontend=p;seen.lags=length;seen.aggregated=aggregation!=0;
    }
    void feed(std::span<const float> samples,std::size_t position) {
        std::array<float,4096> backing{};std::copy(samples.begin(),samples.end(),backing.begin());
        const PlaneLayout plane{0,{4,0}};FrameStamp stamp;stamp.sequence=++sequence;stamp.epoch=stamp.producer_epoch=1;
        const NumericView prior_view{&prior_contract,std::as_bytes(std::span(prior)),{&plane,1},{prior.size(),1}};const auto before=allocations;
        check(plan->process_numeric_ports(2,{stamp,prior_view},*context,{}, {Seen::output,nullptr,nullptr,&seen})==Status::ok,"refresh finite explicit prior for each packet");
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(position);stamp.sample_count=samples.size();stamp.has_sample_interval=true;
        const NumericView pcm{&pcm_contract,std::as_bytes(std::span(backing)),{&plane,1},{samples.size(),1}};
        const auto status=plan->process_numeric_ports(1,{stamp,pcm},*context,{}, {Seen::output,nullptr,nullptr,&seen});
        if(status!=Status::ok){
            std::fprintf(stderr,"prior runtime length%zu position%zu status%u BPM%.9g\n",prior.size(),position,unsigned(status),double(seen.last_tempo));
            for(const auto& n:graph.nodes){const auto stats=plan->node_stats(n.id,*context);if(stats && stats->errors)std::fprintf(stderr,"prior error node%d %s\n",int(n.id),n.kind.c_str());}
        }
        check(status==Status::ok,"selected long period reaches prepared DP without runtime invalid_argument");
        check(allocations==before,"prior, long-period DP and publication do not allocate on hot path");
    }
    void reapply() {
        context=std::make_unique<RuntimeContext>(*context);std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> state;
        check(PreparedGraph::prepare_numeric(graph,prior_profile(),next,state,plan.get(),context.get())==Status::ok,"clone and compatible Apply preserve long-period storage");
        plan=std::move(next);context=std::move(state);
    }
    void healthy() const {
        for(const auto& n:graph.nodes){const auto stats=plan->node_stats(n.id,*context);check(!stats || !stats->errors,"no hidden explicit-prior runtime errors");}
        const auto fft=plan->node_stats(10007,*context);check(fft && fft->calls==seen.spectra,"prior graph retains one PCM FFT per full window");
    }
};
void prior_period_case(const rhythm_frontend::Profile& p,std::size_t length,std::size_t lag,std::size_t packet,std::uint32_t aggregation=1) {
    PriorFixture f(p,length,lag,aggregation);std::array<float,4096> samples{};std::size_t position=0;bool reapplied=false;
    while(position<p.sample_rate){
        if(position>=16384 && !reapplied){f.reapply();reapplied=true;}
        const auto count=std::min(packet,std::size_t(p.sample_rate)-position);
        for(std::size_t i=0;i<count;++i)samples[i]=sample(position+i,p.sample_rate,120);
        f.feed(std::span(samples).first(count),position);position+=count;
    }
    const float expected=60.f*(float(p.sample_rate)/float(p.hop_samples))/float(lag);
    check(f.seen.pulses>0 && std::abs(f.seen.last_tempo-expected)<expected*1e-6f,"finite prior selects exact candidate without clamp or dropped outputs");
    check(f.seen.score_rows==3*f.seen.pulses && f.seen.diagnostics==3*f.seen.pulses,"selected long period publishes full DP and tempo diagnostics");f.healthy();
}
void tempo_period_geometry() {
    prior_period_case({},120,30,4096);
    for(const auto lag:{2047u,2048u,2049u})prior_period_case({},lag+1,lag,4096);
    for(const auto packet:{97u,4096u})prior_period_case({},3000,2999,packet);
    prior_period_case({},3000,2999,4096,0);
    rhythm_frontend::Profile fractional;fractional.hop_samples=601;prior_period_case(fractional,3000,2999,4096);
    PriorFixture maximum({},16384,16383,1);maximum.healthy();
}
void configurable_profiles() {
    auto c=settings();c.groups={{0,1,2,3,4,5,6,7},{8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23}};c.selected_group=1;
    c.lag=2;c.frequency_maximum=3;c.onset_center=true;c.onset_aggregation=1;c.tempo_aggregation=2;
    rhythm_frontend::Profile p;p.sample_rate=32000;p.fft_size=2048;p.hop_samples=400;p.grid_refresh_seconds=.25;
    Fixture f(p,c,32000);stream(f,32000,1021);check(f.seen.odfs>0 && f.seen.pulses>0,"alternate Fs N hop and grouped centered recipe run");f.healthy();
    check(rhythm_frontend::frames_for_seconds(12,{})==720,"default history exceeds compact512");c.selected_group=9;check(!librosa_rhythm::valid_config(c,p),"invalid selected group rejected");
}
struct Matrix {
    std::span<const float> data;std::size_t width;
    static bool read(const void* context,std::size_t row,std::span<float> out) noexcept {
        const auto& m=*static_cast<const Matrix*>(context);if(out.size()!=m.width || row>=m.data.size()/m.width)return false;
        std::copy_n(m.data.begin()+row*m.width,m.width,out.begin());return true;
    }
};
struct MatrixOutput {
    std::span<float> data;std::size_t width;
    static bool write(void* context,std::size_t row,std::span<const float> input) noexcept {
        auto& m=*static_cast<MatrixOutput*>(context);if(input.size()!=m.width || row>=m.data.size()/m.width)return false;
        std::copy(input.begin(),input.end(),m.data.begin()+row*m.width);return true;
    }
};
void grouped_lag_detrend() {
    using namespace dsp_kernels;std::array<float,32> input{};for(std::size_t t=0;t<8;++t)for(std::size_t k=0;k<4;++k)input[4*t+k]=float(t*(k+1));
    const std::array<std::size_t,2> lo{0,1},hi{2,3};const std::array<OnsetFeatureGroup,2> groups{{{lo},{hi}}};
    OnsetStrengthSequenceConfig c;c.strength.center=false;c.strength.lag=2;c.strength.detrend=true;
    PreparedOnsetStrengthSequence strength;check(strength.prepare(4,8,c,groups),"prepare grouped onset lag/detrend");
    std::array<float,16> output{};Matrix source{input,4};MatrixOutput target{output,2};const auto before=allocations;
    check(strength.process({&source,Matrix::read},8,{&target,MatrixOutput::write}),"grouped onset kernel");check(before==allocations,"grouped onset uses prepared buffers");
    check(output[0]==0 && output[2]==0 && output[4]==3 && output[5]==7,"lag padding and independent group mean");
    check(std::abs(output[6]-2.97f)<1e-5 && std::abs(output[7]-6.93f)<1e-5,"independent per-group detrend");
    const auto first=output;check(strength.process({&source,Matrix::read},8,{&target,MatrixOutput::write}) && output==first,"snapshot detrend resets per supplied window");
}
void tempo_octaves_and_transition() {
    using namespace dsp_kernels;std::array<float,240> envelope{};for(std::size_t i=0;i<envelope.size();i+=30)envelope[i]=1;
    TempogramSequenceConfig c;c.frame_rate=60;c.autocorrelation.window.length=120;PreparedTempogramSequence tg;check(tg.prepare(c),"prepare ACF kernel");
    std::array<float,120> row{};check(tg.process_frame(envelope,120,row),"periodic ACF");
    check(tg.process_frame(envelope,120) && std::ranges::equal(row,tg.view().values),"borrowed ACF row retains the authored numerical profile");
    check(!tg.process_frame(envelope,envelope.size()) && tg.view().values.empty(),"invalid borrowed row clears prior publication");
    Matrix matrix{row,120};
    TempoEstimatorConfig config;config.frame_rate=60;PreparedTempoEstimator estimator;check(estimator.prepare(1,120,config,true),"prepare tempo estimator diagnostics");
    std::array<float,1> bpm{};check(estimator.process({&matrix,Matrix::read},1,bpm),"tempo from ACF");check(std::abs(bpm[0]-120)<1,"known120 tempo");
    check(estimator.candidate_values()[30]==row[30] && estimator.candidate_bpm()[30]==120 && std::isinf(estimator.candidate_bpm()[0]),"exact raw evidence and candidate grid");
    check(std::abs(estimator.candidate_scores()[30]-std::log1p(1e6f*row[30]))<1e-5,"published score is exact log-evidence plus default prior");
    std::array<float,120> prior{};prior.fill(-INFINITY);prior[60]=0;
    check(estimator.process({&matrix,Matrix::read},1,bpm,prior) && bpm[0]==60,"explicit half-tempo prior");prior[60]=-INFINITY;prior[15]=0;
    check(estimator.process({&matrix,Matrix::read},1,bpm,prior) && bpm[0]==240,"explicit double-tempo prior");
    envelope.fill(0);for(std::size_t i=0;i<240;i+=20)envelope[i]=1;check(tg.process_frame(envelope,120,row),"post-transition ACF");
    check(estimator.process({&matrix,Matrix::read},1,bpm) && std::abs(bpm[0]-180)<1,"changed180 rhythm updates tempo");
    check(!estimator.process({},0,bpm) && estimator.candidate_scores().empty() && estimator.candidate_bpm().empty(),"failure clears borrowed diagnostics");
}
void diagnostic_contracts_and_resources() {
    using namespace dsp_kernels;auto graph=librosa_rhythm::make({},settings(),36000).finish();
    auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==12011;});
    check(node!=graph.nodes.end() && node->outputs.size()==4,"real complete diagnostic bundle");
    std::shared_ptr<const PreparedGraph> prepared;std::unique_ptr<RuntimeContext> context;
    const auto bundle=node->outputs;node->outputs.resize(1);check(PreparedGraph::prepare_numeric(graph,profile(),prepared,context)==Status::ok,"legacy one-output tempo still prepares");
    check(sequence_operation_output_count("TempoEstimate")==1,"default factory count remains one");
    for(auto count:{0u,2u,3u,5u})check(!sequence_operation_output_count_valid("TempoEstimate",count),"partial diagnostic bundle rejected");
    for(auto count:{2u,3u}){node->outputs=bundle;node->outputs.resize(count);check(PreparedGraph::prepare_numeric(graph,profile(),prepared,context)!=Status::ok,"actual partial diagnostic graph rejected before processing");}
    TempoEstimatorConfig c;c.frame_rate=60;c.aggregate=TempoAggregation::None;PreparedTempoEstimator kernel;std::size_t bound=0;
    check(PreparedTempoEstimator::storage_bytes(3,120,c,bound,true) && kernel.prepare(3,120,c,true) && kernel.workspace_bytes()<=bound,"per-frame diagnostics resource bound includes complete matrices");
    std::array<float,360> evidence{};for(std::size_t i=0;i<3;++i)evidence[120*i+30]=1;Matrix rows{evidence,120};std::array<float,3> bpm{};
    check(kernel.process({&rows,Matrix::read},3,bpm) && kernel.diagnostic_frames()==3 && kernel.candidate_scores().size()==360,"per-frame diagnostics actual extent");
    check(std::all_of(bpm.begin(),bpm.end(),[](float value){return value==120;}),"per-frame tempo rows remain independent");
}
class ReversedTempogramRows final:public dsp_graph_adapters::TempogramRowExecutor {
public:
    std::size_t participants() const noexcept override {return 4;}
    bool execute(void* state,Task task) const noexcept override {
        ++batches;
        bool success=true;
        for(std::size_t i=participants();i;--i)success=task(state,i-1) && success;
        return success;
    }
    mutable std::size_t batches=0;
};
void partitioned_tempogram_rows() {
    auto workers=std::make_shared<ReversedTempogramRows>();
    Fixture serial,partitioned({},settings(),36000,workers);
    serial.seen.observe_tempograms=partitioned.seen.observe_tempograms=true;
    stream(serial,20000,4096);stream(partitioned,20000,4096);
    const auto before=workers->batches;
    check(before>0,"row executor ran before clone");
    serial.context=std::make_unique<RuntimeContext>(*serial.context);
    partitioned.context=std::make_unique<RuntimeContext>(*partitioned.context);
    stream(serial,36000,4096);stream(partitioned,36000,4096);
    const auto after_clone=workers->batches;
    check(after_clone>before,"cloned operation retains the selected row executor");
    serial.apply_same_graph();partitioned.apply_same_graph();
    stream(serial,36000,4096);stream(partitioned,36000,4096);
    check(workers->batches>after_clone,"identical graph replacement retains the selected row executor");
    check(serial.seen.tempogram_ports==partitioned.seen.tempogram_ports &&
          std::all_of(partitioned.seen.tempogram_ports.begin(),partitioned.seen.tempogram_ports.end(),
              [](auto count){return count>0;}),"same ordered publications on all eight ports of each Tempogram");
    check(serial.seen.tempogram_hash==partitioned.seen.tempogram_hash,"exact values, coordinates, status and lineage despite reversed row scheduling");
    serial.healthy();partitioned.healthy();
}
void equivalent_acf_padding() {
    using namespace dsp_kernels;
    TempogramSequenceConfig config;
    config.frame_rate=60;
    config.autocorrelation.window.length=480;
    config.autocorrelation.correlation=real_linear_autocorrelation_config();
    PreparedTempogramSequence smooth,power;
    check(smooth.prepare(config),"prepare source-size ACF");
    config.autocorrelation.correlation.length=AutocorrelationFftLength::PowerOfTwo;
    check(power.prepare(config),"prepare power-of-two ACF with the same window");
    std::array<float,720> envelope{};
    for(std::size_t i=0;i<envelope.size();++i)envelope[i]=float(std::cos(tau*double(i)/30))*float((i%17)+1)/17.f;
    for(const auto row:{std::size_t{0},envelope.size()/2,envelope.size()-1}){
        check(smooth.process_frame(envelope,row) && power.process_frame(envelope,row),"evaluate head, interior and tail");
        const auto a=smooth.view(),b=power.view();
        check(std::equal(a.autocorrelation.windowed_input.begin(),a.autocorrelation.windowed_input.end(),
                         b.autocorrelation.windowed_input.begin(),b.autocorrelation.windowed_input.end()),"same windowed input after padding selection");
        check(std::equal(a.coordinates_bpm.begin(),a.coordinates_bpm.end(),b.coordinates_bpm.begin(),b.coordinates_bpm.end()),"same lag coordinates");
        check(std::equal(a.values.begin(),a.values.end(),b.values.begin(),b.values.end(),
                         [](float x,float y){return std::abs(x-y)<2e-6f;}),"same normalized linear ACF within Float32 error");
    }
}
void interpolation_and_ratios() {
    using namespace dsp_kernels;const std::array grid{240.f,120.f,60.f},values{.4f,1.f,.3f},factors{.5f,1.f,2.f};float sample=0;
    check(interpolate_tempo_curve(grid,values,180,sample) && std::abs(sample-.7f)<1e-6,"descending tempo-grid interpolation");
    check(interpolate_tempo_curve(grid,values,400,sample,-1) && sample==-1,"explicit out-of-range fill");
    std::array<float,3> ratios{};check(tempogram_ratios(grid,values,120,factors,ratios) && ratios==std::array{.3f,1.f,.4f},"half main double ratio coordinates");
    PreparedCurveInterpolation curve;check(curve.prepare(grid) && curve.set_values(values),"prepare existing interpolation kernel");
    std::array<float,9> a{},b{};check(metrical_tempogram(curve,factors,a) && metrical_tempogram(curve,curve.coordinates(),curve.values(),factors,b) && a==b,"metrical convenience reuses explicit curve path");
    check(metrical_tempogram(grid,values,factors,b),"allocation-free descending raw-grid metrical path");
    for(std::size_t f=0;f<3;++f)for(std::size_t i=0;i<3;++i)check(a[3*f+i]==b[3*f+2-i],"metrical outputs retain their explicit coordinate order");
}

void compare_pulse_cache(dsp_kernels::PreparedEnvelopeLocalPulse& cached,dsp_kernels::PreparedEnvelopeLocalPulse& direct,
                         std::span<const float> envelope,std::span<const float> prior={}) {
    std::array<float,128> warm{},reference{};
    auto actual=std::span(warm).first(envelope.size());
    auto expected=std::span(reference).first(envelope.size());
    const auto before=allocations;
    check(cached.process(envelope,actual,prior) && direct.process(envelope,expected,prior),"evaluate both local pulse plans");
    check(std::memcmp(actual.data(),expected.data(),actual.size_bytes())==0,"reused local pulse frames preserve output bits");
    check(allocations==before,"local pulse reuse cannot allocate while processing");
}

void pulse_window_reuse(std::size_t length,std::size_t hop) {
    using namespace dsp_kernels;
    EnvelopeLocalPulseConfig config;
    config.sample_rate=48000;config.hop_samples=800;
    config.pulse.window.length=length;config.pulse.window.hop=hop;config.pulse.window.odd_center_ceil=length%2!=0;
    PreparedEnvelopeLocalPulse cached,direct;
    check(direct.prepare(128,config),"prepare uncached local pulse");
    config.reuse_complete_windows=true;
    std::size_t bound=0;
    check(PreparedEnvelopeLocalPulse::storage_bytes(128,config,{},bound) && cached.prepare(128,config) &&
        cached.workspace_bytes()>direct.workspace_bytes() && cached.workspace_bytes()<=bound,"cache has prepared, accounted storage");
    std::array<float,384> envelope{};
    for(std::size_t i=0;i<envelope.size();++i)envelope[i]=i%13?float(std::abs(std::sin(.37*i)*std::cos(.013*i))):-0.f;
    const auto input=std::span(envelope);
    for(auto size:{72u,95u,128u})compare_pulse_cache(cached,direct,input.first(size));
    compare_pulse_cache(cached,direct,input.subspan(2*hop,128));
    compare_pulse_cache(cached,direct,input.subspan(4*hop,109));
    compare_pulse_cache(cached,direct,input.subspan(151,128));
    auto replaced=std::array<float,128>{};
    std::copy_n(input.begin()+151+hop,replaced.size(),replaced.begin());
    replaced[50]=4.25f;
    compare_pulse_cache(cached,direct,replaced);
    replaced[50]=std::numeric_limits<float>::quiet_NaN();
    std::array<float,128> output{};
    check(!cached.process(replaced,output),"changed non-finite data cannot reuse a successful window");
    std::array<float,17> prior{};
    prior[3]=6.f;
    compare_pulse_cache(cached,direct,input.subspan(151,128));
    check(cached.last_reused_frames()==0,"a failed snapshot invalidates earlier cached windows");
    compare_pulse_cache(cached,direct,input.subspan(151,128),std::span(prior).first(length/2+1));
    compare_pulse_cache(cached,direct,input.subspan(151+hop,128));
    check(cached.last_reused_frames()==0,"a snapshot with an explicit prior invalidates earlier cached windows");
    std::copy_n(input.begin()+151+2*hop,replaced.size(),replaced.begin());
    check(direct.process(replaced,output) && cached.process(replaced,replaced),"local pulse supports an aliased publication buffer");
    check(std::memcmp(replaced.data(),output.data(),sizeof(output))==0,"aliased output is bit-exact");
    compare_pulse_cache(cached,direct,input.subspan(151+3*hop,128));
}

void pulse_reuses_stable_windows() {
    using namespace dsp_kernels;
    EnvelopeLocalPulseConfig config;
    config.pulse.window.length=32;
    config.pulse.window.hop=1;
    config.pulse.window.center=true;
    PreparedEnvelopeLocalPulse cached,direct;
    check(direct.prepare(128,config),"prepare uncached local pulse");
    config.reuse_complete_windows=true;
    check(cached.prepare(128,config),"prepare cached local pulse");
    std::array<float,128> envelope{};
    for(std::size_t i=0;i<envelope.size();++i)envelope[i]=float(i+1)/128.f;
    const auto input=std::span(envelope);
    compare_pulse_cache(cached,direct,input.first(24));
    check(cached.last_reused_frames()==0,"the first snapshot has no cached windows");
    compare_pulse_cache(cached,direct,input.first(28));
    check(cached.last_reused_frames()==9,"unchanged left-padded windows are reused while right-padded windows are rebuilt");

    cached.reset_reuse();
    compare_pulse_cache(cached,direct,input.first(96));
    auto changed=envelope;
    changed.front()=11.f;
    changed[95]=-13.f;
    compare_pulse_cache(cached,direct,std::span(changed).first(96));
    check(cached.last_reused_frames()==63,"an unchanged interior is reusable through edits on both sides");

    cached.reset_reuse();
    compare_pulse_cache(cached,direct,input.first(96));
    check(cached.last_reused_frames()==0,"the first snapshot after a reset cannot reuse windows");
    compare_pulse_cache(cached,direct,input.subspan(4,96));
    check(cached.last_reused_frames()==61,"a shifted origin reuses only complete matching windows");
}

void compare_ordered_overlap(dsp_kernels::PreparedOverlapAdd& ordered,
                             dsp_kernels::PreparedOverlapAdd& generic,unsigned frames) {
    std::array<float,13> actual{},expected{};
    generic.reset();
    check(ordered.reset_ordered(frames),"select complete ordered pulse geometry");
    if(!frames)check(!ordered.add(0,std::array{1.f,2.f,3.f,4.f,5.f}),"empty ordered overlap rejects a row");
    for(unsigned frame=0;frame<frames;++frame){
        const auto v=float(frame+1)*.177f;
        const std::array values{v,-v,-0.f,-v/3.f,v/7.f};
        check(generic.add(frame,values) && ordered.add(frame,values),"add the same finite pulse row");
    }
    check(generic.finish(expected) && ordered.finish(actual),"finish both pulse overlap paths");
    check(std::memcmp(actual.data(),expected.data(),sizeof(actual))==0,"reused squared weights preserve raw float bits");
}
void pulse_overlap_weight_reuse() {
    using namespace dsp_kernels;
    std::fenv_t saved{};const auto original_rounding=std::fegetround();
    check(std::fegetenv(&saved)==0,"save caller floating environment");
    const std::array window{-.17f,0.f,.37f,.82f,-.61f};
    PreparedOverlapAdd ordered,generic;
    check(ordered.prepare(6,window,2,true) && generic.prepare(6,window,2,true),"prepare both pulse overlap paths");
    const auto before=allocations;
    for(const auto mode:{FE_TONEAREST,FE_DOWNWARD,FE_UPWARD,FE_TOWARDZERO}){
        check(std::fesetround(FE_TONEAREST)==0,"prime weights under nearest rounding");
        compare_ordered_overlap(ordered,generic,6);
        check(std::fesetround(mode)==0,"select overlap rounding mode");
        for(const auto frames:{6u,6u,3u,3u,6u,0u})compare_ordered_overlap(ordered,generic,frames);
        compare_ordered_overlap(ordered,generic,6);
        check(std::fesetround(FE_TONEAREST)==0,"check cache admission before a nearest reuse");
        compare_ordered_overlap(ordered,generic,6);
    }
    std::array<float,13> actual{};actual.fill(91.f);const auto preserved=actual;
    check(ordered.reset_ordered(6) && !ordered.finish(actual) && actual==preserved,"incomplete ordered overlap may not publish");
    check(allocations==before,"ordered overlap never allocates while processing");
    check(std::feclearexcept(FE_ALL_EXCEPT)==0 && std::fesetenv(&saved)==0 &&
          std::fesetround(original_rounding)==0 &&
          std::fegetround()==original_rounding,"restore caller floating environment");
}

using PulseBandRow=std::array<float,18>;
using PulseBandRows=std::array<PulseBandRow,2>;
bool read_pulse_band_row(const void* context,std::size_t frame,std::span<float> output) noexcept {
    const auto& rows=*static_cast<const PulseBandRows*>(context);
    if(frame>=rows.size() || output.size()!=PulseBandRow{}.size())return false;
    const auto& row=rows[frame];
    std::copy(row.begin(),row.end(),output.begin());
    return true;
}

dsp_kernels::PreparedLocalPulse prepared_pulse_band(float lower,float upper) {
    dsp_kernels::LocalPulseConfig config;
    config.window.length=16;config.window.center=false;
    config.frame_rate=16.f;config.min_bpm=lower;config.max_bpm=upper;
    dsp_kernels::PreparedLocalPulse pulse;
    check(pulse.prepare(17,config),"prepare an explicit local pulse tempo band");
    return pulse;
}

void pulse_band_preserves_full_row() {
    using namespace dsp_kernels;
    // The overlap makes the relative divisor of the two rows observable after
    // maximum normalization. The first row can select an implicit complex zero.
    const PulseBandRows rows{{
        {-1.f,-0.f,-0.f,-1.f,-1.f,0.f,0.f,-1.f,-0.f,0.f,.5f,-.5f,0.f,.75f,-0.f,-0.f,1.f,-0.f},
        {0.f,0.f,1.f,0.f,0.f,1.f,1.f,-0.f,0.f,-0.f,0.f,.5f,.5f,0.f,-0.f,-0.f,1.f,0.f}
    }};
    constexpr std::array<float,9> zero_prior{};
    for(const auto band:{std::array{30.f,180.f},std::array{-1.f,180.f},std::array{120.f,1000.f},
                        std::array{121.f,179.f},std::array{500.f,550.f},std::array{240.f,241.f},std::array{-1.f,1000.f}}){
        auto pulse=prepared_pulse_band(band[0],band[1]);
        std::array<float,17> restricted{},full{};
        const FloatMatrixSource input{&rows,read_pulse_band_row};
        const auto before=allocations;
        check(pulse.process(input,2,restricted) && pulse.process(input,2,full,zero_prior),
              "both no-prior and full zero-prior paths accept the same complex rows");
        check(std::memcmp(restricted.data(),full.data(),sizeof(full))==0,
              "band selection preserves implicit zero bins, lexicographic ties and output bits");
        check(allocations==before,"local pulse band selection does not allocate");
    }
}

void pulse_band_validates_omitted_bins() {
    using namespace dsp_kernels;
    auto pulse=prepared_pulse_band(60.f,180.f);
    PulseBandRows rows{};
    rows[0][0]=std::numeric_limits<float>::quiet_NaN();
    std::array<float,17> output;
    output.fill(3.f);
    const auto before=output;
    const FloatMatrixSource input{&rows,read_pulse_band_row};
    check(!pulse.process(input,2,output) && output==before,"nonfinite data in a masked bin rejects before publication");
    rows[0][0]=0.f;
    rows[0][2]=std::numeric_limits<float>::max();
    check(!pulse.process(input,2,output) && output==before,"in-band score overflow rejects before publication");
}

void pulse_window_cache_cases() {
    pulse_band_preserves_full_row();
    pulse_band_validates_omitted_bins();
    pulse_overlap_weight_reuse();
    pulse_window_reuse(32,1);
    pulse_window_reuse(31,3);
    pulse_reuses_stable_windows();
}

void kernel_cases(std::string_view mode) {
    if(mode=="all" || mode=="--geometry"){tempo_grid_geometry();tempo_period_geometry();}
    if(mode=="all" || mode=="--acf-padding")equivalent_acf_padding();
    if(mode=="all" || mode=="--pulse-reuse")pulse_window_cache_cases();
    if(mode=="all" || mode=="--core"){grouped_lag_detrend();tempo_octaves_and_transition();diagnostic_contracts_and_resources();interpolation_and_ratios();}
}
}
void* operator new(std::size_t n){++allocations;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(int argc,char** argv){
    const std::string_view mode=argc>1?argv[1]:"all";
    if(mode=="all" || mode=="--stream")partitions_and_prefixes();
    if(mode=="all" || mode=="--boundaries")boundary_matrix();
    if(mode=="all" || mode=="--admission")profile_admission();
    if(mode=="all" || mode=="--profiles")configurable_profiles();
    if(mode=="all" || mode=="--clock")default_and_fractional_profiles();
    if(mode=="all" || mode=="--variants")configurable_variants();
    if(mode=="all" || mode=="--transition")runtime_tempo_transition();
    if(mode=="all" || mode=="--beat-silence")per_frame_silence();
    if(mode=="all" || mode=="--tempogram-rows")partitioned_tempogram_rows();
    kernel_cases(mode);
    std::puts("librosa adapted selected checks PASS");
}
