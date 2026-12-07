// SPDX-License-Identifier: AGPL-3.0-or-later
#include "aubio_btrack_adapted_fixture.h"
#include <rhythm_reference_ports/onset_descriptor.h>
#include <rhythm_reference_ports/context_beat_sequence.h>
#include <rhythm_reference_ports/predictive_beat_tracker.h>
#include <dsp_kernels/prepared_resampler.h>
#include <dsp_kernels/correlation.h>
#include <dsp_kernels/spectral_autocorrelation.h>
#include <numbers>
#include <numeric>
#include <new>
#include <limits>
#include <stdexcept>
#include <malloc.h>

namespace {
using namespace adapted_test;namespace r=rhythm_reference_ports;
float term(unsigned method,std::size_t k,float m,float old,float phase,float previous,float older) {
    const auto difference=m-old;const double deviation=double(phase)-2.*previous+older;
    if(method==2)return std::abs(difference);
    if(method==3)return std::max(0.f,difference);
    if(method==4)return m>.1f?float(std::abs(std::remainder(deviation,2.*std::numbers::pi))):0;
    if(method==5 || method==6)return method==6 && difference<=0?0:float(std::sqrt(std::max(0.,double(m)*m+double(old)*old-2.*m*old*std::cos(deviation))));
    if(method==7)return float(k+1)*m;
    return float(k+1)*(method==9?std::max(0.f,difference):std::abs(difference));
}
void descriptor_oracles() {
    constexpr std::size_t n=64,bins=n/2+1;
    std::array<float,bins> magnitude{},old{},phase{},previous{},older{};
    std::array<dsp_kernels::PreparedSpectralDescriptor,8> kernels;
    for(unsigned method=2;method<10;++method){
        r::PredictiveOnsetParameters c;check(r::predictive_onset_parameters(r::PredictiveOnsetMethod(method),n,c),"ten-method recipe");
        check(kernels[method-2].prepare(bins,c.spectral),"full-positive spectrum recipe");
    }
    for(unsigned frame=0;frame<5;++frame){
        for(std::size_t k=0;k<bins;++k){magnitude[k]=float((k*13+frame*7)%29)/20.f;phase[k]=k && k!=n/2?float(std::sin(.3*k+.7*frame)*3.):0;}
        for(unsigned method=2;method<10;++method){
            double expected=0;
            for(std::size_t k=0;k<n;++k){const auto index=k<=n/2?k:n-k;const float sign=k<=n/2?1.f:-1.f;
                expected+=term(method,k,magnitude[index],old[index],sign*phase[index],sign*previous[index],sign*older[index]);}
            float actual=0;check(kernels[method-2].process_polar(magnitude,phase,actual),"all spectral ODFs evaluate");
            check(std::abs(double(actual)-expected)<2e-4*std::max(1.,std::abs(expected)),"independent full-negative-spectrum symmetry oracle");
        }
        old=magnitude;older=previous;previous=phase;
    }
    r::PreparedOnsetDescriptor energy,hfc,alias,flux;
    check(energy.prepare(bins,r::OnsetRecipe::Energy) && hfc.prepare(bins,r::OnsetRecipe::FrequencyContent) &&
        alias.prepare(bins,r::OnsetRecipe::OldDefault) && flux.prepare(bins,r::OnsetRecipe::SpectralFlux),"aubio descriptor recipes");
    float e=0,h=0,a=0,f=0;double expected_e=0,expected_h=0,expected_f=0;
    for(std::size_t k=0;k<bins;++k){expected_e+=double(magnitude[k])*magnitude[k];expected_h+=(k+1)*magnitude[k];expected_f+=magnitude[k];}
    check(energy.process(magnitude,{},e) && hfc.process(magnitude,{},h) && alias.process(magnitude,{},a) && flux.process(magnitude,{},f),"aubio values-only methods");
    check(std::abs(e-expected_e)<1e-4 && std::abs(h-expected_h)<1e-3 && a==h && std::abs(f-expected_f)<1e-4,"independent aubio energy/HFC/flux oracle and old-default alias");
}
void all_modes() {
    for(unsigned mode=0;mode<10;++mode){
        Fixture a(mode,mode),b(mode,mode);stream(a,36000*2,97);stream(b,36000*2,4096);
        check(a.seen.frames>100 && a.seen.frames==b.seen.frames,"all9 recipes+alias and10ODF modes produce frames");
        check(a.seen.onsets==b.seen.onsets && a.seen.decisions==b.seen.decisions,"partition counts");
        for(std::size_t i=0;i<a.seen.onsets;++i)check(a.seen.onset_hash[i]==b.seen.onset_hash[i],"ODF prefix and97vs4096 invariance");
        for(std::size_t i=0;i<a.seen.aubio_frames;++i)check(a.seen.aubio_hash[i]==b.seen.aubio_hash[i],"aubio9+alias prefix and97vs4096 invariance");
        for(std::size_t i=0;i<a.seen.decisions;++i)check(a.seen.tracker_hash[i]==b.seen.tracker_hash[i],"tracker prefix and partition invariance");
        for(std::size_t i=0;i<a.seen.frames;++i){check(a.seen.event_hash[i]==b.seen.event_hash[i],"events/tatum/phase decisions partition invariant");
            check(a.seen.stamps[i].sample_begin==b.seen.stamps[i].sample_begin,"observation times partition invariant");}
        a.cadence();b.cadence();
    }
}
void boundaries() {
    for(unsigned mode=0;mode<10;++mode){
        Fixture f(mode,mode);stream(f,4095,97);check(!f.seen.frames && !f.seen.onsets,"short input/EOF has no result");
        stream(f,36000,4096);const auto warm=f.seen.frames;
        f.position=200000;std::array<float,4096> zero{};f.feed(zero,true);
        check(f.seen.frames==warm+1 && f.seen.stamps[warm].sample_begin==200000 && f.seen.stamps[warm].discontinuity,"gap drops prefix and resets origin");
        check(f.seen.onset_hash[warm]==0 && f.seen.last_confidence==0,"available silence distinct from unavailable prefix");
        const auto before=f.seen.frames;f.epoch=f.producer_epoch=2;f.position=0;f.feed(zero);
        check(f.seen.frames==before+1 && f.seen.stamps[before].epoch==2 && f.seen.stamps[before].discontinuity,"epoch resets family histories");
        check(f.seen.onset_hash[before]==f.seen.onset_hash[warm],"no old descriptor state after epoch");
        stream(f,36000*2,4096,true);check(f.seen.last_confidence==0,"context silence raw confidence remains zero");
        check(!f.seen.context_ready,"silence/startup diagnostics remain explicit no_result");
    }
}
void standalone_prefixes() {
    Fixture combined;stream(combined,72000,4096);
    Fixture aubio(aubio_adapted::make({}, {},36000).finish()),btrack(btrack_adapted::make({}, {},36000).finish());
    stream(aubio,36000,97);stream(btrack,36000,97);
    check(aubio.seen.frames==btrack.seen.frames && aubio.seen.frames<combined.seen.frames,"standalone graphs stop at an actual earlier prefix");
    for(std::size_t i=0;i<aubio.seen.frames;++i){
        check(aubio.seen.aubio_hash[i]==combined.seen.aubio_hash[i],"standalone aubio prefix ignores later PCM and sibling branches");
        check(btrack.seen.onset_hash[i]==combined.seen.onset_hash[i] && btrack.seen.tracker_hash[i]==combined.seen.tracker_hash[i],"standalone BTrack prefix ignores later PCM and sibling branches");
    }
    for(const auto* f:{&aubio,&btrack}){
        const auto fft=f->plan->node_stats(10007,*f->context);
        check(fft && fft->calls==f->seen.frames && !fft->errors,"each standalone graph runs one PCM FFT per frame");
    }
}
void legacy_point_metadata() {
    Fixture f(1,6,{},36000,false);stream(f,4096,4096);
    check(f.seen.aubio_frames==1 && f.seen.onsets==1,"legacy absent flag retains point stamps, adapted BTrack keeps extent");
}
void partition_profile(rhythm_frontend::Profile p) {
    Fixture a(2,6,p,48000),b(2,6,p,48000);stream(a,48000*3,97);stream(b,48000*3,4096);
    check(a.seen.frames==b.seen.frames && a.seen.frames>160,"configurable profile with Speex source48000");
    for(std::size_t i=0;i<a.seen.onsets;++i)check(a.seen.onset_hash[i]==b.seen.onset_hash[i],"alternate profile partition invariance");
    for(std::size_t i=1;i<a.seen.frames;++i){
        check(a.seen.stamps[i].sample_begin-a.seen.stamps[i-1].sample_begin==p.hop_samples,"profile hop is exact in PCM clock");
        check(a.seen.event_hash[i]==b.seen.event_hash[i],"fractional frame rate does not change partition/event decisions");
    }
    a.cadence();b.cadence();
}
void alternate_profile() {
    rhythm_frontend::Profile p;p.sample_rate=32000;p.fft_size=2048;p.hop_samples=400;p.grid_refresh_seconds=.3;partition_profile(p);
    p={};p.hop_samples=601;partition_profile(p);
}
struct ContextInputRows {
    std::array<float,480> history{},weights{},reversed{},acf{};
    std::size_t frames=0,refresh=0;
    explicit ContextInputRows(r::ContextBeatTrackerConfig config):refresh(config.refresh_frames) {
        check(r::context_detection_weights(config,weights),"explicit context recency weights");
    }
    void append(float sample) {
        std::rotate(history.begin(),history.begin()+1,history.end());
        history.back()=sample;
        if(++frames%refresh)return;
        for(std::size_t i=0;i<history.size();++i)reversed[history.size()-1-i]=history[i]*weights[i];
        check(dsp_kernels::linear_autocorrelation(history,acf,dsp_kernels::CorrelationNormalization::Unbiased),"explicit context ACF");
    }
};
void resource_limits() {
    auto b=btrack_adapted::make();const auto graph=b.finish();auto p=profile();p.admission.max_nodes=5;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph,p,plan,context)==Status::exhausted && !plan && !context,"atomic bounded admission rejection");
    check(std::count_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.kind=="RealFourier";})==1,"standalone one PCM FFT");
    r::ContextBeatSequenceConfig c;c.hop_samples=600;c.tracker={480,60,120,2.718f,18,12};
    r::PreparedContextBeatSequence sequence;check(sequence.prepare(c) && sequence.tracker().step()==12,"aubio explicit0.2s cadence independent of8s context");
    r::ContextBeatFrame beat;std::size_t count=0;ContextInputRows rows(c.tracker);
    for(std::size_t i=0;i<1200;++i){
        rows.append(i%30==0?1.f:0.f);
        check(sequence.process(rows.reversed,rows.acf,false,beat),"known120BPM context");
        count+=beat.scheduled;
    }
    std::fprintf(stderr,"context evidence count=%zu BPM=%.8g period=%.8g\n",count,double(beat.bpm),double(beat.period_samples));
    check(count>15 && beat.bpm>110 && beat.bpm<130,"context periods and schedules follow60Hz clock");
}
void known_pcm_rhythm() {
    Fixture f;stream(f,36000*20,4096);f.cadence();
    check(f.seen.schedules>20 && f.seen.schedules<50,"known2Hz PCM onset event count");
    check(f.seen.tatums>30,"context tatum subdivisions available");
    check(f.seen.context_ready,"full observed context publishes explicit ready");
    check(f.seen.last_bpm>110 && f.seen.last_bpm<130,"BTrack PCM rhythm120BPM");
    check(f.seen.last_aubio_bpm>110 && f.seen.last_aubio_bpm<130,"aubio PCM context rhythm120BPM");
    const auto onsets=f.seen.schedules;stream(f,36000*9,4096,true);
    check(!f.seen.context_ready && f.seen.last_confidence==0,"long silence expires current context evidence without confirming scheduled beats");
    check(f.seen.schedules==onsets,"scheduled predictions never become confirmed onsets on silence");
}
void long_context_configuration() {
    aubio_adapted::Config a;a.context_seconds=20;a.history_seconds=20;
    auto graph=aubio_adapted::make({},a,36000).finish();
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph,profile(),plan,context)==Status::ok,"aubio20s context/history independent of compact512");
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==12009;});
    check(std::get<NumericContract>(node->outputs[9].contract.view()).shape.extents[0].maximum==1200,"actual1200-row context contract");
    btrack_adapted::Config b;b.context_seconds=20;
    graph=btrack_adapted::make({},b,36000).finish();
    check(PreparedGraph::prepare_numeric(graph,profile(),plan,context)==Status::ok,"BTrack20s context explicit slower ODF grid");
}
bool prepares_btrack_geometry(const btrack_adapted::Config& config,std::uint32_t history) {
    check(rhythm_frontend::frames_for_seconds(config.context_seconds,{})==history,"geometry test has exact ODF history length");
    try {
        const auto graph=btrack_adapted::make({},config,36000).finish();
        std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
        const auto status=PreparedGraph::prepare_numeric(graph,profile(),plan,context);
        check(status==Status::ok && plan && context,"admitted BTrack geometry prepares the real graph");
        return true;
    } catch (const std::invalid_argument& error) {
        check(std::string_view(error.what())=="Adapted rhythm stage: AdaptedBTrackOnset",
            "unsupported tempo geometry is refused by the standard BTrack builder");
        return false;
    }
}
void btrack_tempo_geometry() {
    struct Case {double seconds;std::uint32_t history;float minimum,maximum,preferred;bool supported;const char* description;};
    constexpr Case cases[]{
        {2,120,120,240,132,false,"comb period 128"},
        {2,120,121,242,132,true,"comb period 127"},
        {20,1200,80,513,120,false,"comb period 1"},
        {20,1200,80,512,120,true,"comb period 2"},
        {1.06,64,240,9000,240,false,"source period 0"},
        {1.06,64,240,7200,240,true,"source period 1"},
    };
    bool matched=true;
    for(const auto& item:cases){
        btrack_adapted::Config config;
        config.context_seconds=item.seconds;
        config.minimum_bpm=item.minimum;config.maximum_bpm=item.maximum;config.preferred_bpm=item.preferred;
        const bool prepared=prepares_btrack_geometry(config,item.history);
        if(prepared!=item.supported){
            std::fprintf(stderr,"%s: prepared=%d expected=%d\n",item.description,int(prepared),int(item.supported));
            matched=false;
        }
    }
    check(matched,"BTrack admits exactly the supported comb and source-period endpoints");
    r::PreparedCombTempoTransition endpoint;
    std::array<float,41> evidence{};evidence.back()=1;
    float period=0;
    check(endpoint.prepare({60,480,240,7200,240}) && endpoint.advance_observations(evidence,period) &&
        period==1 && endpoint.bpm()==3600,"the upper supported tempo state yields one real source frame");
}
void warm_tempo_controls() {
    ControlOperation f;f.fixed=1;
    check(f.process()==Status::ok && f.next_prediction()==14,"first explicit120BPM seeds predictor even at preferred tempo");
    check(f.process()==Status::ok && f.next_prediction()==13,"unchanged held tempo does not reseed predictor");
    f.bpm=100;check(f.process()==Status::ok && f.next_prediction()==17,"warm tempo100 uses60Hz period36");
    f.fixed=0;check(f.process()==Status::ok && f.next_prediction()==16,"release tempo preserves prediction clock");
    f.fixed=2;check(f.process()==Status::invalid_argument,"invalid fix mode is an error");
    for(const auto& output:f.outputs)check(output.status==Status::unavailable,"failed operation cannot publish stale outputs");
    f.fixed=0;f.bpm=120;check(f.process(true)==Status::ok && f.next_prediction()==14,"explicit reset clears previous control state");
    check(f.process(false,false)==Status::ok && f.next_prediction()==0,"disabled operation publishes typed zeros");
    check(f.process()==Status::ok && f.next_prediction()==13,"disabled operation retains clock without advancing state");
    const auto before=allocations;NumericOperationControl eof;eof.event=NumericOperationEvent::EndOfStream;
    check(f.processor->process({},f.outputs,eof)==Status::ok && allocations==before,"EOF without PCM never invents an event");
    for(const auto& output:f.outputs)check(output.status==Status::unavailable,"EOF has no new prediction result");
}
NumericProcessingGraph held_evidence_graph(bool receipt) {
    btrack_adapted::Config settings;
    settings.tempo_update_receipt=receipt;
    const auto source=btrack_adapted::make({},settings,36000).finish();
    const auto node=std::find_if(source.nodes.begin(),source.nodes.end(),[](const auto& n){return n.id==13005;});
    check(node!=source.nodes.end(),"adapted decision exists");
    NumericProcessingGraph graph;graph.graph_id="btrack-held-evidence";graph.execution_interval=source.execution_interval;
    for(std::size_t i=0;i<node->inputs.size();++i){
        const NodeId id=NodeId(i+1);
        ConfiguredProcessingNode input;input.id=id;input.kind="NetworkInput";
        input.outputs={{0,PortDirection::Output,node->inputs[i].contract}};
        graph.nodes.push_back(std::move(input));graph.edges.push_back({id,node->id,0,node->inputs[i].id});
    }
    graph.nodes.push_back(*node);
    return graph;
}
struct HeldEvidenceRuntime {
    NumericProcessingGraph graph;
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> state;
    std::array<float,41> evidence{};
    std::size_t tempo_publications=0;
    float last_bpm=0;
    Status tempo_status=Status::unavailable;
    bool tempo_available=false;
    std::int64_t tempo_tick=0;
    std::uint64_t tempo_producer_epoch=0;
    bool beat_due=false,context_ready=false;
    std::int64_t beat_tick=0;
    float period=0;
    std::array<float,41> tempo_state{};
    std::uint64_t sequence=0,epoch=1;
    std::size_t estimator_updates=0;
    std::int64_t comb_tick=0;
    float updated_bpm=0;

