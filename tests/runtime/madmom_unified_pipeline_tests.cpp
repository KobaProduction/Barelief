#include "../support/rhythm_snapshot_fixture.h"
#include <core_app/numeric_madmom_unified_graph.h>
#include <core_app/numeric_snapshot_extent.h>
#include <dataflow_runtime/runtime.h>
#include <dataflow_runtime/numeric_operation_binding.h>
#include <dsp_graph_adapters/profile.h>
#include <speex_backend.h>
#include <dsp_kernels/spectral_novelty.h>
#include <dsp_kernels/beat_tracking_sequence.h>
#include <dsp_kernels/crf_beat_sequence.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <limits>
#include <stdexcept>
#include <source_location>
#include <string_view>

namespace {
using namespace signal_contracts;using namespace domain;using namespace dataflow_runtime;
std::size_t allocations=0;
void check(bool value,const char* message,std::source_location where=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL madmom unified line%u: %s\n",where.line(),message);std::exit(1);}
}
std::uint64_t now(void*) noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
NumericRuntimeProfile profile() {
    constexpr FrameLimits frames{1,4194304,33554432,4194304,4096,65536};
    NumericRuntimeProfile p{{512,2048,64,128,16777216,33554432,frames},
        {{134217728,134217728,134217728,1048576},0,536870912},
        {1048576,8,4194304,4194304,4194304},{true,true,true}};
    p.music_enabled=true;p.experimental_resampling_enabled=true;p.resampler_backend=&desktop_resampling::speex_backend_factory();
    p.monotonic_nanoseconds=now;return dsp_graph_adapters::with_dsp_operations(std::move(p));
}
float value(const NumericView& view,std::size_t row,std::size_t column=0) {
    float result=0;check(load_element(view,{0,row,column},result)==Status::ok,"read float");return result;
}
std::uint64_t signature(const NumericView& view) {
    std::uint64_t hash=1469598103934665603ull;
    for(std::size_t row=0;row<view.actual[0];++row)for(std::size_t col=0;col<view.actual[1];++col){
        std::uint64_t bits=0;check(load_bits(view,{0,row,col},view.contract->dtype,bits)==Status::ok,"hash numeric");hash=(hash^bits)*1099511628211ull;
    }
    return hash^view.actual[0];
}
using ActivationKey=std::array<std::uint64_t,6>;
ActivationKey activation_key(const FrameStamp& stamp) noexcept {
    // History assigns its own sequence but retains the source and signal time.
    return {stamp.producer_epoch,stamp.generation,stamp.epoch,stamp.graph_revision,stamp.source_sequence,
        std::uint64_t(stamp.timestamp_ticks)};
}
struct Seen {
    std::array<float,2048> odf{};std::size_t odf_count=0;
    std::array<ActivationKey,2048> odf_keys{};
    std::array<std::array<std::uint64_t,128>,18> hashes{};std::array<std::size_t,18> count{};
    std::array<std::size_t,12> diagnostic{};std::array<float,3> bpm{};
    std::array<std::array<float,256>,3> beats{};std::array<std::size_t,3> beat_count{};
    std::array<double,128> origins{},ends{};std::array<std::size_t,128> extents{};
    std::size_t snapshots=0,short_results=0;std::uint64_t epoch=0;double available=0,origin=0,frame_rate=60;rhythm_frontend::Profile geometry;
    std::uint64_t activation_signature=0;std::array<std::uint64_t,4> activation_provenance{};
    void spectral_output(NodeId node,PortId port,const NumericView& view) {
        if(!port)record(std::size_t(node-20040+6),view);
        else if(view.actual[0])++diagnostic[std::size_t(node-20040)];
    }
    void activation(const NumericView& view,const FrameStamp& stamp) {
        check(odf_count<odf.size(),"bounded ODF trace");
        odf_keys[odf_count]=activation_key(stamp);odf[odf_count++]=value(view,0);
    }
    std::size_t snapshot_end(const FrameStamp& stamp,std::size_t frames) const {
        const auto observed=std::span(odf_keys).first(odf_count);
        const auto found=std::ranges::find(observed,activation_key(stamp));
        const auto end=found==observed.end()?0:std::size_t(found-observed.begin())+1;
        if(!end || end<frames)
            std::fprintf(stderr,"madmom snapshot=%zu stamp=(producer%llu generation%llu epoch%llu revision%llu source%llu ticks%lld) callback_prefix=%zu matched_end=%zu rows=%zu\n",
                snapshots,(unsigned long long)stamp.producer_epoch,(unsigned long long)stamp.generation,(unsigned long long)stamp.epoch,
                (unsigned long long)stamp.graph_revision,(unsigned long long)stamp.source_sequence,(long long)stamp.timestamp_ticks,
                odf_count,end,frames);
        check(end && end>=frames,"snapshot stamp identifies an observed activation with sufficient preceding rows");
        return end;
    }
    void verify_snapshot_rows(const NumericView& view,const FrameStamp& stamp,std::size_t frames) const {
        const auto end=snapshot_end(stamp,frames);
        for(std::size_t row=0;row<frames;++row){
            const auto actual=std::bit_cast<std::uint32_t>(value(view,row));
            const auto expected=std::bit_cast<std::uint32_t>(odf[end-frames+row]);
            if(actual==expected)continue;
            std::fprintf(stderr,"madmom snapshot=%zu ticks=%lld end=%zu filled=%zu row=%zu expected=%08x actual=%08x\n",
                snapshots,(long long)stamp.timestamp_ticks,end,frames,row,unsigned(expected),unsigned(actual));
            check(false,"shared history contains the exact activation rows through the snapshot's own endpoint");
        }
    }
    void snapshot(const NumericView& view,const FrameStamp& stamp) {
        check(snapshots<origins.size(),"bounded snapshot trace");check(view.actual[0]>0,"nonempty history");
        rhythm_frontend::SnapshotExtent extent;check(rhythm_snapshot_fixture::extent(view,geometry,extent),"shared snapshot mapper validates actual time axis");
        check(extent.processed_until_seconds<=available+1e-9,"processed extent precedes actual delivery boundary");
        verify_snapshot_rows(view,stamp,extent.frames);
        activation_signature=signature(view);activation_provenance={stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision};
        origin=extent.origin_seconds;origins[snapshots]=origin;ends[snapshots]=extent.frame_grid_end_seconds-double(geometry.hop_samples)/geometry.sample_rate;
        extents[snapshots++]=extent.frames;epoch=stamp.producer_epoch;
    }
    void track(std::size_t index,const NumericView& view) {
        check(view.actual[0]<=256,"bounded beats");beat_count[index]=view.actual[0];
        for(std::size_t k=0;k<view.actual[0];++k){beats[index][k]=value(view,k);check(beats[index][k]>=0 && origin+beats[index][k]<=available,"event occurs within available PCM");}
    }
    void scalar_snapshot(const NumericView& view,const FrameStamp& stamp) {
        check(signature(view)==activation_signature && activation_provenance==std::array<std::uint64_t,4>{stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision},
            "derived scalar view retains exact activation values and epoch provenance");
        rhythm_frontend::SnapshotExtent extent;check(rhythm_snapshot_fixture::extent(view,geometry,extent),"derived vector retains actual snapshot coordinates");
        check(snapshots && extent.frames==extents[snapshots-1] && extent.origin_seconds==origin &&
            std::abs(extent.frame_grid_end_seconds-ends[snapshots-1]-double(geometry.hop_samples)/geometry.sample_rate)<1e-9,
            "matrix and scalar consumers share identical actual temporal extent");
    }

