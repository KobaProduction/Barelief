// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_essentia_adapted_graph.h>
#include <dataflow_runtime/numeric_operation_binding.h>
#include <rhythm_reference_ports/adapted_essentia.h>
#include <rhythm_graph_adapters/profile.h>
#include <rhythm_graph_adapters/essentia_ports.h>
#include <speex_backend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <new>
#include <limits>
#include <source_location>
#include <string_view>

namespace {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;using namespace rhythm_reference_ports;
std::size_t allocations=0;
void check(bool value,const char* message,std::source_location at=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL adapted Essentia line%u: %s\n",at.line(),message);std::exit(1);}
}
NumericRuntimeProfile profile() {
    constexpr FrameLimits frames{1,2097152,8388608,1048576,4096,65536};
    NumericRuntimeProfile p{{256,1024,64,128,4194304,16777216,frames},
        {{67108864,268435456,268435456,16777216},0,805306368},
        {2097152,8,8388608,8388608,16777216},{true,true,true}};
    p.music_enabled=true;p.experimental_resampling_enabled=true;p.resampler_backend=&desktop_resampling::speex_backend_factory();
    p.analysis_frame_node=10002;
    return rhythm_graph_adapters::with_reference_operations(std::move(p));
}
void diagnose(const NumericProcessingGraph& graph) {
    const auto p=profile();NumericProcessingGraph evaluated,g;
    auto d=resolve_numeric_parameter_bindings(graph,p.admission,evaluated,g);
    std::fprintf(stderr,"bindings error=%u node=%d port=%u\n",unsigned(d.error),int(d.node),unsigned(d.port));
    std::vector<RoutingAlias> aliases;NumericProcessingGraph lowered;
    d=lower_numeric_metadata_outputs(g,p.admission,lowered,aliases);
    std::vector<std::size_t> order(lowered.nodes.size()*2);ProcessingGraphAdmission admission;
    const auto admitted=admit_processing_graph(lowered,p.admission,PreparedGraph::numeric_capabilities(p),order,admission);
    std::fprintf(stderr,"admission error=%u node=%d port=%u reason=%u\n",unsigned(admitted.error),int(admitted.node),unsigned(admitted.port),unsigned(admitted.reason));
    const auto caps=PreparedGraph::numeric_capabilities(p);
    for(const auto& node:lowered.nodes){ResolvedProcessingNode resolved;const auto r=resolve_processing_node(node,p.admission,resolved);
        if(!r || !caps.query(caps.context,resolved,caps.profile).supported)std::fprintf(stderr,"unsupported id=%d kind=%s resolve=%u\n",int(node.id),node.kind.c_str(),unsigned(r.error));}
}
struct FrameEvidence {
    std::array<float,4096> samples{};
    std::array<std::array<float,2048>,5> candidates{};
    std::array<std::size_t,5> candidate_counts{};
    std::uint64_t ticket=0;
    std::int64_t begin=0;
    std::size_t reference_end=0,reference_count=0;
};
struct Seen {
    std::array<std::size_t,256> counts{};
    std::array<std::uint64_t,4096> signatures{};
    std::size_t features=0,session_features=0,errors=0,available=0;
    float degara=0,multi=0,pulse=0,onset_rate=0;bool silence=false;
    std::array<float,2048> agreement{};std::size_t agreement_count=0,alignments=0;
    std::uint64_t agreement_ticket=0;
    double last_origin=0,actual_available_seconds=0;
    std::array<float,6> pulse_diagnostics{};
    std::array<float,3> legacy_bpm{};std::size_t trajectory_events=0;
    rhythm_frontend::Profile geometry;std::size_t context_frames=480,no_result=0,ready=0;
    float standard_duration=0,streaming_duration=0,standard_rate=0,streaming_rate=0;std::size_t standard_event_count=0;
    std::int64_t ingress_available=0;
    std::size_t pulse_history_rows=0,pcm_snapshot_samples=0,pcm_publications=0,pcm_elements=0,pcm_empty=0;
    void signature(std::size_t index,const NumericView& v) {
        auto hash=signatures[index]?signatures[index]:1469598103934665603ull;
        hash=(hash^v.actual[0])*1099511628211ull;hash=(hash^v.actual[1])*1099511628211ull;
        const auto bytes=(v.contract->dtype==DType::Float64 || v.contract->dtype==DType::UInt64)?8u:4u;
        if(!v.ring.capacity && !v.semantic_silence && v.actual[1]==1 && v.planes.size()==1 &&
           v.contract->representation.encoding==StorageEncoding::Native && v.planes[0].stride_bytes[0]==bytes){
            const auto offset=v.planes[0].offset;check(offset<=v.storage.size() && v.actual[0]<=(v.storage.size()-offset)/bytes,"native contiguous observer span is bounded");
            for(std::size_t row=0;row<v.actual[0];++row){std::uint64_t bits=0;std::memcpy(&bits,v.storage.data()+offset+row*bytes,bytes);hash=(hash^bits)*1099511628211ull;}
            signatures[index]=hash;return;
        }
        for(std::size_t row=0;row<v.actual[0];++row)for(std::size_t col=0;col<v.actual[1];++col){
            std::uint64_t bits=0;check(load_bits(v,{0,row,col},v.contract->dtype,bits)==Status::ok,"read logical output for partition/prefix comparison");
            hash=(hash^bits)*1099511628211ull;
        }
        signatures[index]=hash;
    }
    void rate_timing(const NumericPortFrameView& event) {
        const auto id=event.identity.node;const auto port=event.identity.port;const auto& v=std::get<NumericView>(event.frame.payload);
        if(id==20082 && !port)standard_event_count=v.actual[0];
        if((id==20082 || id==20083) && port==1)check(load_element(v,{0,0,0},id==20082?standard_rate:streaming_rate)==Status::ok,"read separate rate normalizations");
        if(id==20082 && port==2)check(load_element(v,{0,0,0},standard_duration)==Status::ok,"standard actual PCM duration");
        if(id==20083 && port==2)check(load_element(v,{0,0,0},streaming_duration)==Status::ok,"streaming observed-row duration");
    }