    explicit HeldEvidenceRuntime(bool receipt=false):graph(held_evidence_graph(receipt)) {
        check(PreparedGraph::prepare_numeric(graph,profile(),plan,state)==Status::ok,"prepare real held-evidence graph");
        evidence[40]=1;
    }
    static void receive(void* context,const NumericPortFrameView& frame) {
        if(frame.identity.node!=13005 || frame.direction!=PortDirection::Output)return;
        auto& self=*static_cast<HeldEvidenceRuntime*>(context);
        if(frame.identity.port!=1){self.receive_prediction(frame);return;}
        self.tempo_status=frame.status;
        self.tempo_available=frame.frame.stamp.available;
        self.tempo_tick=frame.frame.stamp.timestamp_ticks;
        self.tempo_producer_epoch=frame.frame.stamp.producer_epoch;
        if(frame.status!=Status::ok || !self.tempo_available)return;
        self.last_bpm=number(std::get<NumericView>(frame.frame.payload));
        ++self.tempo_publications;
    }
    void receive_prediction(const NumericPortFrameView& frame) {
        if(frame.status!=Status::ok || !frame.frame.stamp.available)return;
        const auto& data=std::get<NumericView>(frame.frame.payload);
        switch(frame.identity.port){
        case 0:beat_due=number(data)>0;beat_tick=frame.frame.stamp.timestamp_ticks;break;
        case 2:period=number(data);break;
        case 7:for(std::size_t i=0;i<tempo_state.size();++i)tempo_state[i]=number(data,i);break;
        case 8:context_ready=integer_bits<std::uint8_t>(data)==1;break;
        case 9:++estimator_updates;comb_tick=frame.frame.stamp.timestamp_ticks;updated_bpm=number(data);break;
        default:break;
        }
    }
    Status push(NodeId source,std::span<const float> samples,std::int64_t tick,bool discontinuity=false) {
        const auto contract=std::get<NumericContract>(graph.nodes[std::size_t(source-1)].outputs.front().contract.view());
        const PlaneLayout plane{0,{sizeof(float),0}};
        FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.epoch=stamp.producer_epoch=epoch;
        stamp.timestamp_ticks=stamp.sample_begin=tick;stamp.sample_count=4096;stamp.has_sample_interval=true;stamp.discontinuity=discontinuity;
        const NumericView view{&contract,std::as_bytes(samples),{&plane,1},{samples.size(),1}};
        const auto before=allocations;
        const auto status=plan->process_numeric_ports(source,{stamp,view},*state,{}, {receive,nullptr,nullptr,this});
        check(allocations==before,"held-evidence runtime uses prepared storage");
        return status;
    }
    Status onset(std::int64_t tick,bool discontinuity=false) {
        const float value=1;
        return push(1,{&value,1},tick,discontinuity);
    }
};
void held_snapshot_reset() {
    HeldEvidenceRuntime f;
    // A fresh graph marks each ingress's first delivery as a discontinuity.
    check(f.onset(0)==Status::ok && f.tempo_publications==1 && f.last_bpm==120,
        "establish the onset session at the preferred tempo");
    check(f.push(2,f.evidence,1200)==Status::ok && f.tempo_publications==1,
        "held evidence alone does not trigger the predictor");
    check(f.onset(600)==Status::incompatible_contract,"reject future evidence in the established session");
    check(f.tempo_publications==1 && f.tempo_status==Status::incompatible_contract && !f.tempo_available && f.tempo_tick==600,
        "future evidence emits an unavailable marker on the rejected onset");
    check(f.push(2,f.evidence,1200)==Status::ok,"re-latch evidence after the predictor resets");
    check(f.onset(1200)==Status::ok && f.tempo_publications==2 && f.tempo_tick==1200,
        "a current observation resumes prediction on its own frame");
    const auto before_reset=f.tempo_publications;
    ++f.epoch;
    check(f.onset(0,true)==Status::ok,"new provenance resets the prediction clock");
    for(std::int64_t i=1;i<=60;++i)check(f.onset(i*600)==Status::ok,"expired evidence cannot re-enter a fresh epoch");
    check(f.tempo_publications==before_reset+61 && f.tempo_status==Status::ok && f.tempo_available &&
        f.tempo_tick==60*600 && f.tempo_producer_epoch==f.epoch && f.last_bpm==120,
        "each new-epoch frame produces current tempo without reusing expired160BPM evidence");
    check(f.push(2,f.evidence,61*600)==Status::ok,"fresh same-session held observation");
    for(std::int64_t i=61;i<=120;++i)check(f.onset(i*600)==Status::ok,"fresh evidence remains available across held input frames");
    check(f.tempo_publications==before_reset+121 && f.tempo_tick==120*600 && f.last_bpm>150,
        "fresh160BPM observation drives current predictions across its held interval");
}
void advance_to_beat(HeldEvidenceRuntime& f,std::int64_t& index) {
    for(unsigned i=0;i<180;++i){
        const auto tick=(index++)*600;
        const auto publications=f.tempo_publications;
        check(f.onset(tick)==Status::ok && f.tempo_publications==publications+1 &&
            f.tempo_tick==tick && f.beat_tick==tick && f.tempo_producer_epoch==f.epoch,
            "each onset publishes one current prediction at its original tick");
        if(f.beat_due)return;
    }
    check(false,"real predictor must reach a due beat");
}
void empty_comb_preserves_tempo() {
    HeldEvidenceRuntime f(true);
    check(f.onset(0)==Status::ok,"start the decision epoch");
    f.evidence.fill(0);
    f.evidence[22]=1;
    check(f.push(2,f.evidence,600)==Status::ok,"admit current tempo evidence");
    for(std::int64_t i=1;i<360;++i)check(f.onset(i*600)==Status::ok,"warm real onset history");
    check(f.context_ready && f.period==29 && f.last_bpm==3600.f/29 && f.tempo_state[22]==1,
        "nonzero evidence establishes a non-seed state before the zero vector");
    check(f.estimator_updates==1 && f.comb_tick==600 && f.updated_bpm==f.last_bpm,
        "true estimator update publishes one p1-equivalent receipt with its original held comb tick");
    const auto prior=f.tempo_state;
    std::int64_t index=360;
    f.evidence.fill(0);
    f.evidence[1]=-0.f;
    check(f.push(2,f.evidence,index*600)==Status::ok,"admit the available, exact-zero comb");
    advance_to_beat(f,index);
    check(f.context_ready && f.period==29 && f.last_bpm==3600.f/29 && f.tempo_state==prior,
        "a due beat with zero evidence preserves the last period and tempo probabilities");
    check(f.estimator_updates==1,"held, repeated, and zero observations never renew the sparse receipt");
    f.evidence[20]=1;
    const auto new_comb_tick=index*600;
    check(f.push(2,f.evidence,new_comb_tick)==Status::ok,"admit a new nonzero observation in the same epoch");
    advance_to_beat(f,index);
    check(f.context_ready && f.period==30 && f.last_bpm==120 && f.tempo_state[20]==1,
        "the next due beat can update from later real evidence in the same epoch");
    check(f.estimator_updates==2 && f.comb_tick==new_comb_tick && f.updated_bpm==f.last_bpm,
        "new nonzero comb may publish the old numeric prior value with genuine distinct provenance");
}
void empty_compact_history(const DataFrameView& frame) {
    const auto& view=std::get<NumericView>(frame.payload);
    check(view.actual[0]==512 && view.actual[1]==96,"compact observer retains its fixed512x96 contract when empty");
    for(std::size_t row=0;row<512;++row)for(std::size_t column=0;column<96;++column){
        std::uint8_t pixel=1;check(load_element(view,{0,row,column},pixel)==Status::ok && !pixel,"empty compact history contains only zero padding");
    }
}
void observer_producer_boundary() {
    Fixture f(1,6,{},36000,true,true);stream(f,36000,4096);
    DataFrameView history;std::uint64_t filled=0,ordinal=0;
    check(f.plan->history(11007,0,*f.context,history,&filled,&ordinal)==Status::ok && filled>0,"observer is independent and populated");
    const auto before=f.seen.frames;f.producer_epoch=2;f.position=0;stream(f,97,97,true);
    check(f.seen.frames==before,"producer reset cannot emit a partial PCM window");
    const auto empty_status=f.plan->history(11007,0,*f.context,history,&filled,&ordinal);
    std::fprintf(stderr,"observer empty evidence status=%u filled=%llu ordinal=%llu actual=%zu available=%d producer=%llu\n",unsigned(empty_status),
        static_cast<unsigned long long>(filled),static_cast<unsigned long long>(ordinal),std::get<NumericView>(history.payload).actual[0],int(history.stamp.available),
        static_cast<unsigned long long>(history.stamp.producer_epoch));
    check(empty_status==Status::ok && filled==0 && ordinal==0 &&
        history.stamp.available && history.stamp.producer_epoch==2,"producer_epoch clears observer before first new full frame");
    empty_compact_history(history);
    f.seen.phase="producer reset";stream(f,4096-97,97,true);
    check(f.plan->history(11007,0,*f.context,history,&filled,&ordinal)==Status::ok && filled==1 && history.stamp.producer_epoch==2,
        "one new observer row has new producer provenance");
    check(f.seen.onset_hash[f.seen.onsets-1]==0 && !f.seen.context_ready,"family histories share the producer reset without stale tempo readiness");
}
struct TempoEvidence {
    dsp_kernels::PreparedSpectralAutocorrelation correlation;
    r::PreparedBTrackCombResponse response;
    std::array<float,512> threshold{},acf{};
    std::array<float,128> comb{},clean{};
    std::array<float,41> observations{};

