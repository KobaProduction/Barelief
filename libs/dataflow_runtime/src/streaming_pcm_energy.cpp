#include "streaming_pcm_energy.h"
#include "streaming_alternate_grid.h"
#include "streaming_selected_tempo.h"
#include "preparation_support.h"
#include <domain/music/contracts.h>
#include <algorithm>
#include <array>
#include <vector>

namespace dataflow_runtime {
namespace detail {
StreamingPcmEnergy::StreamingPcmEnergy(StreamingPcmEnergyBinding binding,Storage storage):binding_(binding) {
    if(storage==Storage::Timed)timed_rows_=std::make_unique<TimedRows>();
    else capture_rows_=std::make_unique<CaptureRows>();
    input_.policy=binding.policy;
}
std::size_t StreamingPcmEnergy::storage_bytes(Storage storage) noexcept {
    return sizeof(StreamingPcmEnergy)+(storage==Storage::Timed?sizeof(TimedRows):sizeof(CaptureRows));
}
std::size_t StreamingPcmEnergy::owned_bytes() const noexcept {
    return storage_bytes(timed_rows_?Storage::Timed:Storage::SampleRelative);
}
std::optional<std::uint64_t> StreamingPcmEnergy::capture_end(const signal_contracts::FrameStamp& stamp) noexcept {
    if(!stamp.available || !stamp.has_sample_interval || !stamp.producer_epoch || !stamp.generation ||
        stamp.sample_begin<0 || stamp.timestamp_ticks!=stamp.sample_begin || !stamp.sample_count ||
        stamp.sample_count>std::uint64_t(INT64_MAX-stamp.sample_begin))return {};
    return std::uint64_t(stamp.sample_begin)+stamp.sample_count;
}
namespace {
bool same_capture(const signal_contracts::FrameStamp& a,const signal_contracts::FrameStamp& b) noexcept {
    return a.epoch==b.epoch && a.graph_revision==b.graph_revision &&
        a.generation==b.generation && a.producer_epoch==b.producer_epoch;
}
}
AcceptedLoopbackPcm StreamingPcmEnergy::accept_capture(const signal_contracts::FrameStamp& stamp,
    std::uint64_t ticket,bool captured) noexcept {
    if(!capture_rows_)return {};
    const auto end=captured?capture_end(stamp):std::nullopt;
    if(!end){capture_={};return {};}
    if(!capture_.segment || stamp.discontinuity || std::uint64_t(stamp.sample_begin)!=capture_.end ||
        !same_capture(stamp,latest_capture_))capture_={ticket,std::uint64_t(stamp.sample_begin),*end};
    capture_.end=*end;
    latest_capture_=stamp;latest_capture_.stream_id={};
    return capture_;
}
void StreamingPcmEnergy::observe_capture(const NumericPortFrameView& event,AcceptedLoopbackPcm source,
    std::uint64_t ticket,std::uint64_t invocation) noexcept {
    if(!capture_rows_ || !source.segment || source.segment!=capture_.segment || event.status!=signal_contracts::Status::ok)return;
    const auto& stamp=event.frame.stamp;
    const auto end=capture_end(stamp);
    if(!end || !same_capture(stamp,latest_capture_) || stamp.sample_count!=block || *end>source.end ||
        std::uint64_t(stamp.sample_begin)<source.begin)return;
    const auto energy=read_energy(event.frame);
    if(!capture_rms_lattice(source,std::uint64_t(stamp.sample_begin),*end,bool(energy)))return;
    auto& row=(*capture_rows_)[((*end-capture_rms_begin_)/block-1)%capacity];
    row=energy?CaptureRow{*end,invocation,*energy,source.segment,ticket}:CaptureRow{};
}
bool StreamingPcmEnergy::capture_rms_lattice(AcceptedLoopbackPcm source,std::uint64_t begin,std::uint64_t end,bool available) noexcept {
    if(capture_rms_segment_!=source.segment){
        if(!available)return false;
        capture_rms_segment_=source.segment;
        // A compatible Apply can retain the framer's lattice across owner preparation.
        capture_rms_begin_=begin;
    }
    return end>capture_rms_begin_ && (end-capture_rms_begin_)%block==0;
}
const dsp_kernels::rhythm::SampleRelativeEnergyPhaseInput* StreamingPcmEnergy::freeze_capture(
    const signal_contracts::FrameStamp& observation,AcceptedLoopbackPcm source,std::uint64_t ticket) noexcept {
    if(!capture_rows_ || !source.segment || source.segment!=capture_.segment || source.segment!=capture_rms_segment_ ||
        source.end<=capture_rms_begin_ || !same_capture(observation,latest_capture_))return nullptr;
    auto end=(source.end-capture_rms_begin_)/block;
    const auto matching=[&](std::uint64_t slot){
        const auto& row=(*capture_rows_)[slot%capacity];
        return row.capture_segment==source.segment && row.capture_ticket<=ticket && row.end==capture_rms_begin_+(slot+1)*block;
    };
    if(end && !matching(end-1))--end;
    auto first=end;
    while(first && end-first<capacity && matching(first-1))--first;
    if(end-first<4)return nullptr;
    materialize_capture(first,end);
    sample_input_={materialized_window(first,end),capture_rms_begin_+first*block,capture_rms_begin_+end*block,
        source.end,observation.epoch,capture_rms_begin_,source.segment,(*capture_rows_)[(end-1)%capacity].invocation,
        binding_.policy,materialized_blocks_};
    return &sample_input_;
}
void StreamingPcmEnergy::materialize_capture(std::uint64_t first,std::uint64_t end) noexcept {
    for(auto at=first;at<end;++at){
        const auto& row=(*capture_rows_)[at%capacity];
        materialize(at,row.energy,row.invocation);
    }
}
}
namespace {
namespace rhythm=dsp_kernels::rhythm;
using namespace domain;
using namespace signal_contracts;
using Unavailable=StreamingPcmEnergyUnavailable;

bool has_energy_leases(const rhythm::TimingPolicy& timing) noexcept {
    using rhythm::Primitive;
    constexpr std::array required{Primitive::OnsetFusion,Primitive::IOIGroup,Primitive::CachedACF,Primitive::AnchorSubdivision};
    return std::ranges::all_of(required,[&](auto primitive){
        const auto lease=timing.leases[unsigned(primitive)];
        return lease && *lease>0;
    });
}
const ConfiguredProcessingNode* node(const NumericProcessingGraph& graph,NodeId id) noexcept {
    const auto found=std::ranges::find(graph.nodes,id,&ConfiguredProcessingNode::id);
    return found!=graph.nodes.end() && found->enabled?&*found:nullptr;
}
const Edge* input_edge(const NumericProcessingGraph& graph,NodeId id,PortId port=0) noexcept {
    const Edge* input=nullptr;
    for(const auto& edge:graph.edges){
        if(edge.to!=id || edge.input_port!=port)continue;
        if(input)return nullptr;
        input=&edge;
    }
    return input;
}
ResolvedProcessingNode parameters(const ConfiguredProcessingNode& node) noexcept {
    ResolvedProcessingNode result;
    result.kind=node.kind;result.parameters=&node.parameters;
    return result;
}
bool parameter_is(const ConfiguredProcessingNode& node,std::string_view key,double expected) noexcept {
    double value=0;
    return detail::numeric_parameter(parameters(node),key,value) && value==expected;
}
std::optional<NumericContract> output_contract(const ConfiguredProcessingNode& node,PortId port) noexcept {
    const auto outputs=data_outputs(node);
    const auto found=std::ranges::find(outputs,port,&ProcessingPort::id);
    if(found==outputs.end())return {};
    const auto value=found->contract.view();
    const auto* numeric=std::get_if<NumericContract>(&value);
    return numeric?std::optional{*numeric}:std::nullopt;
}
bool is_rms(const ConfiguredProcessingNode& node) noexcept {
    const auto* reduce=std::get_if<ReduceProcessingParameters>(&node.parameters);
    return node.kind=="ScalarReduce" && reduce && reduce->operation==NumericReduction::RMS &&
        reduce->channels==ReductionChannels::AllChannels && reduce->rows==ReductionRows::WholeValue;
}
bool matches_feature_clock(const ConfiguredProcessingNode& analyzer,const StreamingRhythmTimingPort& timing) noexcept {
    const auto inputs=data_inputs(analyzer);
    const auto input=std::ranges::find(inputs,PortId{0},&ProcessingPort::id);
    if(input==inputs.end())return false;
    const auto value=input->contract.view();
    const auto* feature=std::get_if<NumericContract>(&value);
    return feature && feature->clock.domain==timing.source_clock_domain &&
        feature->clock.tick_seconds==timing.source_tick_seconds && feature->clock.sample_rate==timing.source_sample_rate;
}
bool uses_primary(const NumericProcessingGraph& graph,NodeId next,NodeId source,PortId port) noexcept {
    for(std::size_t depth=0;depth<graph.nodes.size();++depth){
        const auto* edge=input_edge(graph,next);
        if(!edge || !node(graph,edge->from))return false;
        if(edge->from==source)return edge->output_port==port;
        next=edge->from;
    }
    return false;
}
bool stock_energy_lane(const NumericProcessingGraph& graph,const StreamingPcmEnergyBinding& route) noexcept {
    const auto* rms=node(graph,route.rms_node);
    const auto* buffer_edge=input_edge(graph,route.rms_node);
    if(!rms || !is_rms(*rms) || !buffer_edge || buffer_edge->output_port!=0 || buffer_edge->conversion)return false;
    const auto* buffer=node(graph,buffer_edge->from);
    const auto* raw_edge=input_edge(graph,buffer_edge->from);
    constexpr auto block=streaming_rhythm_profile::rms_block_samples;
    return buffer && buffer->kind=="FrameBuffer" && parameter_is(*buffer,"size",block) && parameter_is(*buffer,"hop_samples",block) &&
        raw_edge && raw_edge->from==route.raw_node && raw_edge->output_port==route.raw_port && !raw_edge->conversion;
}
bool declares_energy_edge(const NumericProcessingGraph& graph,const StreamingPcmEnergyBinding& route) noexcept {
    const auto* edge=input_edge(graph,route.analyzer_node,rhythm_pcm_energy_input);
    return edge && edge->from==route.rms_node && edge->output_port==route.rms_port && !edge->conversion;
}
bool compatible_route(const NumericProcessingGraph& graph,const StreamingPcmEnergyBinding& route,
                      const ConfiguredProcessingNode* analyzer,const StreamingRhythmTimingPort& timing) noexcept {
    const auto* raw=node(graph,route.raw_node);
    const auto* rms=node(graph,route.rms_node);
    if(!route.requested_raw_end || !raw || !data_inputs(*raw).empty() || !rms || !analyzer ||
        analyzer->kind!="RhythmAnalyzer" || route.rms_port!=0)return false;
    const auto pcm=output_contract(*raw,route.raw_port),energy=output_contract(*rms,route.rms_port);
    return pcm && rhythm_pcm_source_contract(*pcm) && pcm->clock.domain==timing.source_clock_domain &&
        matches_feature_clock(*analyzer,timing) && energy && rhythm_pcm_energy_contract(*energy) &&
        detail::StreamingPcmEnergy::matches_clock(pcm->clock,energy->clock) &&
        declares_energy_edge(graph,route) && stock_energy_lane(graph,route) &&
        uses_primary(graph,route.analyzer_node,route.raw_node,route.raw_port);
}
bool compatible_cadence(const ConfiguredProcessingNode& analyzer) noexcept {
    const auto resolved=parameters(analyzer);
    std::optional<RhythmAdaptiveRefinementParameters> adaptive;
    double budget=0;
    return tempo_refinement_mode(resolved)==TempoRefinementMode::RefineWhenNeeded &&
        detail::numeric_parameter(resolved,"budget_ops",budget) && budget>0 &&
        parameter_is(analyzer,"refinement_period_frames",1) &&
        rhythm_adaptive_refinement_parameters(resolved,adaptive) && !adaptive;
}
bool capture_ancestor(const ConfiguredProcessingNode& ancestor,NodeId raw) noexcept {
    if(ancestor.id==raw)return true;
    if(!ancestor.enabled)return false;
    return !data_inputs(ancestor).empty() || numeric_constant_kind(ancestor.kind);
}
bool only_capture_ancestors(const NumericProcessingGraph& graph,NodeId analyzer,NodeId raw) {
    std::vector<NodeId> pending{analyzer};
    for(std::size_t next=0;next<pending.size();++next){
        for(const auto& edge:graph.edges){
            if(edge.to!=pending[next])continue;
            const auto* upstream=node(graph,edge.from);
            if(!upstream || !capture_ancestor(*upstream,raw))return false;
            if(std::ranges::find(pending,upstream->id)==pending.end())pending.push_back(upstream->id);
        }
    }
    return true;
}
std::optional<StreamingPcmEnergyBinding> capture_energy_route(const NumericProcessingGraph& graph,
    const ConfiguredProcessingNode& analyzer,const Edge& energy_edge) {
    const auto* rms=node(graph,energy_edge.from);
    const auto* buffer=input_edge(graph,energy_edge.from);
    const auto* input=buffer?input_edge(graph,buffer->from):nullptr;
    const auto* raw=input?node(graph,input->from):nullptr;
    if(!rms || !raw || raw->kind!="AudioSource" || audio_capture_source_kind(*raw)!=0 ||
        data_outputs(*raw).size()!=1)return {};
    StreamingPcmEnergyBinding route{raw->id,rms->id,analyzer.id,input->output_port,energy_edge.output_port};
    const auto pcm=output_contract(*raw,route.raw_port),energy=output_contract(*rms,0);
    if(!pcm || !rhythm_pcm_source_contract(*pcm) || !energy || !rhythm_pcm_energy_contract(*energy) ||
        !detail::StreamingPcmEnergy::matches_clock(pcm->clock,energy->clock) || !stock_energy_lane(graph,route) ||
        !uses_primary(graph,analyzer.id,raw->id,route.raw_port) || !only_capture_ancestors(graph,analyzer.id,raw->id))return {};
    return route;
}
bool capture_phase_cadence(const ConfiguredProcessingNode& analyzer) noexcept {
    namespace geometry=streaming_rhythm_profile;
    return compatible_cadence(analyzer) && parameter_is(analyzer,"sample_rate",geometry::analysis_rate_hz) &&
        parameter_is(analyzer,"feature_bins",geometry::feature_bins) && parameter_is(analyzer,"feature_rate_fps",geometry::feature_rate_fps) &&
        parameter_is(analyzer,"feature_window_samples",geometry::fft_size) && parameter_is(analyzer,"feature_hop_samples",geometry::hop_samples);
}
std::optional<StreamingPcmEnergyBinding> declared_capture_energy(const NumericProcessingGraph& graph,
    const ConfiguredProcessingNode& analyzer) {
    const auto* edge=input_edge(graph,analyzer.id,rhythm_pcm_energy_input);
    if(!edge || edge->output_port!=0 || edge->conversion || !capture_phase_cadence(analyzer))return {};
    return capture_energy_route(graph,analyzer,*edge);
}
ProcessingDiagnostic capture_policy_refusal(NodeId analyzer) noexcept {
    return {ProcessingError::UnsupportedCombination,analyzer,0,{},ProcessingReason::None,beat_phase_update_key};
}
ProcessingDiagnostic bind_capture_energy(NumericRuntimeProfile& profile,const NumericProcessingGraph& graph,
    const ConfiguredProcessingNode& analyzer) {
    const auto request=beat_phase_update_request(parameters(analyzer)).value_or(BeatPhaseUpdateRequest::Auto);
    auto route=profile.streaming_sample_pcm_energy?std::nullopt:declared_capture_energy(graph,analyzer);
    if(!route)return request==BeatPhaseUpdateRequest::Auto?ProcessingDiagnostic{}:capture_policy_refusal(analyzer.id);
    route->policy=request==BeatPhaseUpdateRequest::PerBlock?rhythm::BeatPhaseUpdate::PerBlock:rhythm::BeatPhaseUpdate::HoldAndRecalculate;
    profile.streaming_sample_pcm_energy=*route;
    return {};
}
}
namespace {
bool compatible_btrack_route(const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile,NodeId decision_node) noexcept {
    namespace geometry=streaming_rhythm_profile;
    if(!profile.streaming_pcm_energy || !profile.streaming_rhythm_timing)return false;
    const auto& timing=*profile.streaming_rhythm_timing;
    const auto& energy=*profile.streaming_pcm_energy;
    const auto* decision=node(graph,decision_node);
    const auto* frame=node(graph,profile.analysis_frame_node);
    const auto* analyzer=node(graph,energy.analyzer_node);
    if(!decision || decision->kind!="AdaptedBTrackBeatDecision" || !frame || frame->kind!="FrameBuffer" ||
        energy.policy==rhythm::BeatPhaseUpdate::OneShot || timing.source_sample_rate!=geometry::analysis_rate_hz ||
        !parameter_is(*frame,"size",geometry::fft_size) || !parameter_is(*frame,"hop_samples",geometry::hop_samples))return false;
    return compatible_route(graph,energy,analyzer,timing) &&
        uses_primary(graph,frame->id,energy.raw_node,energy.raw_port) &&
        uses_primary(graph,decision->id,frame->id,0) && uses_primary(graph,energy.analyzer_node,frame->id,0);
}
bool selected_comb(const NumericProcessingGraph& graph,NodeId decision,NodeId comb) noexcept {
    const auto* node_comb=node(graph,comb);
    if(!node_comb || node_comb->kind!="AdaptedBTrackCombObservation")return false;
    const auto* prediction=node(graph,decision);
    const auto receipt=prediction?output_contract(*prediction,9):std::nullopt;
    if(!receipt || receipt->shape.rank!=Rank::Scalar || receipt->dtype!=DType::Float32)return false;
    return std::ranges::count_if(graph.edges,[&](const auto& edge){
        return edge.to==decision && edge.input_port>0;
    })==1 && std::ranges::any_of(graph.edges,[&](const auto& edge){
        return edge.to==decision && edge.input_port==1 && edge.from==comb && edge.output_port==0 && !edge.conversion;
    });
}
}
bool detail::compatible_alternate_grid_route(const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile) noexcept {
    return profile.streaming_alternate_grid && compatible_btrack_route(graph,profile,profile.streaming_alternate_grid->decision_node);
}
bool detail::compatible_selected_tempo_route(const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile) noexcept {
    const auto& route=profile.streaming_selected_tempo;
    return route && route->receive && compatible_btrack_route(graph,profile,route->decision_node) &&
        selected_comb(graph,route->decision_node,route->comb_node) &&
        uses_primary(graph,route->comb_node,profile.analysis_frame_node,0);
}
StreamingPcmEnergySelection select_streaming_pcm_energy(BeatPhaseUpdateRequest request,const StreamingRhythmTimingPort* port) noexcept {
    if(!port)return {request,{},Unavailable::TimingRequired};
    const auto& timing=port->timing.policy;
    if(!detail::StreamingPcmEnergy::valid_clock(*port) || !rhythm::valid_timing_policy(timing) ||
        timing.source_boundary==rhythm::SourceDataBoundary::Unknown)
        return {request,{},Unavailable::IncompatibleClock};
    if(request==BeatPhaseUpdateRequest::Auto && !has_energy_leases(timing))
        return {request,{},Unavailable::RankAndPhaseLeasesRequired};
    const auto policy=request==BeatPhaseUpdateRequest::PerBlock?rhythm::BeatPhaseUpdate::PerBlock:rhythm::BeatPhaseUpdate::HoldAndRecalculate;
    return {request,policy,Unavailable::None};
}
bool detail::compatible_continuous_pcm_energy_binding(const NumericProcessingGraph& graph,const StreamingPcmEnergyBinding& route,
    const StreamingRhythmTimingPort* port) noexcept {
    const auto request=route.policy==rhythm::BeatPhaseUpdate::PerBlock?BeatPhaseUpdateRequest::PerBlock:BeatPhaseUpdateRequest::HoldAndRecalculate;
    const auto selection=select_streaming_pcm_energy(request,port);
    return selection.effective==route.policy && compatible_route(graph,route,node(graph,route.analyzer_node),*port);
}
bool supports_streaming_pcm_energy_request(const ResolvedProcessingNode& analyzer,const NumericRuntimeProfile& profile) noexcept {
    if(!analyzer.enabled)return true;
    const auto request=beat_phase_update_request(analyzer);
    if(!request)return false;
    if(*request==BeatPhaseUpdateRequest::Auto)return true;
    if(const auto& live=profile.streaming_sample_pcm_energy;live && live->analyzer_node==analyzer.id)
        return live->policy==(*request==BeatPhaseUpdateRequest::PerBlock?rhythm::BeatPhaseUpdate::PerBlock:rhythm::BeatPhaseUpdate::HoldAndRecalculate);
    const auto& binding=profile.streaming_pcm_energy;
    const auto selected=select_streaming_pcm_energy(*request,profile.streaming_rhythm_timing.get());
    return binding && binding->analyzer_node==analyzer.id && selected.effective==binding->policy;
}
namespace {
ProcessingDiagnostic bind_capture_requests(NumericRuntimeProfile& profile,const NumericProcessingGraph& graph,bool automatic) {
    for(const auto& analyzer:graph.nodes){
        if(analyzer.kind!="RhythmAnalyzer" || !analyzer.enabled)continue;
        const auto request=beat_phase_update_request(parameters(analyzer));
        if(!request || (*request==BeatPhaseUpdateRequest::Auto)!=automatic)continue;
        const auto admitted=bind_capture_energy(profile,graph,analyzer);
        if(!admitted)return admitted;
    }
    return {};
}
}
ProcessingDiagnostic prepare_capture_pcm_energy(NumericRuntimeProfile& profile,const NumericProcessingGraph& graph) {
    profile.streaming_sample_pcm_energy.reset();
    if(!profile.captured_loopback_phase || profile.streaming_rhythm_timing || profile.streaming_pcm_energy)return {};
    const auto explicit_routes=bind_capture_requests(profile,graph,false);
    return explicit_routes && !profile.streaming_sample_pcm_energy?bind_capture_requests(profile,graph,true):explicit_routes;
}
namespace {
StreamingPcmEnergySelection install_pcm_energy(NumericRuntimeProfile& profile,StreamingPcmEnergyBinding route,
    StreamingPcmEnergySelection selection) noexcept {
    route.policy=*selection.effective;
    profile.streaming_pcm_energy=route;
    return selection;
}
}
StreamingPcmEnergySelection prepare_streaming_pcm_energy(NumericRuntimeProfile& profile,const NumericProcessingGraph& graph,
    BeatPhaseUpdateRequest request,StreamingPcmEnergyBinding route) noexcept {
    const auto* analyzer=node(graph,route.analyzer_node);
    const auto configured=analyzer?beat_phase_update_request(parameters(*analyzer)):std::nullopt;
    const bool explicit_request=configured && *configured!=BeatPhaseUpdateRequest::Auto;
    if(explicit_request && request==BeatPhaseUpdateRequest::Auto)request=*configured;
    const auto selection=select_streaming_pcm_energy(request,profile.streaming_rhythm_timing.get());
    if(!selection.effective)return selection;
    if(!configured || (explicit_request && *configured!=request))return {request,{},Unavailable::IncompatibleRoute};
    if(!compatible_route(graph,route,analyzer,*profile.streaming_rhythm_timing))return {request,{},Unavailable::IncompatibleRoute};
    if(request==BeatPhaseUpdateRequest::Auto && !compatible_cadence(*analyzer))
        return {request,{},Unavailable::IncompatibleCadence};
    return install_pcm_energy(profile,route,selection);
}
}