    void timing(const NumericPortFrameView& event) {
        const auto id=event.identity.node;const auto port=event.identity.port;const auto& v=std::get<NumericView>(event.frame.payload);
        if(id==10003 && !port)observe_pcm_frame(event,v);
        if(id==20000 && port==13)pcm_history(v,event);
        if(id==20085 && !port)pulse_history_rows=v.actual[0];
        if(id==20086 && port==3)for(std::size_t i=0;i<6;++i)check(load_element(v,{0,i,0},pulse_diagnostics[i])==Status::ok,"read raw Percival classifier diagnostics");
        if(id==20070 && !port){pcm_snapshot_samples=v.actual[0];observe_pcm_snapshot(event,v);}
        if(id==20029 && port==5){std::uint64_t r=2;check(load_element(v,{0,0,0},r)==Status::ok && r<=1,"explicit context readiness");if(r)++ready;else ++no_result;}
        rate_timing(event);
        if(port==2 && (id==20053 || id==20057 || id==20061))check(load_element(v,{0,0,0},legacy_bpm[std::size_t(id-20053)/4])==Status::ok,"actual legacy layout BPM");
    }
    std::vector<FrameEvidence> source_frames;
    std::vector<float> reference_pcm;
    std::size_t next_source=0,reference_end=0,reference_count=0,reference_capacity=0;
    std::size_t source_frame(std::uint64_t ticket) const {
        const auto frame=std::ranges::find(source_frames,ticket,&FrameEvidence::ticket);
        check(ticket && frame!=source_frames.end(),"publication matches its own retained source frame");
        return std::size_t(frame-source_frames.begin());
    }
    void append_reference(FrameEvidence& frame,bool discontinuity) {
        if(reference_pcm.empty())return;
        if(discontinuity)reference_end=reference_count=0;
        const auto first=reference_count?geometry.fft_size-geometry.hop_samples:0;
        for(std::size_t i=first;i<geometry.fft_size;++i)reference_pcm[reference_end++%reference_pcm.size()]=frame.samples[i];
        reference_count=std::min(reference_count+geometry.fft_size-first,reference_capacity);
        frame.reference_end=reference_end;frame.reference_count=reference_count;
    }
    void observe_pcm_frame(const NumericPortFrameView& event,const NumericView& view) {
        auto& frame=source_frames[next_source++%source_frames.size()];
        frame.ticket=event.causal_ticket;frame.begin=event.frame.stamp.sample_begin;
        frame.candidate_counts.fill(0);
        check(frame.ticket && view.actual[0]==geometry.fft_size && view.actual[0]<=frame.samples.size(),"complete bounded unwindowed PCM evidence");
        for(std::size_t i=0;i<view.actual[0];++i)check(load_element(view,{0,i,0},frame.samples[i])==Status::ok,"read actual unwindowed PCM");
        append_reference(frame,event.frame.stamp.discontinuity);
    }
    void observe_pcm_snapshot(const NumericPortFrameView& event,const NumericView& v) const {
        if(reference_pcm.empty())return;
        const auto& frame=source_frames[source_frame(event.causal_ticket)];
        const auto start=frame.reference_end-frame.reference_count;
        check(reference_end>=start && reference_end-start<=reference_pcm.size(),"PCM witness still retains the full matching causal prefix");
        check(v.actual[0]==frame.reference_count && v.planes.size()==1 && v.planes[0].stride_bytes[0]==sizeof(float),"cadenced snapshot contains contiguous complete source history");
        for(std::size_t i=0;i<frame.reference_count;++i){float value=0;check(load_element(v,{0,i,0},value)==Status::ok && value==reference_pcm[(start+i)%reference_pcm.size()],"whole PCM continuity survives tail, wrap and state lifecycle");}
    }