    void index_clock(std::size_t index,const NumericView& view) {
        check(view.actual[0]==beat_count[index],"seconds/indices paired extent");
        for(std::size_t k=0;k<view.actual[0];++k){std::uint64_t frame=0;check(load_element(view,{0,k,0},frame)==Status::ok,"beat index diagnostic");
            check(std::abs(beats[index][k]-double(frame)/frame_rate)<1e-5,"real configured clock converts beat index to seconds");}
    }
    void record(std::size_t slot,const NumericView& view) {
        check(count[slot]<128,"bounded hash trace");hashes[slot][count[slot]++]=signature(view);
    }
    void observe(const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output || !event.frame.stamp.available)return;
        check(event.status==Status::ok,"available result status");const auto& view=std::get<NumericView>(event.frame.payload);
        const auto node=event.identity.node;const auto port=event.identity.port;
        if(node==20017 && !port)activation(view,event.frame.stamp);
        if(node==20019 && !port)snapshot(view,event.frame.stamp);
        if(node==20021 && !port)scalar_snapshot(view,event.frame.stamp);
        if(node>=20023 && node<=20027 && !port){
            record(std::size_t(node-20023),view);
            if(node<=20025)track(std::size_t(node-20023),view);
            if(node>=20026 && view.actual[0])bpm[std::size_t(node-20026)]=value(view,0,0);
            if(view.actual[0]==0)++short_results;
        }
        if(node>=20023 && node<=20025 && port==1)index_clock(std::size_t(node-20023),view);
        if(node==20022 && !port)record(5,view);
        if(node>=20040 && node<=20051)spectral_output(node,port,view);
    }
    static void output(void* user,const NumericPortFrameView& event) {static_cast<Seen*>(user)->observe(event);}
};
struct Fixture {
    rhythm_frontend::Profile geometry;madmom_unified::Config config;
    NumericProcessingGraph graph;NumericContract input;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    Seen seen;std::array<float,4096> ingress{};std::int64_t position=0;std::uint64_t sequence=0,epoch=1,local_sequence=0;double maximum_ms=0,total_ms=0;
    explicit Fixture(rhythm_frontend::Profile p={},madmom_unified::Config c={},std::uint32_t source_rate=36000):geometry(p),config(c) {
        seen.geometry=p;seen.frame_rate=double(p.sample_rate)/p.hop_samples;graph=madmom_unified::make(p,c,source_rate).finish();input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
        const auto status=PreparedGraph::prepare_numeric(graph,profile(),plan,context);
        if(status!=Status::ok)std::fprintf(stderr,"prepare status%u\n",unsigned(status));
        check(status==Status::ok,"prepare complete madmom composition");
        check(std::count_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.kind=="RealFourier";})==1,"one shared PCM FFT");
        check(std::none_of(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.kind.starts_with("Pcm") && n.kind!="PcmResampler";}),"no hidden PCM FFT convenience path");
    }
    FrameStamp source_stamp(std::size_t count) const {
        FrameStamp stamp;stamp.sequence=sequence;stamp.producer_epoch=epoch;stamp.epoch=epoch;stamp.generation=17;stamp.graph_revision=23;
        stamp.stream_id="madmom-test";stamp.timestamp_ticks=position;stamp.sample_begin=position;stamp.sample_count=count;stamp.has_sample_interval=true;return stamp;
    }
    Status offer(std::span<const float> samples,const FrameStamp& stamp) {
        const PlaneLayout plane{0,{sizeof(float),0}};std::copy(samples.begin(),samples.end(),ingress.begin());
        const NumericView view{&input,std::as_bytes(std::span(ingress)),{&plane,1},{samples.size(),1}};
        seen.available=double(stamp.sample_begin+std::int64_t(samples.size()))/input.clock.sample_rate;
        const auto before=allocations,start=now(nullptr);const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{}, {Seen::output,nullptr,nullptr,&seen});
        const auto ms=double(now(nullptr)-start)/1e6;maximum_ms=std::max(maximum_ms,ms);total_ms+=ms;
        check(allocations==before,"bounded prepared C++ allocations");return status;
    }
    void feed(std::span<const float> samples,bool gap=false) {
        ++sequence;auto stamp=source_stamp(samples.size());stamp.discontinuity=gap;
        const auto status=offer(samples,stamp);
        if(status!=Status::ok)for(const auto& node:graph.nodes)if(const auto stats=plan->node_stats(node.id,*context);stats && stats->errors)
            std::fprintf(stderr,"node%d %s errors%llu status%u\n",int(node.id),node.kind.c_str(),static_cast<unsigned long long>(stats->errors),unsigned(status));
        check(status==Status::ok,"process actual madmom graph");position+=std::int64_t(samples.size());
    }
    void missing(std::size_t count) {
        auto stamp=source_stamp(count);stamp.available=false;stamp.sequence=sequence+(++local_sequence);stamp.producer_epoch=0;stamp.generation=0;
        seen.available=double(position+std::int64_t(count))/input.clock.sample_rate;const auto before=allocations;
        check(plan->advance_unavailable_source(1,stamp,*context,{}, {Seen::output,nullptr,nullptr,&seen})==Status::ok,"known-clock unavailable advances typed silence");
        check(allocations==before,"unavailable path retains prepared allocation bounds");position+=std::int64_t(count);
    }
};
float sample(std::size_t i,std::uint32_t rate,bool silence) {
    if(silence)return 0;const std::size_t beat=rate/2,local=i%beat;const double time=double(i)/rate;
    const double burst=local<rate/16?std::exp(-60.*double(local)/rate):0.;
    const double frequency=(i/beat)%2?1300.:650.;
    return float(.4*burst*(std::sin(6.283185307179586*frequency*time)+.4*std::sin(6.283185307179586*2300*time)));
}
void stream(Fixture& f,std::size_t count,std::size_t packet=4096,bool silence=false) {
    std::array<float,4096> samples{};
    while(count){const auto take=std::min(count,packet);for(std::size_t i=0;i<take;++i)samples[i]=sample(std::size_t(f.position)+i,f.input.clock.sample_rate,silence);
        f.feed(std::span(samples).first(take));count-=take;}
}
void compare(const Seen& a,const Seen& b) {
    check(a.odf_count==b.odf_count,"packet ODF counts");
    for(std::size_t i=0;i<a.odf_count;++i){
        if(a.odf[i]!=b.odf[i])std::fprintf(stderr,"ODF mismatch row%zu frames%zu snapshots%zu values%.9g/%.9g\n",i,a.odf_count,a.snapshots,double(a.odf[i]),double(b.odf[i]));
        check(a.odf[i]==b.odf[i],"packet/prefix exact ODF");
    }
    for(std::size_t k=0;k<a.count.size();++k){check(a.count[k]==b.count[k],"packet result counts");
        for(std::size_t i=0;i<a.count[k];++i)check(a.hashes[k][i]==b.hashes[k][i],"packet/prefix exact revisable results");}
    check(a.snapshots==b.snapshots,"same snapshot cadence");
    for(std::size_t i=0;i<a.snapshots;++i)check(a.origins[i]==b.origins[i] && a.ends[i]==b.ends[i],"same actual snapshot extent");
}
void measurements(const Fixture& f) {
    const auto memory=f.plan->memory_requirements();
    std::printf("prepared state_bytes%zu buffer_bytes%zu scratch_bytes%zu\n",memory.state_bytes,memory.buffer_bytes,memory.scratch_bytes);
    for(const auto& node:f.graph.nodes)if(node.id==10007 || (node.id>=20023 && node.id<=20027) || (node.id>=20040 && node.id<=20051)){
        const auto stats=f.plan->node_stats(node.id,*f.context);
        check(stats && !stats->errors,"all measured branches supported");
        std::printf("node%d %s calls%llu self_total_ms%.3f max_self_ms%.3f\n",int(node.id),node.kind.c_str(),
            static_cast<unsigned long long>(stats->calls),double(stats->self_nanoseconds)/1e6,double(stats->max_self_nanoseconds)/1e6);
    }
}
void quality(Fixture& f) {
    const auto expected=1+(std::size_t(f.position)*f.geometry.sample_rate/f.input.clock.sample_rate-f.geometry.fft_size)/f.geometry.hop_samples;
    check(f.seen.odf_count==expected,"every60Hz frame reaches streaming SuperFlux");
    const auto stats=f.plan->node_stats(10007,*f.context);check(stats && !stats->errors && stats->calls==expected,"one PCM FFT per full frame");
    check(f.seen.snapshots>20 && f.seen.origins[f.seen.snapshots-1]>0,"history rollover retains positive actual origin");
    check(f.seen.extents[f.seen.snapshots-1]==rhythm_frontend::frames_for_seconds(f.config.history_seconds,f.geometry),"history seconds independent of compact512");
    check(std::abs(f.seen.bpm[0]-120)<6 && std::abs(f.seen.bpm[1]-120)<6,"known120 BPM comb and ACF");
    for(std::size_t mode=0;mode<3;++mode){check(f.seen.beat_count[mode]>8,"Fixed Local CRF find rhythmic grid");
        for(std::size_t i=2;i<f.seen.beat_count[mode];++i){
            check(std::abs((f.seen.beats[mode][i]-f.seen.beats[mode][i-1])-.5f)<.09f,"known half-second beat geometry");
            const auto absolute=f.seen.origin+f.seen.beats[mode][i];
            check(std::abs(absolute-std::round(absolute*2)/2)<double(f.geometry.fft_size+f.geometry.hop_samples)/f.geometry.sample_rate,"known pulse phase within honest analysis-window extent");}}
    for(std::size_t method=0;method<12;++method)check(f.seen.count[method+6]==f.seen.snapshots && f.seen.diagnostic[method]>0,"every classical novelty and diagnostics available");
    std::printf("profile Fs%u N%u hop%u history%.1f: frames%zu snapshots%zu BPM %.3f %.3f max_ingress_ms %.3f total_ms %.3f\n",
        f.geometry.sample_rate,f.geometry.fft_size,f.geometry.hop_samples,f.config.history_seconds,f.seen.odf_count,f.seen.snapshots,f.seen.bpm[0],f.seen.bpm[1],f.maximum_ms,f.total_ms);measurements(f);
}
struct Rows {
    std::span<const float> values;std::size_t columns=1;
    static bool read(const void* user,std::size_t row,std::span<float> out) noexcept {
        const auto& self=*static_cast<const Rows*>(user);
        if(out.size()!=self.columns || (row+1)*self.columns>self.values.size())return false;
        std::copy_n(self.values.begin()+row*self.columns,self.columns,out.begin());return true;
    }
};
struct Destination {
    std::array<float,12> values{};
    static bool write(void* user,std::size_t row,std::span<const float> value) noexcept {
        auto& self=*static_cast<Destination*>(user);if(row>=self.values.size() || value.size()!=1)return false;
        self.values[row]=value[0];return true;
    }
};
void phase_convention() {
    std::array<float,48> features{};std::array<float,96> raw{},shifted{};
    for(std::size_t row=0;row<12;++row){
        for(std::size_t band=0;band<4;++band)features[row*4+band]=float(1+band)*float(1+row%4);
        for(std::size_t bin=0;bin<8;++bin){raw[row*8+bin]=float(.18*bin+.03*row*(bin+1));shifted[row*8+bin]=raw[row*8+bin]+float(3.14159265358979323846*(bin%2));}
    }
    const Rows magnitudes{features,4},unshifted{raw,8},circular{shifted,8};
    const std::array<dsp_kernels::FilterBandSupport,4> support{{{0,2},{2,2},{4,2},{6,2}}};
    dsp_kernels::SpectralNoveltyConfig config;config.method=dsp_kernels::SpectralNoveltyMethod::PhaseMaskedDifference;
    check(config.phase_step==0,"real legacy circular phase_step default zero retained");
    dsp_kernels::PreparedSpectralNovelty legacy,adapted,wrong;Destination a,b,c;
    check(legacy.prepare(12,4,8,config,support) && wrong.prepare(12,4,8,config,support),"legacy and deliberate wrong convention prepared");
    config.phase_step=3.14159265358979323846f;check(adapted.prepare(12,4,8,config,support),"shared unshifted convention prepared");
    check(legacy.process({&magnitudes,Rows::read},{&circular,Rows::read},12,{&a,Destination::write}),"legacy circular masked novelty");
    check(adapted.process({&magnitudes,Rows::read},{&unshifted,Rows::read},12,{&b,Destination::write}),"adapted unshifted masked novelty");
    check(wrong.process({&magnitudes,Rows::read},{&unshifted,Rows::read},12,{&c,Destination::write}),"wrong convention counterexample");
    float difference=0;
    for(std::size_t i=0;i<a.values.size();++i){check(std::abs(a.values[i]-b.values[i])<2e-5f,"zero circular and pi unshifted produce equal legacy phase mask");difference=std::max(difference,std::abs(b.values[i]-c.values[i]));}
    check(difference>1,"convention counterexample materially detects omitted zero to pi adaptation");
    std::printf("phase convention max wrong-mask delta %.8f; physical equivalence tolerance2e-5\n",difference);
}
void configuration() {
    const auto example=madmom_unified::example();
    check(std::count_if(example.graph.nodes.begin(),example.graph.nodes.end(),[](const auto& node){return node.kind=="RealFourier";})==1,"public example composes one shared FFT");
    for(const float seconds:{-1.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}){
        madmom_unified::Config c;c.activation_smoothing_seconds=seconds;bool rejected=false;
        try {madmom_unified::make({},c);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"invalid smoothing rejected before frame-count conversion");
    }
    madmom_unified::Config c;c.minimum_history_seconds=c.history_seconds+1;bool rejected=false;
    try {madmom_unified::make({},c);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"minimum context cannot exceed prepared history forever");
}
void partition_and_quality() {
    Fixture a,b;stream(a,36000*12,97);stream(b,36000*12);compare(a.seen,b.seen);quality(b);
}
void alternate_profile() {
    rhythm_frontend::Profile p;p.sample_rate=32000;p.fft_size=2048;p.hop_samples=400;p.grid_refresh_seconds=.25;
    madmom_unified::Config c;c.history_seconds=8;c.minimum_history_seconds=1.25;c.bands_per_octave=18;
    Fixture f(p,c);stream(f,32000*10);quality(f);
}
struct HistoryState {FrameStamp stamp;std::uint64_t filled=0;};
HistoryState inspect_history(Fixture& f) {
    DataFrameView value;HistoryState state;
    check(f.plan->history(20018,0,*f.context,value,&state.filled)==Status::ok,"inspect actual family history");
    state.stamp=value.stamp;return state;
}
void same_lineage(const FrameStamp& a,const FrameStamp& b) {
    check(a.sequence==b.sequence && a.source_sequence==b.source_sequence && a.epoch==b.epoch && a.producer_epoch==b.producer_epoch &&
        a.generation==b.generation && a.graph_revision==b.graph_revision && a.timestamp_ticks==b.timestamp_ticks && a.sample_begin==b.sample_begin,
        "partial unavailable never overwrites retained history lineage");
}
void fractional_clock() {
    rhythm_frontend::Profile p;p.hop_samples=601;madmom_unified::Config c;c.history_seconds=2;c.minimum_history_seconds=.25;
    Fixture a(p,c),b(p,c);stream(a,72000,97);stream(b,72000);compare(a.seen,b.seen);
    check(a.seen.odf_count==113 && a.seen.snapshots==10,"actual601 sample hop and configurable refresh geometry");
    for(const auto count:a.seen.count)check(count==a.seen.snapshots,"every601Hz-grid branch publishes matched diagnostics/results");
    check(a.plan->node_stats(10007,*a.context)->calls==113,"one shared FFT for noninteger frame rate");
    std::printf("fractional Fs36000 hop601: frames%zu snapshots%zu all18branch traces exact97/4096\n",a.seen.odf_count,a.seen.snapshots);
}
void shared_history_rollover() {
    madmom_unified::Config c;c.history_seconds=10;c.spectral_variants=false;Fixture a({},c),b({},c);
    stream(a,432000,97);stream(b,432000);compare(a.seen,b.seen);
    const auto state=inspect_history(b);check(state.filled==600 && b.seen.extents[b.seen.snapshots-1]==600 && b.seen.origin>1,"one shared activation history rolls over on actual ten-second extent");
    check(std::abs(b.seen.bpm[0]-120)<6 && std::abs(b.seen.bpm[1]-120)<6,"shared scalar view retains known tempo evidence");
    for(std::size_t mode=0;mode<3;++mode){check(b.seen.beat_count[mode]>=2,"all beat decoders consume shared activation vector");
        for(std::size_t i=1;i<b.seen.beat_count[mode];++i)check(std::abs(b.seen.beats[mode][i]-b.seen.beats[mode][i-1]-.5f)<.09f,"shared history retains beat-grid clock");}
    check(std::count_if(b.graph.nodes.begin(),b.graph.nodes.end(),[](const auto& node){return node.id>=20018 && node.id<=20021 && (node.kind=="Spectrogram" || node.kind=="NumberAccumulator");})==1,"one activation-history operation for matrix and scalar consumers");
    std::printf("shared history rollover: frames%zu snapshots%zu BPM%.3f/%.3f exact97/4096\n",b.seen.odf_count,b.seen.snapshots,b.seen.bpm[0],b.seen.bpm[1]);
}