    bool prepare(r::PredictiveTempoConfig config) {
        dsp_kernels::SpectralAutocorrelationConfig settings;
        settings.fft_size=1024;
        settings.normalization=dsp_kernels::CorrelationNormalization::Unbiased;
        settings.inverse_output=dsp_kernels::AutocorrelationInverseOutput::ComplexMagnitude;
        settings.transform=dsp_kernels::AutocorrelationTransform::Complex;
        return correlation.prepare(512,settings) && response.prepare(config);
    }
    bool read(std::span<const float> onset,r::PredictiveTempoConfig config) {
        return r::btrack_adaptive_threshold(onset,threshold) && correlation.process(threshold,acf) &&
            response.process(acf,comb) && r::btrack_adaptive_threshold(comb,clean) &&
            r::btrack_comb_observations(clean,observations,config);
    }
};
void tempo_clock() {
    const r::PredictiveTempoConfig config{60,512.f/6.f,80,160,120};
    r::PreparedCombTempoTransition tempo;TempoEvidence evidence;
    check(tempo.prepare(config) && evidence.prepare(config),"prepare explicit comb and transition clocks");
    std::array<float,360> onset{};std::array<float,512> sampled{};for(std::size_t i=0;i<360;i+=30)onset[i]=1;
    dsp_kernels::PreparedResampler sinc;check(sinc.prepare_window({360,512,1,dsp_kernels::ResamplingWindowMode::SincBestQuality,1,dsp_kernels::NumericalPrecision::DesktopReference},
        &desktop_resampling::sinc_backend_factory()),"explicit ODF window resampler");
    std::size_t written=0;const auto before=allocations;
    check(sinc.process_window(onset,360,sampled,512,written) && written==512,"360-frame context resampled to512");
    check(evidence.read(sampled,config),"threshold, balanced ACF and comb observe the explicitly resampled clock");
    float period=0;
    for(unsigned i=0;i<12;++i)check(tempo.advance_observations(evidence.observations,period),"comb transition");
    check(allocations==before,"explicit evidence and tempo transition allocate no hot storage");
    check(period>=28 && period<=32 && tempo.bpm()>110 && tempo.bpm()<130,"ODF grid clock does not claim44100Hz");
    check(tempo.fix_tempo(100) && tempo.advance_observations(evidence.observations,period),"fix tempo prior");
    tempo.release_tempo();
    check(tempo.set_tempo(140) && tempo.advance_observations(evidence.observations,period),"release and set tempo");
    check(!tempo.fix_tempo(0) && !tempo.set_tempo(std::numeric_limits<float>::infinity()),"invalid controls rejected");
    tempo.reset();check(tempo.bpm()==120,"reset configured preferred tempo");
    r::PredictiveTempoConfig invalid{60,512.f/6.f,1,160,120};check(!tempo.prepare(invalid),"invalid unsupported lag geometry rejected");
}
aubio_adapted::Ports append_aubio(examples::Builder& builder,const aubio_adapted::Config& config) {
    return aubio_adapted::append(builder,rhythm_frontend::endpoints(),{},config);
}
bool same_port(rhythm_frontend::Port a,rhythm_frontend::Port b) {return a.node==b.node && a.port==b.port;}
void reuse_case(aubio_adapted::Config config,bool magnitude,bool descriptor,bool picker,bool silence,bool run=false) {
    auto builder=rhythm_frontend::make({},36000);const auto ports=append_aubio(builder,config);
    check(same_port(ports.magnitude,ports.tempo_magnitude)==magnitude,"reuse compares effective magnitude settings");
    check(same_port(ports.descriptor,ports.tempo_descriptor)==descriptor,"reuse preserves distinct descriptor methods and histories");
    check(same_port(ports.peak,ports.tempo_peak)==picker,"reuse compares picker settings and actual descriptor producer");
    check(same_port(ports.silence,ports.tempo_silence)==silence,"reuse compares silence threshold and PCM producer");
    if(!run)return;
    Fixture f(builder.finish());stream(f,36000,97);
    for(auto port:{ports.magnitude,ports.descriptor,ports.peak,ports.silence}){
        const auto stats=f.plan->node_stats(port.node,*f.context);
        check(stats && stats->calls==f.seen.frames && !stats->errors,"one shared mathematical operation per complete PCM frame");
    }
}
void exact_reuse_contracts() {
    namespace preset=rhythm_graph_adapters::preset;
    aubio_adapted::Config c;c.method=c.tempo_method=preset::AubioDescriptor::SpectralFlux;
    reuse_case(c,true,true,true,true,true);
    c.onset=c.tempo=preset::aubio_descriptor_recipe(c.method);
    c.tempo->compression+=1;reuse_case(c,false,false,false,true);
    c.tempo=c.onset;c.tempo->threshold+=.01f;reuse_case(c,true,true,false,true);
    c.tempo=c.onset;c.tempo->silence_db+=10;reuse_case(c,true,true,true,false);
    c.tempo=c.onset;c.tempo->whitening_config.floor*=2;reuse_case(c,false,false,false,true);
    c.tempo=c.onset;c.tempo->whitening_config.relax_time_s*=2;reuse_case(c,false,false,false,true);
    c.tempo=c.onset;c.tempo->whitening=!c.onset->whitening;reuse_case(c,false,false,false,true);
    c.tempo=c.onset;c.tempo->delay_hops+=1;c.tempo->minimum_interval_s*=2;reuse_case(c,true,true,true,true);
    c.tempo=c.onset;c.tempo->whitening_config.frame_period_s+=.5f;reuse_case(c,true,true,true,true);
    c.method=preset::AubioDescriptor::Energy;reuse_case(c,true,false,false,true);
    c.method=preset::AubioDescriptor::OldDefault;c.tempo_method=preset::AubioDescriptor::FrequencyContent;reuse_case(c,true,true,true,true);
    c={};reuse_case(c,false,false,false,true);
}
void valid_context_geometry(float minimum) {
    r::PreparedContextBeatSequence sequence;r::ContextBeatSequenceConfig c;
    c.hop_samples=600;c.tracker={480,60,120,2.718f,minimum,12};
    check(sequence.prepare(c),"adjacent valid period geometry prepares");
    ContextInputRows rows(c.tracker);
    for(unsigned i=0;i<1000;++i){
        rows.append(i>500 && i%30==0?1.f:0.f);
        r::ContextBeatFrame beat;
        check(sequence.process(rows.reversed,rows.acf,i<=500,beat),"accepted period geometry survives warmup and changing evidence");
        check(beat.period_samples<=480.f*600,"accepted period never exceeds its context window");
    }
}
void context_geometry_contracts() {
    for(float minimum:{240.001f,300.f,480.f,540.f}){
        r::PreparedContextBeatSequence sequence;r::ContextBeatSequenceConfig c;c.tracker={480,60,120,2.718f,minimum,12};
        check(!sequence.prepare(c),"incompatible period doubling geometry is rejected before frames");
    }
    for(float minimum:{18.f,239.999f,240.f})valid_context_geometry(minimum);
    for(float minimum:{4.001f,5.f,8.f,9.f}){
        aubio_adapted::Config c;c.min_period_seconds=minimum;bool rejected=false;
        try{(void)aubio_adapted::make({},c,36000);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"public graph rejects unsupported context/minimum-period combination cold");
    }
    r::PreparedContextBeatTracker tracker;r::ContextBeatTrackerConfig c;c.window=480;c.frame_rate=60;
    c.preferred_bpm=7;check(!tracker.prepare(c),"preferred period outside context is rejected cold");
    c.preferred_bpm=3601;check(!tracker.prepare(c),"unrepresentable subframe preferred period rejected cold");
}
struct SnapshotProbe {
    static constexpr std::size_t history_capacity=1200;
    const Seen& source;
    std::array<float,2048> odf{},scores{};
    std::size_t count=0,score_count=0,snapshots=0,score_snapshots=0;
    float raw=0;std::uint64_t raw_ticket=0;
    template<class View>
    static void verify(const View& view,std::span<const float> expected,std::size_t capacity) {
        check(view.actual[0]==capacity,"full configured snapshot");
        for(std::size_t i=0;i<capacity;++i){
            const auto value=expected.size()+i<capacity?0.f:expected[expected.size()+i-capacity];
            check(number(view,i)==value,"snapshot contains every accumulated sample, oldest first, including wraparound");
        }
    }
    void append(const NumericPortFrameView& e,const NumericView& view,std::span<float> values,std::size_t& size) const {
        check(size<values.size() && source.source_frame(e)==size,"record each source frame in cadence order");
        values[size++]=number(view);
    }
    void snapshot(const NumericPortFrameView& e,const NumericView& view,std::span<const float> values) const {
        const auto frame=source.source_frame(e);
        check(frame<values.size() && !view.ring.capacity && frame%12==0,"materialize only at declared refresh cadence");
        verify(view,values.first(frame+1),history_capacity);
    }
    void record(const NumericPortFrameView& e,const NumericView& view) {
        if(e.identity.node==13000 && !e.identity.port){raw=number(view);raw_ticket=e.causal_ticket;}
        if(e.identity.node==13000 && e.identity.port==2){
            check(e.causal_ticket==raw_ticket && number(view)==std::abs(raw)+.0001f,"explicit adjusted ODF scalar in the same frame");
            append(e,view,odf,count);
        }
        if(e.identity.node==13001 && !e.identity.port)check(view.ring.capacity==history_capacity,"per-frame history is borrowed generic ring storage");
        if(e.identity.node==13002 && !e.identity.port){
            snapshot(e,view,std::span<const float>(odf).first(count));++snapshots;
        }
        if(e.identity.node==13005 && e.identity.port==3)append(e,view,scores,score_count);
        if(e.identity.node==13005 && e.identity.port==4){
            snapshot(e,view,std::span<const float>(scores).first(score_count));++score_snapshots;
        }
    }
    static void output(void* user,const NumericPortFrameView& e) {
        if(e.direction!=PortDirection::Output || !e.frame.stamp.available)return;
        static_cast<SnapshotProbe*>(user)->record(e,std::get<NumericView>(e.frame.payload));
    }
};
void snapshot_contracts() {
    btrack_adapted::Config c;c.context_seconds=20;Fixture f(btrack_adapted::make({},c,36000).finish());
    SnapshotProbe probe{f.seen};f.observer=SnapshotProbe::output;f.observer_user=&probe;stream(f,36000*21,4096);
    auto retained=std::move(f.context);f.context=std::make_unique<RuntimeContext>(*retained);const auto prefix=probe.count;
    f.seen.phase="cloned context";stream(f,7200,97);DataFrameView old;std::uint64_t filled=0,ordinal=0;
    check(f.plan->history(13001,0,*retained,old,&filled,&ordinal)==Status::ok && filled==1200 && ordinal==prefix,"cloned context owns ring and snapshots without mutating retained context");
    check(probe.count==f.seen.frames && probe.score_count==probe.count && probe.count>1200,"all ODF/predictor frames survive snapshot decimation");
    check(probe.snapshots==(probe.count+11)/12 && probe.score_snapshots==probe.snapshots,"snapshot counts follow explicit cadence");
    ControlOperation control;check(control.process()==Status::ok && control.outputs[4].status==Status::ok,"first score snapshot available");
    control.buffers[4].bytes.fill(std::byte{0x5a});
    check(control.process()==Status::ok && control.outputs[4].status==Status::unavailable,"non-refresh score vector is explicitly unavailable");
    check(std::all_of(control.buffers[4].bytes.begin(),control.buffers[4].bytes.end(),[](auto x){return x==std::byte{0x5a};}),"non-refresh frame never writes the whole history buffer");
    auto clone=control.processor->clone();check(bool(clone),"snapshot state clones cold");control.processor=std::move(clone);
    for(unsigned i=0;i<10;++i)check(control.process()==Status::ok && control.outputs[4].status==Status::unavailable,"cloned snapshot phase remains stable");
    check(control.process()==Status::ok && control.outputs[4].status==Status::ok,"cloned next refresh retains exact phase");
    check(control.process(true)==Status::ok && control.outputs[4].status==Status::ok,"reset restarts snapshot cadence and clears history");
}
void compatible_apply_availability() {
    Fixture f;stream(f,36000,97);const auto prefix=f.seen.frames;
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> state;
    check(PreparedGraph::prepare_numeric(f.graph,profile(),next,state,f.plan.get(),f.context.get())==Status::ok,"compatible Apply prepares owned history/snapshot state");
    auto prior_plan=f.plan;auto prior_state=std::move(f.context);f.plan=std::move(next);f.context=std::move(state);
    f.seen.phase="compatible Apply";stream(f,7200,97);
    check(f.seen.frames>prefix && f.seen.onsets==f.seen.frames && f.seen.decisions==f.seen.frames,"Apply preserves per-frame available detectors and predictors");
    DataFrameView old;std::uint64_t filled=0,ordinal=0;
    check(prior_plan->history(13001,0,*prior_state,old,&filled,&ordinal)==Status::ok && ordinal==prefix,"Apply never mutates a retained previous history owner");
    const auto fft=f.plan->node_stats(10007,*f.context);
    check(fft && !fft->errors,"Apply keeps the single shared FFT valid");
}
void prepare_history_control(ControlOperation& c) {
    auto parameters=std::get<TransformProcessingParameters>(c.node.parameters);
    for(auto& p:parameters.values)if(p.key=="refresh_frames")p.value=NumericLiteral{std::uint64_t{3}};
    ConfiguredProcessingNode history;
    check(rhythm_graph_adapters::make_btrack_operation_node(99,"AdaptedBTrackHistory",std::span(c.node.inputs).first(1),
        std::move(parameters),profile().admission.frame,65536,history)==Status::ok,"prepare low-level bounded history snapshot contract");
    c.node=std::move(history);c.prepare();
}
void manual_history_snapshots() {
    ControlOperation c;prepare_history_control(c);std::array<float,360> expected{};
    for(std::size_t i=0;i<20;++i){
        const float raw=float(i)-5;expected[i]=std::abs(raw)+.0001f;
        auto input=c.input(0,std::span<const float>(&raw,1));const auto before=allocations;
        check(c.processor->process({&input,1},std::span(c.outputs).first(2),{})==Status::ok && allocations==before,"manual history ingests every frame without allocation");
        check(number(c.outputs[0].value.view())==expected[i],"manual history scalar remains per frame");
        if(i%3==0){
            check(c.outputs[1].status==Status::ok,"manual history publishes at declared refresh");
            SnapshotProbe::verify(c.outputs[1].value.view(),std::span<const float>(expected).first(i+1),expected.size());
        }else{
            check(c.outputs[1].status==Status::unavailable,"manual history snapshot is unavailable between refreshes");
            check(std::all_of(c.buffers[1].bytes.begin(),c.buffers[1].bytes.end(),[](auto x){return x==std::byte{0x5a};}),"manual history never writes its full output between refreshes");
        }
        c.buffers[1].bytes.fill(std::byte{0x5a});
    }
}
Status unavailable_samples(Fixture& f,std::size_t count) {
    FrameStamp stamp;stamp.sequence=++f.sequence;stamp.epoch=f.epoch;stamp.producer_epoch=f.producer_epoch;
    stamp.timestamp_ticks=stamp.sample_begin=f.position;stamp.sample_count=count;stamp.has_sample_interval=true;
    const auto before=allocations;
    const auto status=f.plan->advance_unavailable_source(1,stamp,*f.context,{}, {Fixture::observe,nullptr,nullptr,&f});
    check(allocations==before,"composed unavailable processing has no hot allocations");f.position+=std::int64_t(count);return status;
}
void unavailable_family_recovery() {
    Fixture f(1,6,{},36000,true,true);stream(f,24000,97);const auto before=f.seen.frames;
    f.plan->clear_ingress(1,*f.context);stream(f,4095,97,true);
    check(f.seen.frames==before && unavailable_samples(f,1)==Status::ok && f.seen.frames==before+1,"unavailable sample completes precisely the partial4095 PCM frame");
    check(f.seen.onset_hash[f.seen.onsets-1]==0 && !f.seen.context_ready,"unavailable completed frame is typed silence without stale context");
    DataFrameView history;std::uint64_t filled=0,ordinal=0;
    check(f.plan->history(11007,0,*f.context,history,&filled,&ordinal)==Status::ok && filled==1 && ordinal==1,"unavailable full frame reaches observer");
    check(unavailable_samples(f,1)==Status::ok,"consecutive unavailable sample retains partial state");
    check(f.plan->history(11007,0,*f.context,history,&filled,&ordinal)==Status::ok && filled==1 && ordinal==1 && history.stamp.available,"no-new-frame advance preserves existing history lineage");
    stream(f,599,97,true);check(f.seen.frames==before+2,"real provider recovery completes the exact next600 hop");
    Fixture cold(1,6,{},36000,true,true);
    check(unavailable_samples(cold,4096)==Status::ok && cold.seen.frames==1 && unavailable_samples(cold,1)==Status::ok,"cold unavailable frames and following prefix are supported");
    check(cold.plan->history(11007,0,*cold.context,history,&filled,&ordinal)==Status::ok && filled==1 && ordinal==1,"cold observer history survives unavailable prefix");
}
rhythm_frontend::Profile mismatched_profile(unsigned choice) {
    rhythm_frontend::Profile claimed;
    if(choice==0)claimed.hop_samples=601;
    if(choice==1)claimed.sample_rate=32000;
    if(choice==2)claimed.fft_size=2048;
    if(choice==3)claimed.window_function="hamming";
    if(choice==4)claimed.periodic=false;
    return claimed;
}
void reject_frontend_mismatch(const rhythm_frontend::Profile& claimed,bool aubio) {
    auto builder=rhythm_frontend::make({},36000);const auto original=builder.graph.nodes.size();bool rejected=false;
    try{
        if(aubio)aubio_adapted::append(builder,rhythm_frontend::endpoints(),claimed);
        else btrack_adapted::append(builder,rhythm_frontend::endpoints(),claimed);
    }catch(const std::invalid_argument&){rejected=true;}
    check(rejected && builder.graph.nodes.size()==original,"frontend physical mismatch rejected before appending any family stages");
}
void frontend_mismatch_contracts() {
    for(unsigned choice=0;choice<5;++choice)for(bool aubio:{false,true})reject_frontend_mismatch(mismatched_profile(choice),aubio);
    auto builder=rhythm_frontend::make({},36000);rhythm_frontend::Profile cadence;cadence.grid_refresh_seconds=.3;
    aubio_adapted::Config a;a.context_seconds=6;a.history_seconds=9;
    btrack_adapted::Config b;b.context_seconds=12;
    aubio_adapted::append(builder,rhythm_frontend::endpoints(),cadence,a);
    btrack_adapted::append(builder,rhythm_frontend::endpoints(),cadence,b);
    Fixture f(builder.finish());stream(f,36000,97);
    check(f.seen.frames==54 && f.seen.decisions==54,"independent history lengths and refresh cadence remain valid on matching physical frontend");
}
void review_regressions() {
    exact_reuse_contracts();std::puts("PASS exact aubio stage reuse and distinct parameter boundaries");
    context_geometry_contracts();std::puts("PASS cold context geometry and adjacent valid warmup");
    snapshot_contracts();manual_history_snapshots();compatible_apply_availability();std::puts("PASS generic ring, ODF/score snapshots, clone/Apply/reset and off-refresh buffer ownership");
    unavailable_family_recovery();std::puts("PASS composed unavailable/recovery and retained observer lineage");
    frontend_mismatch_contracts();std::puts("PASS physical frontend validation with independent cadence/context settings");
}
}
void* operator new(std::size_t n){++adapted_test::allocations;if(auto* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete[](void* p) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
void* operator new(std::size_t n,std::align_val_t alignment) {
    ++adapted_test::allocations;
    const auto step=std::size_t(alignment);
#if defined(_WIN32)
    if(auto* p=_aligned_malloc(n?n:1,step))return p;
#else
    const auto count=std::max(n,std::size_t{1});
    if(count<=SIZE_MAX-step+1)
        if(auto* p=std::aligned_alloc(step,(count+step-1)/step*step))return p;
#endif
    throw std::bad_alloc();
}
void operator delete(void* p,std::align_val_t) noexcept {
#if defined(_WIN32)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete(void* p,std::size_t,std::align_val_t a) noexcept {::operator delete(p,a);}
void* operator new[](std::size_t n,std::align_val_t a){return ::operator new(n,a);}
void operator delete[](void* p,std::align_val_t a) noexcept {::operator delete(p,a);}
void operator delete[](void* p,std::size_t,std::align_val_t a) noexcept {::operator delete(p,a);}
void run_aubio_partial_acf_proof();
void run_aubio_due_acf();
void run_aubio_progressive_acf();
int main(int argc,char** argv) {
    const std::string_view area=argc>1?argv[1]:"all";
    check(argc<=2 && (area=="all" || area=="modes" || area=="boundaries" || area=="profiles" || area=="tracking" ||
        area=="lifecycle" || area=="regressions" || area=="acf-plan" || area=="acf-due" || area=="acf-progressive"),"known scenario selection");
    if(area=="all" || area=="acf-plan")run_aubio_partial_acf_proof();
    if(area=="all" || area=="acf-due")run_aubio_due_acf();
    if(area=="all" || area=="acf-progressive")run_aubio_progressive_acf();
    if(area=="all" || area=="modes"){descriptor_oracles();all_modes();}
    if(area=="all" || area=="boundaries")boundaries();
    if(area=="all" || area=="profiles"){standalone_prefixes();legacy_point_metadata();alternate_profile();}
    if(area=="all" || area=="tracking"){btrack_tempo_geometry();resource_limits();tempo_clock();known_pcm_rhythm();long_context_configuration();}
    if(area=="all" || area=="lifecycle"){warm_tempo_controls();held_snapshot_reset();empty_comb_preserves_tempo();observer_producer_boundary();}
    if(area=="all" || area=="lifecycle" || area=="regressions")review_regressions();
    std::puts("PASS adapted aubio9+alias/BTrack10 selected scenarios");
}