    void validate_rates() const {
        check(counts[82]==counts[83] && signatures[82*16]==signatures[83*16] && signatures[82*16+3]==signatures[83*16+3],"one onset extraction fans out identical event times/origins to both public modes on every processed prefix");
        if(counts[82])check(standard_rate==float(standard_event_count)/standard_duration && streaming_rate==float(standard_event_count)/streaming_duration,"shared detections retain distinct exact standard/streaming duration divisors");
    }
    void pcm_history(const NumericView& v,const NumericPortFrameView& event) {
        const auto& stamp=event.frame.stamp;
        if(!v.actual[0]){++pcm_empty;check(!stamp.has_sample_interval && !stamp.sample_count,"between-refresh PCM is explicit empty, never old-stamp live data");return;}
        const auto& frame=source_frames[source_frame(event.causal_ticket)];
        ++pcm_publications;pcm_elements+=v.actual[0];
        const auto n=geometry.fft_size,hop=geometry.hop_samples;
        const auto expected=n+(std::min(session_features,context_frames)-1)*hop;
        check(v.actual[0]==expected && stamp.has_sample_interval && stamp.sample_count==expected,"PCM context contains first real N plus unique hops");
        check(stamp.sample_begin==frame.begin-std::int64_t(expected-n),"PCM origin matches same spectral coverage");
        check(stamp.sample_begin+std::int64_t(expected)<=ingress_available,"PCM output exclusive extent is bounded by ceil of real source coverage");
        check(double(stamp.sample_begin+std::int64_t(expected)-1)/geometry.sample_rate<actual_available_seconds,"last observed nominal PCM sample precedes actual ingress availability");
        for(std::size_t i=0;i<n;++i){float x=0;check(load_element(v,{0,expected-n+i,0},x)==Status::ok && x==frame.samples[i],"overlapping PCM never duplicated or skipped");}
    }
    void alignment(const NumericPortFrameView& event) {
        const auto id=event.identity.node;const auto port=event.identity.port;const auto& v=std::get<NumericView>(event.frame.payload);
        if(id>=20030 && id<=20034 && port==PortId(rhythm_graph_adapters::RenewalOutput::Times)){
            auto& frame=source_frames[source_frame(event.causal_ticket)];
            const auto index=std::size_t(id-20030);frame.candidate_counts[index]=v.actual[0];check(v.actual[0]<=2048,"bounded candidate capture");
            for(std::size_t i=0;i<v.actual[0];++i)check(load_element(v,{0,i,0},frame.candidates[index][i])==Status::ok,"read individual candidate");
        }
        if(id==20035 && !port){agreement_ticket=event.causal_ticket;agreement_count=v.actual[0];check(v.actual[0]<=2048,"bounded selected capture");
            for(std::size_t i=0;i<v.actual[0];++i)check(load_element(v,{0,i,0},agreement[i])==Status::ok,"read selected candidate");}
        if(id==20035 && port==2)selected(event,v);
        if(id==20086 && port==2){check(load_element(v,{0,0,0},last_origin)==Status::ok && std::isfinite(last_origin),"explicit finite snapshot origin");}
    }
    void selected(const NumericPortFrameView& source,const NumericView& v) {
        check(agreement_ticket==source.causal_ticket,"agreement times and selected identity belong to the same frame");
        const auto& frame=source_frames[source_frame(source.causal_ticket)];
        std::uint64_t method=5;check(load_element(v,{0,0,0},method)==Status::ok && method<5,"agreement selects existing method");
        std::size_t count=0;const float offset=method==4?-5.f/(float(geometry.sample_rate)/float(geometry.hop_samples)):0;
        for(std::size_t i=0;i<frame.candidate_counts[method];++i){const float event=frame.candidates[method][i]+offset;if(event<0)continue;
            check(count<agreement_count && agreement[count++]==event,"agreement uses physical IG event offset without invented doubled cadence");}
        check(count==agreement_count,"aligned selected count");++alignments;
    }
    static void output(void* user,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output)return;
        auto& s=*static_cast<Seen*>(user);
        if(event.status!=Status::ok && event.status!=Status::unavailable){++s.errors;std::fprintf(stderr,"stagefailure id=%d port=%u status=%u\n",int(event.identity.node),unsigned(event.identity.port),unsigned(event.status));return;}
        if(!event.frame.stamp.available || event.status!=Status::ok)return;
        s.alignment(event);s.timing(event);
        const auto id=event.identity.node;if(id<20000 || id>=20256)return;
        const auto& v=std::get<NumericView>(event.frame.payload);
        check(event.identity.port<16,"bounded family output port capture");
        s.signature(std::size_t(id-20000)*16+event.identity.port,v);if(event.identity.port)return;
        ++s.counts[std::size_t(id-20000)];++s.available;
        if(id==20000){++s.features;if(event.frame.stamp.discontinuity)s.session_features=0;++s.session_features;
            if(s.silence){float x=1;check(load_element(v,{0,0,0},x)==Status::ok && x==0,"silence complex ODF is available zero");}}
        if(id==20036)check(load_element(v,{0,0,0},s.degara)==Status::ok,"Degara summary");
        if(id==20037)check(load_element(v,{0,0,0},s.multi)==Status::ok,"MultiFeature summary");
        if(id==20086)check(load_element(v,{0,0,0},s.pulse)==Status::ok,"Percival summary");
        if(id==20090)s.trajectory_events=v.actual[0];
        if(id==20082){const auto& origin=event.frame.stamp;check(!origin.has_sample_interval,"snapshot is not a live PCM event");}
    }
};
struct Fixture {
    NumericProcessingGraph graph;NumericContract input;NumericRuntimeProfile runtime_profile=profile();
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    Seen seen;std::int64_t position=0;std::uint64_t sequence=0,epoch=1,producer_epoch=1,generation=1;
    rhythm_frontend::Profile geometry;std::uint32_t source_rate=36000;
    std::array<float,4096> backing{};
    explicit Fixture(bool silence=false,rhythm_frontend::Profile config={},essentia_adapted::Options options={},std::uint32_t native_rate=0)
        :geometry(config),source_rate(native_rate?native_rate:config.sample_rate) {
        auto b=rhythm_frontend::make(config,source_rate,4096);
        b.limits.frame.max_elements=2097152;b.limits.frame.max_payload_bytes=8388608;
        essentia_adapted::append(b,rhythm_frontend::endpoints(),config,options);graph=b.finish();seen.silence=silence;
        seen.geometry=config;seen.context_frames=rhythm_frontend::frames_for_seconds(options.context_seconds,config);
        input=std::get<NumericContract>(graph.nodes.front().outputs[0].contract.view());
        const auto scaled_packet=(backing.size()*config.sample_rate+source_rate-1)/source_rate;
        seen.source_frames.resize(2+scaled_packet/config.hop_samples);
        const auto status=PreparedGraph::prepare_numeric(graph,runtime_profile,plan,context);
        if(status!=Status::ok){std::fprintf(stderr,"prepare status=%u\n",unsigned(status));diagnose(graph);}
        check(status==Status::ok,"complete adapted family prepares");
        check(std::count_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.kind=="RealFourier";})==1,"one explicit PCM RFFT node for entire family");
        check(std::none_of(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.kind=="PcmBeat" || n.kind=="LegacyRhythm" || n.kind=="GlobalOnset" || n.kind=="PulseTempo" || n.kind=="OnsetRate" || n.kind=="LoopPcmTempo";}),"adapted graph never invokes whole-PCM Fourier recipes");
    }
    void availability(std::size_t count) {
        check(position>=0 && count<=std::size_t(INT64_MAX-position),"source coverage addition stays bounded");
        const auto native_end=position+std::int64_t(count);
        check(native_end<=(INT64_MAX-source_rate+1)/geometry.sample_rate,"exclusive SRC ceil arithmetic stays bounded");
        seen.actual_available_seconds=double(native_end)/source_rate;
        seen.ingress_available=(native_end*geometry.sample_rate+source_rate-1)/source_rate;
    }
    FrameStamp stamp(std::size_t count,bool gap=false) {
        FrameStamp s;s.sequence=s.source_sequence=++sequence;s.producer_epoch=producer_epoch;s.epoch=epoch;s.generation=generation;
        s.timestamp_ticks=s.sample_begin=position;s.sample_count=count;s.has_sample_interval=true;s.discontinuity=gap;return s;
    }
    void signal(std::size_t count) {
        constexpr std::array<double,8> tones{110,251,503,997,1999,4001,6007,10007};
        for(std::size_t i=0;i<count;++i){
            const auto sample=std::size_t(position)+i;const double t=double(sample)/source_rate;
            const double envelope=seen.silence?0:std::exp(-double(sample%(source_rate/2))/(source_rate*.012));backing[i]=0;
            for(std::size_t k=0;k<tones.size();++k)backing[i]+=float(.08*envelope*std::sin(6.283185307179586*(tones[k]+3*std::sin(t*.2))*t+.17*k));
        }
    }
    void feed(std::size_t count,bool gap=false) {
        signal(count);const PlaneLayout plane{0,{sizeof(float),0}};const auto s=stamp(count,gap);
        const NumericView v{&input,std::as_bytes(std::span(backing)),{&plane,1},{count,1}};
        availability(count);
        const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{s,v},*context,{}, {Seen::output,nullptr,nullptr,&seen});
        if(status!=Status::ok)std::fprintf(stderr,"ingress at%lld status%u producer_epoch=%llu session_features=%zu pulse_history_rows=%zu real_pcm_snapshot_samples=%zu standard_duration=%.7g streaming_duration=%.7g\n",static_cast<long long>(position),unsigned(status),static_cast<unsigned long long>(producer_epoch),seen.session_features,seen.pulse_history_rows,seen.pcm_snapshot_samples,double(seen.standard_duration),double(seen.streaming_duration));
        if(status!=Status::ok)std::fprintf(stderr,"failed_worker_commits=%llu last_worker_error=%u\n",
            static_cast<unsigned long long>(context->failed_ready_task_commits()),unsigned(context->last_ready_task_commit_error()));
        check(status==Status::ok,"execute all shared family branches");check(allocations==before,"no hot heap growth in complete adapted graph");seen.validate_rates();position+=std::int64_t(count);
    }
    void unavailable(std::size_t count) {
        auto s=stamp(count);--sequence;s.sequence=1;s.source_sequence=0;s.available=false;
        availability(count);
        const auto before=allocations;
        const auto status=plan->advance_unavailable_source(1,s,*context,{}, {Seen::output,nullptr,nullptr,&seen});
        check(status==Status::ok,"composed graph accepts typed unavailable boundary");check(allocations==before,"unavailable advancement has no hot allocation");seen.validate_rates();position+=std::int64_t(count);
    }
    void empty() const {
        DataFrameView value;std::uint64_t filled=1,ordinal=1;
        check(plan->history(20010,0,*context,value,&filled,&ordinal)==Status::ok && filled==0,"current known-clock family history is empty");
        check(value.stamp.available && !value.stamp.has_sample_interval && value.stamp.timestamp_ticks==0 && value.stamp.sequence==0,"empty query never invents observation/availability interval");
    }
    void run(std::size_t samples,std::size_t packet=4096) {
        while(samples){const auto n=std::min(samples,std::min(packet,backing.size()));feed(n);samples-=n;}
    }
};
void require_all(const Fixture& f) {
    for(std::size_t id:{0u,20u,29u,30u,31u,32u,33u,34u,35u,36u,37u,53u,57u,61u,82u,83u,86u,87u,90u,91u,112u,113u,114u,115u,116u,117u}){
        if(!f.seen.counts[id])std::fprintf(stderr,"missing publication node%zu\n",20000+id);
        check(f.seen.counts[id]>0,"every completed classical direction actually publishes");
    }
    check(f.seen.errors==0,"no numerical/contract errors in observed family outputs");
    check(f.seen.alignments>0,"physical five-candidate alignment actually checked");
    check(f.seen.no_result>0 && f.seen.ready>0,"insufficient-context no_result and fully observed silence/detections are distinct");
    const auto expected=float(f.geometry.fft_size-f.geometry.hop_samples)/float(f.geometry.sample_rate);
    check(std::abs((f.seen.standard_duration-f.seen.streaming_duration)-expected)<1e-5f,"standard and streaming durations follow real N/hop coverage");
    const auto fft=f.plan->node_stats(10007,*f.context);check(fft && !fft->errors && fft->calls==f.seen.features,"exactly one shared PCM FFT per observed feature frame");
    for(const auto& node:f.graph.nodes)if(const auto stats=f.plan->node_stats(node.id,*f.context);stats && stats->errors){std::fprintf(stderr,"nodeerrors %d %s %llu\n",int(node.id),node.kind.c_str(),static_cast<unsigned long long>(stats->errors));check(false,"all graph stages error-free");}
}
struct Rows {
    std::vector<float> values;std::size_t columns=2;
    static bool read(const void* c,std::size_t row,std::span<float> out) noexcept {
        const auto& s=*static_cast<const Rows*>(c);if(out.size()!=s.columns || row>=s.values.size()/s.columns)return false;
        std::copy_n(s.values.begin()+std::ptrdiff_t(row*s.columns),out.size(),out.begin());return true;
    }
};
void squared_projection_case(float fs,std::size_t size) {
    const auto bins=size/2+1;std::vector<float> magnitude(bins),power(bins);
    constexpr std::array<float,9> borders{40,413.16f,974.51f,1818.94f,3089.19f,5000,7874.4f,12198.29f,17181.13f};
    PreparedFrequencyBandEnergy source_frequency,shared_frequency;
    check(source_frequency.prepare(bins,fs,borders) && shared_frequency.prepare(bins,fs,borders,false),"frequency projection accepts exact shared squared-magnitude input");
    for(bool trajectory:{false,true}){
        std::vector<float> edges(42);
        if(trajectory)edges.assign(trajectory_band_edges().begin(),trajectory_band_edges().end());
        else check(warped_band_edges(edges,0,4000,TriangleWarp::Log10Mel),"source Mel edge recipe");
        TriangularSpectralBandConfig config;config.sample_rate=fs;config.weighting=trajectory?TriangleWarp::Linear:TriangleWarp::Log10Mel;
        PreparedTriangularSpectralBands bank;check(bank.prepare(bins,edges,config),"prepare shared source filter coefficients");
        std::vector<float> original(edges.size()-2),reused(original.size());
        for(unsigned frame=0;frame<8;++frame){
            for(std::size_t i=0;i<bins;++i){magnitude[i]=float(.00013*(i+1)+.03*std::abs(std::sin(double(i*13+frame*7))));power[i]=magnitude[i]*magnitude[i];}
            for(std::size_t band=0;band<bank.bands();++band){
                const auto extent=bank.supports()[band];
                const auto weights=bank.weights().subspan(band*bins+extent.first,extent.count);
                const auto raw=std::span(magnitude).subspan(extent.first,extent.count);
                const auto square=std::span(power).subspan(extent.first,extent.count);
                check(dsp_kernels::project_filter_weights(raw,weights,original[band],{.compensated=false,.square_input=true}) &&
                    dsp_kernels::project_filter_weights(square,weights,reused[band],{false,false}),"inline and shared square projections process");
            }
            check(std::equal(original.begin(),original.end(),reused.begin(),[](float a,float b){return std::bit_cast<std::uint32_t>(a)==std::bit_cast<std::uint32_t>(b);}),"Mel/trajectory accumulation remains bit-identical after exact square reuse");
            std::array<float,8> a{},b{};check(source_frequency.process(magnitude,a) && shared_frequency.process(power,b) && a==b,"FrequencyBandEnergy source accumulation remains exact after square reuse");
        }
    }
}
void squared_projection_cases() {
    squared_projection_case(36000,4096);squared_projection_case(48000,2048);
    std::puts("exact Float32 magnitude-square reuse, three source projections/two physical profiles PASS");
}