void unavailable_transitions() {
    madmom_unified::Config c;c.history_seconds=2;c.spectral_variants=false;Fixture f({},c);
    stream(f,4095);check(f.seen.odf_count==0,"4095 known samples remain partial");
    f.missing(1);check(f.seen.odf_count==1,"one unavailable typed-zero sample completes4096 window");
    const auto first=inspect_history(f);check(first.filled==1 && first.stamp.producer_epoch==1 && first.stamp.generation==17,"local completion inherits real provider lineage");
    f.missing(600);f.missing(600);check(f.seen.odf_count==3,"consecutive unavailable intervals preserve60Hz ingestion");
    const auto retained=inspect_history(f);f.missing(1);const auto partial=inspect_history(f);
    check(partial.filled==retained.filled,"partial fallback adds no invented history row");same_lineage(retained.stamp,partial.stamp);
    stream(f,599);check(f.sequence==2 && f.seen.odf_count==4,"lower real provider sequence recovers after larger synthetic sequences");
    check(inspect_history(f).filled==4,"continuous warm recovery retains existing window/history");
    f.epoch=2;f.position=0;stream(f,4095);const auto empty=inspect_history(f);
    check(empty.filled==0 && empty.stamp.producer_epoch==2 && empty.stamp.generation==17,"epoch partial reset preserves new empty-history lineage");
    stream(f,1);const auto fresh=inspect_history(f);check(fresh.filled==1 && f.seen.epoch==2 && f.seen.origin==0,"new epoch full window starts clean atzero");
    std::array<float,1> samples{};auto retired=f.source_stamp(1);retired.sequence=f.sequence+1;retired.producer_epoch=1;retired.epoch=1;
    check(f.offer(samples,retired)!=Status::ok,"retired provider remains rejected after local fallback and epoch reset");
    const auto after=inspect_history(f);check(after.filled==fresh.filled,"retired input does not mutate current history");same_lineage(after.stamp,fresh.stamp);
}
void rejected_admission(const rhythm_frontend::Profile& requested,rhythm_frontend::Ports selected) {
    auto b=rhythm_frontend::make();const auto before=b.graph;bool rejected=false;
    try {madmom_unified::append(b,selected,requested);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"family rejects mismatched shared physical profile/ports");
    check(graph_core::same_numeric_processing_graph(before,b.graph),"profile mismatch rejected before graph mutation");
}
void profile_admission() {
    const auto ports=rhythm_frontend::endpoints();std::array<rhythm_frontend::Profile,5> bad;
    bad[0].sample_rate=32000;bad[1].fft_size=2048;bad[2].hop_samples=601;bad[3].window_function="hamming";bad[4].periodic=false;
    for(const auto& p:bad)rejected_admission(p,ports);
    auto inconsistent=ports;inconsistent.real=inconsistent.imaginary;rejected_admission({},inconsistent);
    inconsistent=ports;inconsistent.useful_magnitude=inconsistent.unwindowed_pcm;rejected_admission({},inconsistent);
    inconsistent=ports;inconsistent.sample_rate=inconsistent.fft_size;rejected_admission({},inconsistent);
    auto b=rhythm_frontend::make();rhythm_frontend::Profile independent;independent.grid_refresh_seconds=.35;
    madmom_unified::Config c;c.history_seconds=3;c.minimum_history_seconds=.75;
    const auto out=madmom_unified::append(b,ports,independent,c);check(out.crf.node>=0 && !b.finish().nodes.empty(),"cadence and history independent of physical frontend admission");
}