void physical_match_cases() {
    for(unsigned change=0;change<6;++change){
        auto b=rhythm_frontend::make();auto ports=rhythm_frontend::endpoints();rhythm_frontend::Profile p;
        if(change==0)p.hop_samples=601;if(change==1)p.sample_rate=48000;if(change==2)p.fft_size=2048;
        if(change==3)p.periodic=false;if(change==4)p.window_function="hamming";if(change==5)ports.magnitude=ports.power;
        const auto nodes=b.graph.nodes.size(),edges=b.graph.edges.size();bool rejected=false;
        try{essentia_adapted::append(b,ports,p);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected && b.graph.nodes.size()==nodes && b.graph.edges.size()==edges,"physical/profile/wrong-port mismatch is rejected before graph mutation");
    }
    rhythm_frontend::Profile p;p.grid_refresh_seconds=.1;essentia_adapted::Options o;o.context_seconds=2;o.legacy_period_seconds=2;o.pulse_window_seconds=1;
    Fixture f(true,p,o);f.run(4096+11*600,97);
    check(f.seen.features==12 && f.seen.pcm_publications==2 && f.seen.pcm_snapshot_samples==10696,"independent refresh accepts matched physical profile with exact current PCM coverage");
}
void set_parameter(NumericProcessingGraph& graph,NodeId id,std::string_view key,NumericLiteral value) {
    auto n=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& node){return node.id==id;});check(n!=graph.nodes.end(),"parameter target exists");
    auto& settings=std::get<TransformProcessingParameters>(n->parameters).values;
    const auto found=std::find_if(settings.begin(),settings.end(),[&](const auto& entry){return entry.key==key;});
    if(found==settings.end())settings.push_back({std::string(key),value});else found->value=value;
}
Status prepare_probe(const NumericProcessingGraph& graph) {
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    return PreparedGraph::prepare_numeric(graph,profile(),plan,context);
}
void check_legacy_bounds(const NumericProcessingGraph& original,NodeId id,NumericLiteral low,NumericLiteral high,bool accepted) {
    auto graph=original;
    set_parameter(graph,id,"minimum_bpm",low);set_parameter(graph,id,"maximum_bpm",high);
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    const auto result=PreparedGraph::prepare_numeric(graph,profile(),plan,context);
    check((result==Status::ok)==accepted,"Legacy admission preserves original literal integrality and source range");
    if(!accepted)check(!plan && !context,"failed cold Legacy admission publishes no partial prepared state");
}
void legacy_invalid_literals(const NumericProcessingGraph& original,NodeId id) {
    const NumericLiteral invalid[]{
        100.00000001,99.99999999,139.99999999,140.00000001,100.5,
        std::nextafter(100.,0.),std::nextafter(100.,INFINITY),
        std::nextafter(140.,0.),std::nextafter(140.,INFINITY),
        std::nextafter(100.f,0.f),std::nextafter(100.f,INFINITY),
        std::nextafter(140.f,0.f),std::nextafter(140.f,INFINITY),
        std::numeric_limits<double>::denorm_min(),-std::numeric_limits<double>::denorm_min(),
        std::numeric_limits<float>::denorm_min(),-std::numeric_limits<float>::denorm_min(),
        -1.,-1.f,std::int64_t{-1},std::numeric_limits<std::int64_t>::min(),
        std::numeric_limits<std::int64_t>::max(),std::numeric_limits<std::uint64_t>::max(),
        double(INT_MAX),double(INT_MAX)+1,std::nextafter(double(INT_MAX),0.),
        std::nextafter(double(INT_MAX),INFINITY),float(INT_MAX),
        std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity(),
        std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
    for(const auto& literal:invalid){
        check_legacy_bounds(original,id,literal,140.,false);
        check_legacy_bounds(original,id,100.,literal,false);
    }
}
void legacy_precision_cases() {
    Fixture source(true);
    for(NodeId id:{20053,20057,20061}){
        legacy_invalid_literals(source.graph,id);
        for(const auto bounds:{std::array<NumericLiteral,2>{std::int64_t{100},std::int64_t{140}},
            {std::uint64_t{100},std::uint64_t{140}},{100.f,140.f},{100.,140.}})
            check_legacy_bounds(source.graph,id,bounds[0],bounds[1],true);
        for(const auto bounds:{std::array<NumericLiteral,2>{std::int64_t{40},std::uint64_t{208}},
            {40.f,208.},{40.,208.f},{40.,250.}})
            check_legacy_bounds(source.graph,id,bounds[0],bounds[1],true);
    }
    std::fprintf(stderr,"Legacy exact literals layouts11/3/8: 204 rejected bound cases, 24 accepted integral/range cases PASS\n");
}

void legacy_parameter_cases() {
    Fixture source(true);const auto original=source.graph;
    for(NodeId id:{20053,20057,20061}){
        for(const auto bounds:{std::array<double,2>{220,180},{39,208},{181,208},{40,59},{40,251},{100,119},{80.5,180},{NAN,180}}){
            auto graph=original;set_parameter(graph,id,"minimum_bpm",NumericLiteral{bounds[0]});set_parameter(graph,id,"maximum_bpm",NumericLiteral{bounds[1]});
            check(prepare_probe(graph)!=Status::ok,"every Legacy layout rejects invalid/fractional/nonfinite tempo bounds cold");
        }
        for(const auto setting:{std::pair{"maximum_ticks",0.},std::pair{"maximum_matches",0.},std::pair{"period_seconds",0.},std::pair{"update_seconds",0.}}){
            auto graph=original;set_parameter(graph,id,setting.first,NumericLiteral{setting.second});
            check(prepare_probe(graph)!=Status::ok,"all exposed Legacy duration/capacity controls participate in admission");
        }
    }
    essentia_adapted::Options o;o.context_seconds=4;o.legacy_period_seconds=4;o.pulse_window_seconds=3;Fixture tuned(false,{},o);
    for(NodeId id:{20053,20057,20061}){set_parameter(tuned.graph,id,"minimum_bpm",NumericLiteral{140.});set_parameter(tuned.graph,id,"maximum_bpm",NumericLiteral{200.});}
    check(PreparedGraph::prepare_numeric(tuned.graph,tuned.runtime_profile,tuned.plan,tuned.context)==Status::ok,"valid non-default integral numeric Legacy bounds prepare");
    tuned.run(36000*6+137,97);require_all(tuned);
    std::fprintf(stderr,"Legacy search140..200 raw %.5f %.5f %.5f\n",double(tuned.seen.legacy_bpm[0]),double(tuned.seen.legacy_bpm[1]),double(tuned.seen.legacy_bpm[2]));
    for(float bpm:tuned.seen.legacy_bpm)check(bpm==0,"valid excluded-tempo Legacy range changes actual results to no_result");
    Fixture accepted(false,{},o);
    for(NodeId id:{20053,20057,20061}){set_parameter(accepted.graph,id,"minimum_bpm",NumericLiteral{100.});set_parameter(accepted.graph,id,"maximum_bpm",NumericLiteral{140.});}
    check(PreparedGraph::prepare_numeric(accepted.graph,accepted.runtime_profile,accepted.plan,accepted.context)==Status::ok,"valid non-default matched Legacy bounds prepare");
    accepted.run(36000*6+137,4096);require_all(accepted);
    for(float bpm:accepted.seen.legacy_bpm)check(bpm>0 && std::abs(bpm-120)<6,"valid custom Legacy bounds still produce actual supported detections");
    std::fprintf(stderr,"Legacy custom100..140 detections %.5f %.5f %.5f PASS\n",double(accepted.seen.legacy_bpm[0]),double(accepted.seen.legacy_bpm[1]),double(accepted.seen.legacy_bpm[2]));
    std::fprintf(stderr,"Legacy custom140..200 raw layouts11/3/8 %.5f %.5f %.5f PASS\n",double(tuned.seen.legacy_bpm[0]),double(tuned.seen.legacy_bpm[1]),double(tuned.seen.legacy_bpm[2]));
}
void enable_pcm_watch(Fixture& f) {
    const auto count=f.geometry.fft_size+(f.seen.context_frames-1)*f.geometry.hop_samples;
    f.seen.reference_capacity=count;
    f.seen.reference_pcm.resize(count+f.seen.source_frames.size()*f.geometry.hop_samples);
}
void clone_fixture(Fixture& target,const Fixture& source) {
    target.plan=source.plan;target.runtime_profile=source.runtime_profile;target.context=std::make_unique<RuntimeContext>(*source.context);
    target.seen=source.seen;
    target.position=source.position;target.sequence=source.sequence;target.epoch=source.epoch;target.producer_epoch=source.producer_epoch;target.generation=source.generation;
}
void prepared_feature_copy_case() {
    Fixture f(true);const auto& graph=*f.plan->numeric_definition();
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==20000;});check(node!=graph.nodes.end(),"prepared feature descriptor exists");
    ResolvedProcessingNode resolved;check(bool(resolve_processing_node(*node,f.runtime_profile.admission,resolved)),"prepared feature descriptor resolves");
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    check(f.runtime_profile.operation_factory->describe(numeric_operation_node_view(resolved),descriptor)==Status::ok,"own feature descriptor describes through existing factory");
    std::unique_ptr<PreparedNumericOperation> a,b;
    const auto operation_profile=numeric_operation_profile(f.runtime_profile);
    check(f.runtime_profile.operation_factory->prepare(descriptor,operation_profile,a)==Status::ok &&
        f.runtime_profile.operation_factory->prepare(descriptor,operation_profile,b)==Status::ok,"matching feature states allocate on cold path");
    const auto before=allocations;const auto status=b->copy_state_from(*a);
    check(status==Status::ok && allocations==before,"compatible feature state copy uses prepared capacity without allocation");
}
void require_equal_signatures(const Seen& first,const Seen& second,const char* message) {
    for(std::size_t index=0;index<first.signatures.size();++index){
        const auto expected=first.signatures[index],actual=second.signatures[index];
        if(expected!=actual)std::fprintf(stderr,"Adapted Essentia payload mismatch node=%zu port=%zu expected=%016llx actual=%016llx\n",
            20000+index/16,index%16,static_cast<unsigned long long>(expected),static_cast<unsigned long long>(actual));
        check(expected==actual,message);
    }
}

void pcm_state_cases() {
    essentia_adapted::Options o;o.context_seconds=2;o.legacy_period_seconds=2;o.pulse_window_seconds=1;
    Fixture f(false,{},o),control(false,{},o);enable_pcm_watch(f);
    f.run(36000*2+137,97);clone_fixture(control,f);
    f.run(36000,97);control.run(36000,4096);
    require_equal_signatures(f.seen,control.seen,"context clone preserves PCM ring/cadence and all numerical outputs across packet partitions");
    clone_fixture(control,f);
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(f.graph,f.runtime_profile,next,context,f.plan.get(),f.context.get())==Status::ok,"compatible Apply prepares retained complete family state");
    f.plan=std::move(next);f.context=std::move(context);
    f.run(36000,97);control.run(36000,4096);
    for(std::size_t i=0;i<f.seen.signatures.size();++i){const bool revised=i/16==113 && (i%16==0 || i%16==2 || i%16==4 || i%16==5);
        if(!revised)check(f.seen.signatures[i]==control.seen.signatures[i],"Apply retains continuing outputs; four Novelty histogram ports have declared reset/revision");}
    check(f.seen.errors==0 && f.seen.counts[113]==control.seen.counts[113] && f.seen.counts[113]>0,"resettable Novelty histogram remains active, available and error-free across Apply");
    ++f.producer_epoch;f.position=0;f.run(4096+11*600,97);
    check(f.seen.reference_count==10696 && f.seen.pcm_snapshot_samples==10696,"producer reset discards pre-reset PCM from current snapshot");
    f.plan->clear_ingress(1,*f.context);f.seen.session_features=0;f.seen.reference_count=f.seen.reference_end=0;
    f.run(4095,97);f.unavailable(1);f.run(23*600,97);
    check(f.seen.reference_count==17896 && f.seen.pcm_snapshot_samples==17896,"explicit clear/unavailable/provider recovery retain only current actual and typed-zero PCM");
    std::puts("PCM full continuity/wrap/causal snapshots/clone/Apply/reset/unavailable/provider recovery PASS");
}