madmom_unified::Config zero_context_config() {
    madmom_unified::Config c;c.history_seconds=2;c.minimum_history_seconds=0;c.spectral_variants=false;return c;
}
NumericBufferContract physical(const NumericContract& contract) noexcept {
    return {contract.dtype,{contract.shape.rank,contract.shape.extents},contract.representation,contract.channel_order.size()};
}
struct TrackingCase {
    std::array<std::uint32_t,1> channels{0};NumericContract input,event_contract,index_contract,histogram_contract;
    NumericBufferContract physical_input;std::array<NumericBufferContract,3> physical_outputs;
    std::array<float,600> values{};std::array<float,601> events{};std::array<std::uint64_t,601> indices{};std::array<float,77> histogram{};
    PlaneLayout floats{0,{4,0}},integers{0,{8,0}};ConfiguredProcessingNode node;
    std::array<NumericOperationOutput,3> outputs;std::unique_ptr<PreparedNumericOperation> operation;
    static OwnedProcessingContract own(const NumericContract& c) {
        OwnedProcessingContract out;check(own_processing_contract(c,profile().admission.frame,1048576,out)==Status::ok,"own direct tracking contract");return out;
    }
    TrackingCase(bool local,double minimum=0,float smoothing=.14f) {
        input.channel_order=channels;input.representation.alignment=4;input.shape={Rank::Vector,{Axis::Time,Axis::None},{{{0,600},{1,1}}}};
        input.coordinates[0]={CoordinateMode::Regular,NumericUnit::Seconds,{0,1},{1,60}};
        event_contract=input;event_contract.coordinates={};event_contract.shape={Rank::Vector,{Axis::Declared,Axis::None},{{{0,601},{1,1}}}};
        index_contract=event_contract;index_contract.dtype=DType::UInt64;index_contract.representation.alignment=8;
        histogram_contract=event_contract;histogram_contract.shape.extents[0]={0,77};
        node.id=2;node.kind="AdaptedBeatTrackingSequence";node.parameters=TransformProcessingParameters{{{"frame_rate",NumericLiteral{60.}},
            {"history_seconds",NumericLiteral{2.f}},{"minimum_history_seconds",NumericLiteral{minimum}},
            {"variable_tempo",local},{"activation_smoothing_seconds",NumericLiteral{smoothing}}}};
        node.inputs={{0,PortDirection::Input,own(input)}};node.outputs={{0,PortDirection::Output,own(event_contract)},
            {1,PortDirection::Output,own(index_contract)},{2,PortDirection::Output,own(histogram_contract)}};
        ResolvedProcessingNode resolved;resolved.id=node.id;resolved.kind=node.kind;resolved.parameters=&node.parameters;resolved.inputs=node.inputs;resolved.outputs=node.outputs;
        const auto factory=dsp_graph_adapters::make_dsp_operation_factory();std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const auto p=profile();
        check(factory->describe(numeric_operation_node_view(resolved),descriptor)==Status::ok &&
            factory->prepare(std::move(descriptor),numeric_operation_profile(p),operation)==Status::ok,
            "prepare direct Fixed/Local adapter");
        physical_outputs={physical(event_contract),physical(index_contract),physical(histogram_contract)};
    }
    Status run(std::size_t rows,bool available=true) {
        physical_input=physical(input);
        NumericOperationInput source{0,{&physical_input,std::as_bytes(std::span(values)),{&floats,1},{rows,1}},{},available?Status::ok:Status::unavailable,std::span(values).first(rows)};
        outputs[0].port=0;outputs[0].value={&physical_outputs[0],std::as_writable_bytes(std::span(events)),{&floats,1},{601,1}};
        outputs[1].port=1;outputs[1].value={&physical_outputs[1],std::as_writable_bytes(std::span(indices)),{&integers,1},{601,1}};
        outputs[2].port=2;outputs[2].value={&physical_outputs[2],std::as_writable_bytes(std::span(histogram)),{&floats,1},{77,1}};
        const auto before=allocations;const auto status=operation->process({&source,1},outputs,{});
        check(before==allocations,"direct availability computation allocates nothing");return status;
    }
    void empty() const {
        for(const auto& out:outputs)
            check(!out.value.actual[0] && out.status==Status::ok,"all diagnostics report available-empty");
    }
    void positive(bool local,float smoothing=.14f) {
        for(std::size_t i=0;i<values.size();++i)values[i]=i%30<2?1.f:0.f;
        dsp_kernels::BeatTrackingSequenceConfig c;c.histogram.frame_rate=60;c.histogram.history_seconds=2;c.variable_tempo=local;c.activation_smoothing_seconds=smoothing;
        dsp_kernels::PreparedBeatTrackingSequence reference;check(reference.prepare(600,c),"prepare direct positive control kernel");
        for(const auto count:{std::size_t{1},std::size_t{13},std::size_t{14},std::size_t{120}}){
            check(reference.process(std::span(values).first(count)) && run(count)==Status::ok,"short and sufficient positive snapshots succeed");
            check(outputs[0].value.actual[0]==reference.events().size() && outputs[1].value.actual[0]==reference.positions().size() && outputs[2].value.actual[0]==reference.histogram().size(),"adapter retains every positive kernel diagnostic extent");
            for(std::size_t i=0;i<reference.events().size();++i)check(events[i]==reference.events()[i] && indices[i]==reference.positions()[i],"positive event values and positions unchanged");
            for(std::size_t i=0;i<reference.histogram().size();++i)check(histogram[i]==reference.histogram()[i],"positive histogram values unchanged");
        }
        check(outputs[0].value.actual[0]>0,"sufficient positive evidence is not suppressed");
        if(!local && smoothing==.14f){
            check(run(1)==Status::ok && !outputs[0].value.actual[0] && !outputs[1].value.actual[0] && outputs[2].value.actual[0]==77,"warm Fixed short positive clears both event outputs and retains current histogram");
            check(run(120)==Status::ok && outputs[0].value.actual[0]==reference.events().size() && outputs[1].value.actual[0]==reference.positions().size(),"Fixed supported evidence recovers after insufficient search context");
        }
    }
};
void tracking_domain_case(bool local,double minimum,std::size_t rows,float quantity) {
    TrackingCase f(local,minimum);if(rows)f.values[rows-1]=quantity;
    const auto status=f.run(rows);
    if(rows && (!std::isfinite(quantity) || quantity<0)){
        check(status==Status::invalid_argument,"invalid activation domain is rejected before every requested warmup gate");
        for(const auto& out:f.outputs)check(out.status!=Status::ok,"invalid evidence does not publish available no_result or stale diagnostics");
        return;
    }
    check(status==Status::ok,"finite nonnegative evidence is accepted at zero and positive context settings");
    for(const auto& out:f.outputs)check(out.status==Status::ok,"valid domain publishes every output");
    if(!rows || quantity==0 || double(rows)<std::ceil(minimum*60)){f.empty();return;}
    dsp_kernels::BeatTrackingSequenceConfig c;c.histogram.frame_rate=60;c.histogram.history_seconds=2;c.variable_tempo=local;
    dsp_kernels::PreparedBeatTrackingSequence reference;check(reference.prepare(600,c) && reference.process(std::span(f.values).first(rows)),"prepare supported-domain kernel control");
    check(f.outputs[0].value.actual[0]==reference.events().size() && f.outputs[1].value.actual[0]==reference.positions().size() &&
        f.outputs[2].value.actual[0]==reference.histogram().size(),"valid supported outputs retain kernel extents at every context setting");
    for(std::size_t i=0;i<reference.events().size();++i)check(f.events[i]==reference.events()[i] && f.indices[i]==reference.positions()[i],"valid event/index math unchanged by pre-warmup validation");
    for(std::size_t i=0;i<reference.histogram().size();++i)check(f.histogram[i]==reference.histogram()[i],"valid histogram math unchanged by pre-warmup validation");
}
void tracking_domain() {
    const std::array<float,7> quantities{0.f,-0.f,1.f,-1.f,std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
    for(const bool local:{false,true})for(const double minimum:{0.,.25,1.})for(const auto rows:{0u,1u,14u,15u,120u})
        for(const auto quantity:quantities)tracking_domain_case(local,minimum,rows,quantity);
    for(const bool local:{false,true}){
        TrackingCase f(local,.25);f.values[0]=-1;check(f.run(1)==Status::invalid_argument,"negative short warmup is invalid for Fixed and Local");
        f.values[0]=1;check(f.run(1)==Status::ok,"valid short evidence recovers after rejected input");f.empty();
        f.values[0]=-1;check(f.run(1,false)==Status::unavailable && f.outputs[0].status!=Status::ok,"unavailable input remains distinct from invalid available evidence");
        f.input.dtype=DType::UInt64;check(f.run(1)==Status::incompatible_contract,"changed physical schema remains incompatible before domain evaluation");
    }
    std::puts("PASS tracking domain: Fixed/Local x context0/.25/1 x rows0/1/14/15/120 x zero/signed-zero/positive/negative/NaN/+Inf/-Inf; status, schema, recovery, allocations");
}

struct HistogramDomainCase {
    std::array<std::uint32_t,1> channels{0};NumericContract input;std::array<NumericContract,5> contracts;
    NumericBufferContract physical_input;std::array<NumericBufferContract,5> physical_outputs;
    std::array<float,600> values{};std::array<std::array<float,601>,5> floats{};std::array<std::array<std::uint64_t,601>,5> indices{};
    PlaneLayout vector_plane{0,{4,0}},index_plane{0,{8,0}},matrix_plane{0,{8,4}};std::array<NumericOperationOutput,5> outputs;
    std::unique_ptr<PreparedNumericOperation> operation;std::size_t ports;
    HistogramDomainCase(bool crf,double minimum):ports(crf?5:4) {
        input.channel_order=channels;input.representation.alignment=4;input.shape={Rank::Vector,{Axis::Time,Axis::None},{{{0,600},{1,1}}}};
        input.coordinates[0]={CoordinateMode::Regular,NumericUnit::Seconds,{0,1},{1,60}};
        auto vector=input;vector.coordinates={};vector.shape={Rank::Vector,{Axis::Declared,Axis::None},{{{0,601},{1,1}}}};
        auto histogram=vector;histogram.shape.extents[0]={0,77};auto candidate=histogram;candidate.shape.rank=Rank::Matrix;candidate.shape.axes[1]=Axis::Declared;candidate.shape.extents[1]={2,2};
        auto index=vector;index.dtype=DType::UInt64;index.representation.alignment=8;
        dsp_kernels::IntervalHistogramConfig bounds;check(dsp_kernels::interval_histogram_parameters(60,40,250,2,bounds),"query exact declared histogram geometry");
        auto trials=index;trials.shape.extents[0]={0,5};auto scores=histogram;scores.shape.extents[0]={0,5};
        if(crf){vector.shape.extents[0]={0,600/bounds.minimum_interval};index.shape.extents[0]=vector.shape.extents[0];}
        contracts=crf?std::array{vector,index,trials,scores,candidate}:std::array{candidate,histogram,histogram,histogram,histogram};
        ConfiguredProcessingNode node;node.id=2;node.kind=crf?"AdaptedCrfBeatSequence":"TempoAnalysis";
        node.parameters=TransformProcessingParameters{{{"frame_rate",NumericLiteral{60.}},{"history_seconds",NumericLiteral{2.f}},
            {"minimum_history_seconds",NumericLiteral{minimum}},{"activation_smoothing_seconds",NumericLiteral{.14f}},
            {"histogram_smoothing",NumericLiteral{std::uint64_t{9}}},{"interpolate",false}}};
        node.inputs={{0,PortDirection::Input,TrackingCase::own(input)}};
        for(std::size_t k=0;k<ports;++k)node.outputs.push_back({PortId(k),PortDirection::Output,TrackingCase::own(contracts[k])});
        ResolvedProcessingNode resolved;resolved.id=node.id;resolved.kind=node.kind;resolved.parameters=&node.parameters;resolved.inputs=node.inputs;resolved.outputs=node.outputs;
        const auto factory=dsp_graph_adapters::make_dsp_operation_factory();std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const auto p=profile();const auto described=factory->describe(numeric_operation_node_view(resolved),descriptor);
        const auto prepared=described==Status::ok?factory->prepare(std::move(descriptor),numeric_operation_profile(p),operation):described;
        if(prepared!=Status::ok)std::fprintf(stderr,"domain fixture crf%d minimum%.2f prepare%u\n",int(crf),minimum,unsigned(prepared));
        check(prepared==Status::ok,"prepare full-capacity CRF or signed TempoAnalysis domain fixture");
        for(std::size_t port=0;port<ports;++port)physical_outputs[port]=physical(contracts[port]);
    }
    Status run(std::size_t rows,bool available=true) {
        physical_input=physical(input);
        NumericOperationInput source{0,{&physical_input,std::as_bytes(std::span(values)),{&vector_plane,1},{rows,1}},{},available?Status::ok:Status::unavailable,std::span(values).first(rows)};
        for(std::size_t k=0;k<ports;++k){
            const bool integer=contracts[k].dtype==DType::UInt64;const auto* plane=integer?&index_plane:contracts[k].shape.rank==Rank::Matrix?&matrix_plane:&vector_plane;
            outputs[k].port=PortId(k);outputs[k].value={&physical_outputs[k],integer?std::as_writable_bytes(std::span<std::uint64_t>(indices[k])):std::as_writable_bytes(std::span<float>(floats[k])),{plane,1},
                {std::size_t(contracts[k].shape.extents[0].maximum),std::size_t(contracts[k].shape.extents[1].maximum)}};
        }
        const auto before=allocations;const auto status=operation->process({&source,1},std::span(outputs).first(ports),{});check(before==allocations,"CRF/signed analysis domain path allocates nothing");return status;
    }
};
void domain_float_port(const HistogramDomainCase& f,std::size_t port,std::span<const float> expected) {
    check(f.outputs[port].value.actual[0]==expected.size(),"domain control retains float output extent");
    for(std::size_t i=0;i<expected.size();++i)check(std::bit_cast<std::uint32_t>(f.floats[port][i])==std::bit_cast<std::uint32_t>(expected[i]),"domain control retains raw float bits including no-tempo sentinel");
}
void domain_index_port(const HistogramDomainCase& f,std::size_t port,std::span<const std::size_t> expected) {
    check(f.outputs[port].value.actual[0]==expected.size(),"domain control retains index output extent");
    for(std::size_t i=0;i<expected.size();++i)check(f.indices[port][i]==expected[i],"domain control retains exact indices");
}
void domain_candidates(const HistogramDomainCase& f,std::size_t port,std::span<const dsp_kernels::HistogramTempo> expected) {
    check(f.outputs[port].value.actual[0]==expected.size() && f.outputs[port].value.actual[1]==2,"domain control retains candidate matrix extent");
    for(std::size_t i=0;i<expected.size();++i)check(std::bit_cast<std::uint32_t>(f.floats[port][2*i])==std::bit_cast<std::uint32_t>(expected[i].tempo) &&
        std::bit_cast<std::uint32_t>(f.floats[port][2*i+1])==std::bit_cast<std::uint32_t>(expected[i].strength),"domain control retains candidate bits and raw strengths");
}
void histogram_domain_expected(const HistogramDomainCase& f,std::size_t rows,bool crf) {
    dsp_kernels::TempoAnalysisSequenceConfig c;c.histogram.frame_rate=60;c.histogram.history_seconds=2;c.interpolate=false;
    if(crf){
        dsp_kernels::CrfBeatSequenceConfig config;config.tempo=c;dsp_kernels::PreparedCrfBeatSequence reference;
        check(reference.prepare(600,config) && reference.process(std::span(f.values).first(rows)),"CRF nonnegative control succeeds");
        domain_float_port(f,0,reference.events());domain_index_port(f,1,reference.positions());domain_index_port(f,2,reference.trial_intervals());
        domain_float_port(f,3,reference.normalized_scores());domain_candidates(f,4,reference.tempo_candidates());return;
    }
    dsp_kernels::PreparedTempoAnalysisSequence reference;check(reference.prepare(600,c) && reference.process(std::span(f.values).first(rows)),"signed finite TempoAnalysis control succeeds");
    domain_candidates(f,0,reference.candidates());domain_float_port(f,1,reference.raw_histogram());domain_float_port(f,2,reference.histogram_coordinates());domain_float_port(f,3,reference.smoothed_histogram());
}
void histogram_domain_case(bool crf,double minimum,std::size_t rows,float quantity) {
    HistogramDomainCase f(crf,minimum);if(rows)f.values[rows-1]=quantity;const auto status=f.run(rows);
    if(rows && (!std::isfinite(quantity) || (crf && quantity<0))){
        check(status==Status::invalid_argument,"CRF validates nonnegative domain before warmup while analysis rejects nonfinite input");
        for(std::size_t k=0;k<f.ports;++k)check(f.outputs[k].status!=Status::ok,"invalid histogram evidence never publishes available no_result");return;
    }
    check(status==Status::ok,"valid branch-specific domain remains accepted at every context setting");
    for(std::size_t k=0;k<f.ports;++k)
        check(f.outputs[k].status==Status::ok,"all CRF/analysis ports publish for valid evidence");
    if(double(rows)<std::ceil(minimum*60)){for(std::size_t k=0;k<f.ports;++k)check(!f.outputs[k].value.actual[0],"valid requested warmup is empty on every port");return;}
    histogram_domain_expected(f,rows,crf);
}
void histogram_domains() {
    const std::array<float,7> quantities{0.f,-0.f,1.f,-1.f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
    for(const bool crf:{false,true})for(const double minimum:{0.,.25,1.})for(const auto rows:{0u,1u,14u,15u,120u})
        for(const auto quantity:quantities)histogram_domain_case(crf,minimum,rows,quantity);
    std::puts("PASS CRF nonnegative and TempoAnalysis signed-finite domains: context/actual-row crossproduct, all diagnostics/raw bits/status, allocations");
}

bool fixed_interval(void* context,std::span<const float>,std::size_t& interval) noexcept {
    interval=*static_cast<const std::size_t*>(context);return true;
}
void tracking_availability_controls() {
    for(const bool local:{false,true}){
        TrackingCase zero(local);for(const auto count:{0u,1u,13u,120u}){check(zero.run(count)==Status::ok,"valid zero-minimum silence is no_result");zero.empty();}
        zero.positive(local);std::fill(zero.values.begin(),zero.values.end(),0);check(zero.run(120)==Status::ok,"silence replaces positive diagnostics");zero.empty();
        check(zero.run(120,false)==Status::unavailable && zero.outputs[0].status!=Status::ok,"unavailable remains distinct from no_result");
        zero.values[0]=-1;check(zero.run(120)==Status::invalid_argument,"negative evidence is not swallowed as silence");
        zero.values[0]=std::numeric_limits<float>::quiet_NaN();check(zero.run(120)==Status::invalid_argument,"nonfinite evidence remains an error");
        TrackingCase minimum(local,.25);minimum.values[0]=1;check(minimum.run(1)==Status::ok,"positive explicit warmup remains no_result");minimum.empty();
        TrackingCase padded(local,0,.4f);padded.positive(local,.4f);
    }
    dsp_kernels::BeatTrackingSequenceConfig c;c.variable_tempo=false;c.histogram.frame_rate=60;
    dsp_kernels::PreparedBeatTrackingSequence kernel;check(kernel.prepare(120,c),"prepare Fixed period controls");std::array<float,120> values{};values[0]=1;
    std::size_t interval=30;check(kernel.process(values,{&interval,fixed_interval}) && !kernel.events().empty(),"valid supported explicit period");
    check(kernel.process(std::span(values).first(1),{&interval,fixed_interval}) && kernel.events().empty() && kernel.positions().empty(),"unsupported Fixed search clears earlier events and positions");
    interval=13;check(kernel.process(std::span(values).first(13),{&interval,fixed_interval}) && !kernel.events().empty(),"supported Fixed override below the histogram minimum is retained");
    for(const auto invalid:std::array<std::size_t,3>{0,91,SIZE_MAX}){interval=invalid;check(!kernel.process(std::span(values).first(1),{&interval,fixed_interval}),"invalid explicit periods remain errors");}
    check(!kernel.process(values,{nullptr,[](void*,std::span<const float>,std::size_t&) noexcept {return false;}}),"failed estimator remains an error");
    c.histogram.minimum_bpm=300;c.histogram.maximum_bpm=250;check(!kernel.prepare(120,c),"invalid tempo bounds remain errors");
}
struct ZeroContextRun {
    rhythm_frontend::Profile geometry;NumericProcessingGraph graph;GraphExecutor executor;NumericContract input;Seen seen;
    std::array<float,4096> samples{};FrameStamp snapshot_stamp;std::int64_t position=0,signal_origin=0;std::uint64_t sequence=0,epoch=1;bool require_empty=true;
    std::array<std::array<std::size_t,3>,2> rows{},publications{};
    explicit ZeroContextRun(rhythm_frontend::Profile p):geometry(p),graph(madmom_unified::make(p,zero_context_config(),36000).finish()),executor(profile()) {
        input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());seen.geometry=p;seen.frame_rate=double(p.sample_rate)/p.hop_samples;apply();
        check(std::count_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.kind=="RealFourier";})==1,"zero context preserves one shared PCM FFT");
    }
    void apply() {
        const auto p=profile();graph_core::PreparedExecution prepared;
        check(executor.prepare_numeric(graph,{p.admission,p.resources},prepared)==Status::ok && executor.apply(std::move(prepared))==Status::ok,"actual compatible Apply accepts valid zero minimum");
    }
    void observe(const NumericPortFrameView& event) {
        seen.observe(event);if(event.direction!=PortDirection::Output)return;
        if(event.identity.node==20021 && !event.identity.port)snapshot_stamp=event.frame.stamp;
        if(event.identity.node<20023 || event.identity.node>20024)return;
        const auto& stamp=event.frame.stamp;const auto& view=std::get<NumericView>(event.frame.payload);
        check(event.status==Status::ok && stamp.available && stamp.sequence==snapshot_stamp.sequence && stamp.source_sequence==snapshot_stamp.source_sequence &&
            stamp.epoch==snapshot_stamp.epoch && stamp.producer_epoch==epoch && stamp.generation==snapshot_stamp.generation && stamp.graph_revision==snapshot_stamp.graph_revision && !stamp.has_sample_interval,"every Fixed/Local diagnostic has current snapshot provenance and successful availability");
        const auto branch=std::size_t(event.identity.node-20023),port=std::size_t(event.identity.port);check(port<3,"all tracking diagnostic ports declared");
        rows[branch][port]=view.actual[0];++publications[branch][port];if(require_empty)check(!view.actual[0],"true silence publishes empty events, positions and histogram");
    }
    static void output(void* user,const NumericPortFrameView& event){static_cast<ZeroContextRun*>(user)->observe(event);}
    void feed(std::size_t count,std::size_t packet,bool silence) {
        while(count){const auto take=std::min(count,packet);for(std::size_t i=0;i<take;++i)samples[i]=sample(std::size_t(position-signal_origin)+i,36000,silence);
            FrameStamp stamp;stamp.sequence=++sequence;stamp.epoch=stamp.producer_epoch=epoch;stamp.generation=17;stamp.graph_revision=23;stamp.timestamp_ticks=stamp.sample_begin=position;stamp.sample_count=take;stamp.has_sample_interval=true;
            const PlaneLayout plane{0,{4,0}};const NumericView view{&input,std::as_bytes(std::span(samples)),{&plane,1},{take,1}};seen.available=double(position+std::int64_t(take))/36000;
            const auto before=allocations;check(executor.process_numeric_ports(1,{stamp,view},{},{output,nullptr,nullptr,this})==Status::ok,"valid zero-warmup public composition processes every real PCM block");
            check(allocations==before,"zero-warmup processing uses prepared C++ resources");position+=std::int64_t(take);count-=take;
        }
    }
    void empty() const {for(const auto& branch:rows)for(const auto count:branch)check(!count,"current silent tracking diagnostics are empty");}
};
void zero_context_pair(rhythm_frontend::Profile p) {
    ZeroContextRun a(p),b(p);a.feed(4095,97,true);b.feed(4095,4096,true);check(!a.seen.odf_count && !b.seen.odf_count,"no synthetic short EOF frame");
    a.feed(1,97,true);b.feed(1,4096,true);check(a.seen.snapshots==1 && b.seen.snapshots==1,"first complete silent window is successful no_result");
    a.feed(72000-4096,97,true);b.feed(72000-4096,4096,true);compare(a.seen,b.seen);a.apply();b.apply();a.require_empty=b.require_empty=false;
    a.feed(72000,97,false);b.feed(72000,4096,false);compare(a.seen,b.seen);check(a.rows[0][0] && a.rows[1][0],"zero-warmup silence recovers real Fixed/Local beats");a.apply();b.apply();
    a.feed(108000,97,true);b.feed(108000,4096,true);compare(a.seen,b.seen);a.empty();b.empty();
    a.feed(36000,97,false);b.feed(36000,4096,false);compare(a.seen,b.seen);check(a.rows[0][0] && a.rows[1][0],"available no_result recovers without losing positive evidence");
    const auto before=a.seen.snapshots;a.epoch=b.epoch=2;a.position=b.position=0;a.require_empty=b.require_empty=true;
    a.feed(4096,97,true);b.feed(4096,4096,true);compare(a.seen,b.seen);check(a.seen.origins[before]==0 && a.seen.extents[before]==1,"epoch reset publishes only the new silent row with origin zero");
    for(const auto& ports:a.publications)check(ports[0]==a.seen.snapshots && ports[1]==ports[0] && ports[2]==ports[0],"all tracking diagnostics publish at shared cadence");
    ZeroContextRun short_tone(p);short_tone.feed(4096,97,true);short_tone.signal_origin=4096;short_tone.require_empty=false;short_tone.feed(12*p.hop_samples,97,false);
    check(std::any_of(short_tone.seen.odf.begin(),short_tone.seen.odf.begin()+std::ptrdiff_t(short_tone.seen.odf_count),[](float value){return value>0;}) && !short_tone.rows[0][0],"short nonzero Fixed evidence is successful insufficient search context");
    std::printf("zero context hop%u: first-window/cadence, warm silence/recovery, compatible Apply, epoch, short-positive,97/4096 PASS\n",unsigned(p.hop_samples));
}
void zero_context_clone() {
    Fixture f({},zero_context_config());stream(f,72000,97,true);auto cloned=std::make_unique<RuntimeContext>(*f.context);
    const auto saved=f.seen;const auto position=f.position;const auto sequence=f.sequence;stream(f,36000,97);const auto expected=f.seen;
    f.context.swap(cloned);f.seen=saved;f.position=position;f.sequence=sequence;stream(f,36000,4096);compare(expected,f.seen);
}
void zero_context() {
    tracking_availability_controls();zero_context_pair({});rhythm_frontend::Profile p;p.hop_samples=601;zero_context_pair(p);zero_context_clone();
}