void pcm_cadence_cases() {
    essentia_adapted::Options o;o.context_seconds=2;o.legacy_period_seconds=2;o.pulse_window_seconds=1;Fixture f(true,{},o);
    f.run(36000*2,97);
    check(f.seen.features==114 && f.seen.pcm_publications==9 && f.seen.pcm_empty==105 && f.seen.pcm_elements==355464,"two-second PCM workload materializes only nine selected snapshots, never114 whole contexts");
    check(f.seen.counts[70]==9,"cadenced PCM downstream publication count matches materialization");
    std::fprintf(stderr,"PCM cadence2s frames=%zu materializations=%zu empty=%zu copied_floats=%zu bytes=%zu PASS\n",f.seen.features,f.seen.pcm_publications,f.seen.pcm_empty,f.seen.pcm_elements,4*f.seen.pcm_elements);
}

void pulse_contract_cases() {
    Fixture f(true);
    const auto diagnostic=f.plan->port_contract(20086,PortDirection::Output,3);
    check(diagnostic && std::get<NumericContract>(*diagnostic).dtype==DType::Float32 &&
        std::get<NumericContract>(*diagnostic).shape.extents[0]==ExtentBounds{6,6},"new diagnostic port has exact six-value Float32 contract");
    auto found=std::find_if(f.graph.nodes.begin(),f.graph.nodes.end(),[](const auto& n){return n.id==20086;});
    check(found!=f.graph.nodes.end() && found->outputs.size()==4,"factory creates explicit diagnostic arity");
    found->outputs.resize(3);
    check(PreparedGraph::prepare_numeric(f.graph,profile(),f.plan,f.context)==Status::ok,"previous three-output descriptor remains compatible");
    check(!f.plan->port_contract(20086,PortDirection::Output,3),"legacy arity exposes no invented diagnostic port");
    f.run(4096+11*600,97);
    check(f.seen.counts[86]>0 && f.seen.errors==0,"legacy three-output Pulse executes real composed graph");
    found->outputs.resize(2);ResolvedProcessingNode resolved;
    check(bool(resolve_processing_node(*found,profile().admission,resolved)),"malformed arity still resolves generic descriptor for family assessment");
    const auto runtime_profile=profile();const auto caps=PreparedGraph::numeric_capabilities(runtime_profile);
    check(!caps.query(caps.context,resolved,caps.profile).supported,"wrong two-output descriptor rejected by complete family contract");
}

void pulse_scale_cases() {
    std::array<float,15> source{},canonical{};
    check(pulse_onset_filter_coefficients(0,source) && pulse_onset_filter_coefficients(percival_source_frame_rate,canonical) && source==canonical,"original and explicit source-rate FIR retain exact coefficients");
    for(float rate:{36.f,48.f,60.f,36000.f/601.f,120.f}){
        std::vector<float> taps(pulse_onset_filter_taps(rate));
        check(pulse_onset_filter_coefficients(rate,taps),"physical FIR coefficient sampling");
        float sum=0;for(std::size_t i=0;i<taps.size();++i){sum+=taps[i];check(taps[i]>=0 && std::abs(taps[i]-taps[taps.size()-1-i])<1e-6f,"adapted FIR is symmetric and finite");}
        check(std::abs(sum-1)<1e-6f,"physical FIR retains source DC gain");
        const float delay=float(taps.size()/2)/rate,source_delay=7/percival_source_frame_rate;
        check(std::abs(delay-source_delay)<=.5f/rate,"causal FIR center quantization is bounded by half an actual frame");
        std::fprintf(stderr,"FIR scale rate=%.7g taps=%zu delay=%.7g source_delay=%.7g seconds\n",double(rate),taps.size(),double(delay),double(source_delay));
    }
    check(!pulse_onset_filter_taps(NAN) && !pulse_onset_filter_taps(-1),"invalid FIR clocks rejected");
    constexpr std::array<float,15> expected{
        .00933978f,.01521148f,.03163891f,.05607187f,.08390299f,.10948195f,.12742038f,
        .13386527f,.12742038f,.10948195f,.08390299f,.05607187f,.03163891f,.01521148f,.00933978f};
    check(canonical==expected,"explicit FIR preserves pinned Percival source taps exactly");
    dsp_kernels::PreparedRecursiveFilter filter;
    constexpr std::array<float,15> denominator{1.f};
    check(filter.prepare(canonical,denominator,dsp_kernels::SubnormalStatePolicy::FlushAfterFirst),"prepare explicit source FIR");
    const auto before=allocations;
    for(std::size_t i=0;i<expected.size();++i){
        float output=0;
        check(filter.process(i==0?1.f:0.f,output) && output==expected[i],"explicit source FIR impulse response is bit-exact");
    }
    check(allocations==before,"prepared source FIR allocates no hot memory");
}

void configuration_cases() {
    AdaptedEssentiaConfig c;c.hop_samples=1000;c.mel_bands=24;c.mel_low_hz=120;c.mel_high_hz=6000;
    c.erb={36000,100,16000,1,32};c.information_high_hz=9000;
    std::size_t feature_bytes=0,rate_bytes=0,pulse_bytes=0,legacy_bytes=0;
    const auto before=allocations;
    check(PreparedAdaptedEssentiaFeatures::storage_bytes(c,feature_bytes) &&
        PreparedAdaptedOnsetRate::storage_bytes(480,60,rate_bytes) &&
        PreparedAdaptedPulseTempo::storage_bytes(360,60,50,210,pulse_bytes) &&
        PreparedAdaptedLegacyRhythm::storage_bytes(480,{},legacy_bytes),"all adapted resource queries accept explicit bounded controls");
    check(allocations==before && feature_bytes && rate_bytes && pulse_bytes && legacy_bytes,"resource queries allocate no heap");
    PreparedAdaptedEssentiaFeatures features;check(features.prepare(c) && features.workspace_bytes()<=feature_bytes,"custom Mel ERB information controls fit queried resources");
    std::vector<float> magnitude(2049),phase(2049);magnitude[100]=1;
    check(features.process(magnitude,phase) && features.erb().size()==32,"custom filters execute actual full spectrum");
    c.information_high_hz=18001;check(!features.prepare(c),"information band above actual Nyquist rejected");
    c.information_high_hz=9000;c.erb.high_hz=18001;check(!features.prepare(c),"ERB band above actual Nyquist rejected");
    c.erb.high_hz=16000;c.mel_high_hz=NAN;check(!features.prepare(c),"nonfinite Mel configuration rejected");
    for(double seconds:{0.,-1.,double(NAN)}){
        essentia_adapted::Options o;o.context_seconds=seconds;bool rejected=false;
        try{static_cast<void>(essentia_adapted::example({},o));}catch(const std::exception&){rejected=true;}
        check(rejected,"invalid context cannot silently substitute a profile");
    }
    essentia_adapted::Options o;o.diagnostics=false;o.tempo_helpers=false;
    const auto graph=essentia_adapted::example({},o);
    check(std::none_of(graph.graph.nodes.begin(),graph.graph.nodes.end(),[](const auto& n){return n.kind=="EssentiaSharedDanceability" || n.kind=="EssentiaAdaptedFixedTempo";}),"optional diagnostics/helpers are independent explicit composition controls");
}

void core_cases() {
    AdaptedEssentiaConfig c;PreparedAdaptedEssentiaFeatures features;
    std::size_t bytes=0;check(PreparedAdaptedEssentiaFeatures::storage_bytes(c,bytes) && features.prepare(c) && features.workspace_bytes()<=bytes,"pure resource query matches 36k4096 prepared features");
    std::vector<float> magnitude(2049),phase(2049);magnitude[2048]=2;
    check(features.process(magnitude,phase) && features.odfs().size()==4,"full2049 includes Nyquist");
    check(!features.trajectory_available(),"trajectory startup is explicitly unavailable");
    check(features.process(magnitude,phase) && features.process(magnitude,phase) && features.trajectory_available(),"trajectory real two-frame context");
    features.reset();check(features.process(magnitude,phase) && !features.trajectory_available(),"reset clears temporal feature histories");
    magnitude[20]=NAN;check(!features.process(magnitude,phase) && features.odfs().empty(),"invalid frame invalidates feature output");
    c.sample_rate=48000;c.fft_size=2048;c.hop_samples=800;c.erb.sample_rate=48000;c.erb.high_hz=24000;
    check(features.prepare(c),"actual non-source Fs,N,hop preparation");magnitude.assign(1025,0);phase.assign(1025,0);
    check(features.process(magnitude,phase),"alternate geometry actually processes1025 bins");
    std::vector<float> onset(480);for(std::size_t i=0;i<onset.size();i+=30)onset[i]=1;
    PreparedAdaptedPulseTempo pulse;check(pulse.prepare(360,12,60) && pulse.process(onset),"Percival from explicit60Hz ODF");
    check(pulse.result().bpm>50 && pulse.result().bpm<220,"120 BPM impulse train gives finite classical tempo");
    Rows rows;rows.values.resize(960);for(std::size_t i=0;i<480;++i)rows.values[2*i]=rows.values[2*i+1]=onset[i];
    PreparedAdaptedOnsetRate rate;check(rate.prepare(480,60) && rate.process({&rows,Rows::read},480,false,288000,36000),"standard rate uses actual36000Hz PCM duration");
    check(rate.duration_seconds()==8,"standard duration is8 seconds");
    check(rate.process({&rows,Rows::read},480,true,1,36000) && rate.duration_seconds()==8,"streaming duration uses actual480/60 grid");
    check(!rate.process({&rows,Rows::read},480,false,0,36000) && rate.times().empty(),"empty standard duration is unavailable");
}
void stream_cases() {
    Fixture tones;tones.run(36000*10);require_all(tones);
    check(std::abs(tones.seen.degara-120)<4.8f && std::abs(tones.seen.multi-120)<4.8f && std::abs(tones.seen.pulse-120)<4.8f,"default120BPM strict positive control");
    std::fprintf(stderr,"adapted known120BPM tones8: frames=%zu Degara=%.4f Multi=%.4f Percival=%.4f\n",tones.seen.features,double(tones.seen.degara),double(tones.seen.multi),double(tones.seen.pulse));
    Fixture silence(true);silence.run(36000*8+4096);require_all(silence);
    if(silence.seen.degara!=0 || silence.seen.multi!=0 || silence.seen.pulse!=0)
        std::fprintf(stderr,"silence Degara %.8f Multi %.8f Percival %.8f\n",double(silence.seen.degara),double(silence.seen.multi),double(silence.seen.pulse));
    check(silence.seen.degara==0 && silence.seen.multi==0 && silence.seen.pulse==0,"silence gives available empty/no-result summaries");
    Fixture gap(true);gap.run(1000);check(gap.seen.features==0,"short stream has no fabricated Fourier/feature frame");
    gap.position=20000;gap.feed(3000,true);check(gap.seen.features==0,"gap discards old incomplete frame");gap.feed(1096);check(gap.seen.features==1,"gap builds real4096 post-gap samples");
    gap.epoch=2;gap.position=0;gap.feed(1000);check(gap.seen.features==1,"new epoch discards previous partial state");
}
void profiles() {
    rhythm_frontend::Profile p;p.sample_rate=48000;p.fft_size=2048;p.hop_samples=800;
    essentia_adapted::Options o;o.context_seconds=6;o.pulse_window_seconds=4;o.legacy_period_seconds=4;
    Fixture alternate(false,p,o);alternate.run(48000*8+137);require_all(alternate);
    std::fprintf(stderr,"adapted whole-family profile48000/2048/800: frames=%zu Degara=%.4f Multi=%.4f Percival=%.4f\n",alternate.seen.features,double(alternate.seen.degara),double(alternate.seen.multi),double(alternate.seen.pulse));
    p={};p.hop_samples=300;o.context_seconds=4;o.pulse_window_seconds=3;
    Fixture fast(false,p,o);fast.run(36000*6+137);require_all(fast);
    std::fprintf(stderr,"adapted whole-family profile36000/4096/300: frames=%zu Degara=%.4f Multi=%.4f Percival=%.4f\n",fast.seen.features,double(fast.seen.degara),double(fast.seen.multi),double(fast.seen.pulse));
}
void compare_partitions(rhythm_frontend::Profile p,std::uint32_t native_rate,const char* label) {
    essentia_adapted::Options o;o.context_seconds=4;o.legacy_period_seconds=4;o.pulse_window_seconds=3;
    Fixture small(false,p,o,native_rate),large(false,p,o,native_rate);
    const auto samples=std::size_t(native_rate)*6+137;
    small.run(samples,97);large.run(samples,4096);
    require_all(small);require_all(large);
    const auto memory=small.plan->memory_requirements();const auto admitted=small.plan->numeric_admission();
    check(admitted && admitted->peak_bytes<=profile().resources.max_peak_bytes,"whole adapted profile obeys admitted resource ceiling");
    std::fprintf(stderr,"resources %s state=%zu buffers=%zu scratch=%zu admitted_peak=%zu bytes\n",label,memory.state_bytes,memory.buffer_bytes,memory.scratch_bytes,admitted->peak_bytes);
    check(small.seen.counts==large.seen.counts,"packet partition preserves every family publication count");
    require_equal_signatures(small.seen,large.seen,"all current stage payloads are bit-identical for97/4096 partitions and their observed prefixes");
    std::fprintf(stderr,"quality %s Degara=%.4f Multi=%.4f Percival=%.4f\n",label,double(small.seen.degara),double(small.seen.multi),double(small.seen.pulse));
    check(std::abs(small.seen.degara-120)<4.8f && std::abs(small.seen.multi-120)<4.8f,"known120BPM strict Degara/Multi control on actual shared profile");
    const auto& d=small.seen.pulse_diagnostics;
    std::fprintf(stderr,"Percival scale rate=%.7g window_frames=%u FIR_taps=%zu canonical_rate=%.7g lag=%.4f raw_bpm=%.4f multiplier=%.4f features=[%.7g %.7g %.7g]\n",double(p.sample_rate)/p.hop_samples,rhythm_frontend::frames_for_seconds(o.pulse_window_seconds,p),pulse_onset_filter_taps(float(p.sample_rate)/p.hop_samples),double(percival_source_frame_rate),double(d[2]),double(d[0]),double(d[1]),double(d[3]),double(d[4]),double(d[5]));
    const auto pulse_error=std::abs(small.seen.pulse-120);
    check(pulse_error<4.8f,"rate-correct Percival passes strict120BPM control; octave metric is reported separately");
    const auto octave_error=std::min({pulse_error,std::abs(small.seen.pulse-60),std::abs(small.seen.pulse-240)});
    check(octave_error<4.8f,"Percival positive control retains known rhythm under octave-tolerant metric");
    std::fprintf(stderr,"Percival quality strict_abs_error=%.4f octave_abs_error=%.4f (raw output unchanged)\n",double(pulse_error),double(octave_error));
    std::fprintf(stderr,"adapted partition/prefix %s: frames=%zu ready=%zu Degara=%.4f Multi=%.4f Percival=%.4f Legacy11/3/8=%.4f/%.4f/%.4f trajectory_events=%zu PASS\n",label,small.seen.features,small.seen.ready,double(small.seen.degara),double(small.seen.multi),double(small.seen.pulse),double(small.seen.legacy_bpm[0]),double(small.seen.legacy_bpm[1]),double(small.seen.legacy_bpm[2]),small.seen.trajectory_events);
}
void extended_profiles() {
    rhythm_frontend::Profile p;p.hop_samples=601;
    compare_partitions(p,36000,"36000/4096/hop601");
    p.hop_samples=1000;compare_partitions(p,36000,"36000/4096/1000 36Hz");
    p.hop_samples=750;compare_partitions(p,36000,"36000/4096/750 48Hz");
    p={};compare_partitions(p,48000,"48000->36000 Q15/4096/hop600");
}
void current_boundaries() {
    Fixture f(true);f.empty();f.run(24000);
    constexpr std::size_t covered=4096+11*600;
    for(unsigned boundary=0;boundary<3;++boundary){
        if(boundary==0)++f.producer_epoch;
        if(boundary==1)++f.generation;
        f.position=boundary==2?200000:0;f.feed(97,boundary==2);f.empty();f.run(covered-97,97);
        check(f.seen.session_features==12 && f.seen.pulse_history_rows==12,"producer/generation/gap reset every adapted family context");
        check(f.seen.standard_duration==float(covered)/36000.f && f.seen.streaming_duration==12.f/60.f,"fresh boundary retains exact current covered interval");
    }
    std::fprintf(stderr,"adapted producer/generation/gap + before-first-window empty metadata PASS\n");
}
void availability_boundary() {
    Fixture f(true);f.run(24000);
    const auto cleared=f.plan->clear_ingress(1,*f.context);
    check(std::find(cleared.begin(),cleared.end(),20010)!=cleared.end(),"clear_ingress resets composed family histories");
    f.seen.session_features=0;f.empty();f.run(4095,97);f.empty();const auto before=f.seen.features;f.unavailable(1);
    check(f.seen.features==before+1,"known-clock typed zero completes exactly one4095+1 window");
    DataFrameView history;std::uint64_t filled=0;
    check(f.plan->history(20010,0,*f.context,history,&filled)==Status::ok && filled==1 && history.stamp.available &&
        history.stamp.producer_epoch==f.producer_epoch && history.stamp.generation==f.generation,"typed silence has available current-lineage numeric history");
    f.run(23*600,97);
    check(f.seen.features>before && f.seen.errors==0 && f.seen.pulse_history_rows==f.seen.session_features,"unavailable boundary recovers all actual family paths without stale history");
    check(f.seen.standard_duration==float(4096+23*600)/36000.f && f.seen.streaming_duration==24.f/60.f,"recovery snapshots retain exact current coverage");
    std::fprintf(stderr,"adapted clear_ingress4095 + unavailable1 + recovery PASS\n");
}