void availability_scenarios(std::string_view selected) {
    if(selected=="all" || selected=="unavailable")unavailable_transitions();
    if(selected=="all" || selected=="admission")profile_admission();
    if(selected=="all" || selected=="reuse")shared_history_rollover();
    if(selected=="all" || selected=="zero-context")zero_context();
    if(selected=="all" || selected=="tracking-domain"){tracking_domain();histogram_domains();}
    if(selected=="tracking-domain")tracking_availability_controls();
}

void boundaries() {
    Fixture f;stream(f,4095,97);check(!f.seen.odf_count && !f.seen.snapshots,"short startup EOF has no invented results");
    stream(f,1);check(f.seen.snapshots==1 && f.seen.short_results==5,"supported short context yields available empty no_result");
    const auto before=f.seen.odf_count;f.position=36000;stream(f,36000,4096,true);
    check(f.seen.odf_count>before,"gap restarts full windows");
    f.epoch=2;f.position=0;const auto previous=f.seen.snapshots;stream(f,36000,4096,true);
    check(f.seen.snapshots>previous && f.seen.epoch==2,"producer epoch restarts snapshot pipeline");
    check(f.seen.origins[previous]==0 && f.seen.extents[previous]==1,"epoch discards every old history row");
    for(const auto count:f.seen.beat_count)check(count==0,"silence does not produce fabricated beat paths");
    for(const auto& node:f.graph.nodes){const auto stats=f.plan->node_stats(node.id,*f.context);check(!stats || !stats->errors,"gap epoch silence without runtime errors");}
}
void resampled_and_resources() {
    madmom_unified::Config c;c.history_seconds=2;Fixture a({},c,48000),b({},c,48000);
    stream(a,48000*2,113);stream(b,48000*2);compare(a.seen,b.seen);
    auto p=profile();p.resources.maximum.scratch_bytes=1;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(a.graph,p,plan,context)!=Status::ok && !plan && !context,"bounded resources reject atomically");
}
}
void* operator new(std::size_t bytes) {++allocations;if(auto* p=std::malloc(bytes?bytes:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t bytes) {return ::operator new(bytes);}
void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}
int main(int argc,char** argv) {
    const std::string_view selected=argc>1?argv[1]:"all";
    constexpr std::array<std::string_view,13> cases{"all","configuration","phase","default","alternate","boundaries","resampled","fractional","unavailable","admission","reuse","zero-context","tracking-domain"};
    check(std::find(cases.begin(),cases.end(),selected)!=cases.end(),"known test scenario");
    if(selected=="all" || selected=="configuration")configuration();
    if(selected=="all" || selected=="phase")phase_convention();
    if(selected=="all" || selected=="default")partition_and_quality();
    if(selected=="all" || selected=="alternate")alternate_profile();
    if(selected=="all" || selected=="boundaries")boundaries();
    if(selected=="all" || selected=="resampled")resampled_and_resources();
    if(selected=="all" || selected=="fractional")fractional_clock();
    availability_scenarios(selected);
    std::printf("PASS madmom unified scenario: %.*s\n",int(selected.size()),selected.data());
}