void eof_and_epoch() {
    Fixture short_eof(true);constexpr std::size_t covered=4096+11*600;
    short_eof.run(covered+137);check(short_eof.seen.features==12,"incomplete EOF never creates future STFT evidence");
    check(short_eof.seen.ready==0 && short_eof.seen.no_result>0,"short EOF has available no_result rather than unavailable method");
    check(short_eof.seen.standard_duration==float(covered)/36000.f && short_eof.seen.streaming_duration==12.f/60.f,"EOF durations retain only real covered PCM/observed ODF frames");
    check(short_eof.seen.degara==0 && short_eof.seen.multi==0 && short_eof.seen.agreement_count==0,"warmup emits available empty summaries");
    std::fprintf(stderr,"adapted short EOF: frames=%zu standard_duration=%.7g streaming_duration=%.7g pending_samples=137 PASS\n",short_eof.seen.features,double(short_eof.seen.standard_duration),double(short_eof.seen.streaming_duration));
    Fixture epoch(true);epoch.run(36000*2);epoch.epoch=2;epoch.position=0;epoch.run(covered);
    check(epoch.seen.standard_duration==float(covered)/36000.f && epoch.seen.streaming_duration==12.f/60.f,"producer epoch clears ALL family histories before first refresh");
}
}
void* operator new(std::size_t bytes){++allocations;if(void* p=std::malloc(bytes?bytes:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void review_fix_cases() {
    prepared_feature_copy_case();squared_projection_cases();physical_match_cases();legacy_precision_cases();legacy_parameter_cases();pcm_cadence_cases();pcm_state_cases();
}
void configuration_suite() {pulse_contract_cases();pulse_scale_cases();configuration_cases();}
void extended_suite() {extended_profiles();current_boundaries();}
bool run_selected(std::string_view argument) {
    using Test=void (*)();
    const std::pair<std::string_view,Test> cases[]{
        {"--copy-only",prepared_feature_copy_case},{"--square-only",squared_projection_cases},{"--pcm-state-only",pcm_state_cases},
        {"--legacy-precision-only",legacy_precision_cases},{"--legacy-bounds-only",legacy_parameter_cases},{"--pcm-cadence-only",pcm_cadence_cases},{"--review-fixes-only",review_fix_cases},
        {"--epoch-only",eof_and_epoch},{"--extended-only",extended_suite},{"--availability-only",availability_boundary},
        {"--48hz-only",[]{rhythm_frontend::Profile p;p.hop_samples=750;compare_partitions(p,36000,"36000/4096/750 48Hz");}},
        {"--36hz-only",[]{rhythm_frontend::Profile p;p.hop_samples=1000;compare_partitions(p,36000,"36000/4096/1000 36Hz");}},
        {"--configuration-only",configuration_suite},{"--resample-only",[]{compare_partitions({},48000,"48000->36000 Q15/4096/hop600");}},
        {"--boundaries-only",current_boundaries}};
    for(const auto& [name,test]:cases)if(name==argument){test();return true;}
    return false;
}

int main(int argc,char** argv){
    if(argc==2){check(run_selected(argv[1]),"known scoped test mode");return 0;}
    review_fix_cases();configuration_suite();core_cases();stream_cases();profiles();extended_profiles();eof_and_epoch();current_boundaries();availability_boundary();
    std::puts("Essentia adapted classical pipeline PASS");
}
