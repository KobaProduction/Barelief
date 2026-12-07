#include "streaming_rhythm_publication.h"
#include "streaming_alternate_grid.h"
#include "streaming_selected_tempo.h"
#include "operation_kernel_state.h"
#include "graph_tasks.h"
#include "frame_access.h"
#include "history_publication.h"
#include "rhythm_output_projection.h"
#include <domain/music/rhythm_projection.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace dataflow_runtime::detail {
namespace r=dsp_kernels::rhythm;
struct StreamingRhythmPending {
    std::shared_ptr<const StreamingRhythmTimingPort> port;
    StreamingContextualAccentSink contextual_accent;
    r::Config config;
    r::TempoRefinementMode mode=r::TempoRefinementMode::RefineWhenNeeded;
    GraphTask* task=nullptr;
    r::AnalysisTimingInput input;
    const r::EnergyPhaseInput* energy=nullptr;
    std::optional<r::AlternateGridInput> alternate;
    StreamingTempoSelectionReceipt tempo;
    r::AnalysisAcceptance acceptance;
    r::StageReceipt result;
    // Seeded by the owner at dispatch, then updated only by fresh samples of
    // this invocation. Source offers and reused historical receipts are absent.
    r::StageReceipt current_sample;
    r::PublicationPatch patch;
    std::array<MutableNumericView,20> live;
    std::array<TaskFrameCapturePlan,20> captures;
    std::array<HistoryPublicationCommitPlan,20> metadata;
    std::array<std::size_t,20> output_indices{};
    FrameStamp observation,previous;
    r::StreamingReason reason=r::StreamingReason::None;
    r::StreamingReason binding_failure=r::StreamingReason::None;
    bool claimed=false,source_epoch_valid=false,has_previous=false,provider_invalid=false,output_observer=false,failure_observer=false;
};
struct StreamingRhythmAccess {
    static OperationKernelState* get(State& state) noexcept {
        auto* prepared=std::get_if<PreparedOperationKernel>(&state.kernel);
        return prepared?prepared->value_.get():nullptr;
    }
    static const OperationKernelState* get(const State& state) noexcept {
        const auto* prepared=std::get_if<PreparedOperationKernel>(&state.kernel);
        return prepared?prepared->value_.get():nullptr;
    }
};
namespace {
constexpr std::uint32_t flag(StreamingOutcomeFlag value) noexcept {return std::uint32_t(value);}
bool mapping_has(const r::ClockMappingRecord& mapping,r::MappingFlag field) noexcept {return (mapping.flags&std::uint32_t(field))!=0;}
bool known(r::StageReceipt receipt) noexcept {return (receipt.flags&3)==3 && !receipt.reason && !(receipt.flags&~7U);}
// Both receipts must causally precede the FUTURE event constrained by this
// fence. This summarizes predecessors; it does not order independent arrivals.
void include_causal_predecessor(r::StageReceipt& fence,r::StageReceipt predecessor) noexcept {
    if(known(predecessor) && (!known(fence) || predecessor.ns>fence.ns))fence=predecessor;
}
bool valid_port(const StreamingRhythmTimingPort& port) noexcept {
    if(!r::valid_timing_policy(port.timing.policy) || port.source_clock_domain.empty() || !port.source_sample_rate ||
        port.source_tick_seconds.numerator<=0 || !port.source_tick_seconds.denominator)return false;
    const auto& mapping=port.timing.policy.mapping;
    if(!mapping_has(mapping,r::MappingFlag::SampleOrigin) || !mapping_has(mapping,r::MappingFlag::SourceOrigin))return false;
    if(port.timing.clock.user && !port.timing.clock.owner)return false;
    return !port.user || bool(port.owner);
}
bool source_clock_matches(const StreamingRhythmTimingPort& port,const ClockContract& clock) noexcept {
    return clock.domain==port.source_clock_domain && clock.sample_rate==port.source_sample_rate && clock.tick_seconds==port.source_tick_seconds;
}
r::StreamingReason reading_reason(const StreamingRhythmPending& pending,const r::ClockReading& reading) noexcept {
    if(pending.binding_failure!=r::StreamingReason::None)return pending.binding_failure;
    if(pending.reason==r::StreamingReason::CounterOrder)return pending.reason;
    if(!pending.source_epoch_valid)return r::StreamingReason::IncompatibleClockEpoch;
    if((reading.flags&7)!=7 || (reading.flags&~7U))return r::StreamingReason::ClockUnavailable;
    if(reading.reason)return reading.reason<=16?r::StreamingReason(reading.reason):r::StreamingReason::InternalInvariant;
    const auto& mapping=pending.port->timing.policy.mapping;
    if(!mapping_has(mapping,r::MappingFlag::ProviderEpoch))return r::StreamingReason::MappingInvalid;
    return reading.observed_provider_epoch==mapping.provider_epoch?r::StreamingReason::None:r::StreamingReason::IncompatibleClockEpoch;
}
r::ClockReading sample_clock(StreamingRhythmPending& pending) noexcept {
    const auto& clock=pending.port->timing.clock;
    const auto reading=clock.sample_clock?clock.sample_clock(clock.user):r::ClockReading{};
    const auto& mapping=pending.port->timing.policy.mapping;
    if((reading.flags&2) && !(reading.flags&~7U) && mapping_has(mapping,r::MappingFlag::ProviderEpoch) &&
        reading.observed_provider_epoch!=mapping.provider_epoch)pending.provider_invalid=true;
    if(reading_reason(pending,reading)==r::StreamingReason::None){
        if(known(pending.current_sample) && reading.ns<pending.current_sample.ns)
            pending.reason=r::StreamingReason::CounterOrder;
        else pending.current_sample={reading.ns,3,0};
    }
    return reading;
}
r::StageReceipt materialized_receipt(StreamingRhythmPending& pending,r::ClockReading reading) noexcept {
    const auto& mapping=pending.port->timing.policy.mapping;
    r::StageReceipt receipt{reading.ns,3,0};
    if(r::complete_dependency(pending.input.dependency) && pending.input.dependency.mapping_ref==mapping.mapping_ref){
        if(reading.ns<pending.input.dependency.source_offer_ns){pending.reason=r::StreamingReason::CounterOrder;return {0,0,std::uint32_t(pending.reason)};}
        receipt.flags|=4;
    }
    return receipt;
}
r::StageReceipt completed_stage_receipt(StreamingRhythmPending& pending,r::ClockReading reading) noexcept {
    r::StageReceipt receipt{reading.ns,3,0};
    if(known(pending.input.input_ready)){
        if(reading.ns<pending.input.input_ready.ns){pending.reason=r::StreamingReason::CounterOrder;return {0,0,std::uint32_t(pending.reason)};}
        receipt.flags|=pending.input.input_ready.flags&4;
    }
    return receipt;
}
r::StageReceipt stage_receipt(StreamingRhythmPending& pending,r::StreamingStage stage) noexcept {
    const auto reading=sample_clock(pending);const auto reason=reading_reason(pending,reading);
    if(reason!=r::StreamingReason::None){if(pending.reason==r::StreamingReason::None)pending.reason=reason;return {0,0,std::uint32_t(reason)};}
    return stage==r::StreamingStage::StreamingInputMaterialized?materialized_receipt(pending,reading):completed_stage_receipt(pending,reading);
}
r::StageReceipt completion_clock(void* raw,r::StreamingStage stage,std::uint64_t) noexcept {
    auto& pending=*static_cast<StreamingRhythmPending*>(raw);const auto receipt=stage_receipt(pending,stage);
    if(stage==r::StreamingStage::AnalyticalResult)pending.result=receipt;
    return receipt;
}
void release_pending(StreamingRhythmPending& pending) noexcept {
    pending.observation={};pending.live.fill({});pending.captures.fill({});pending.metadata.fill({});
    pending.task=nullptr;pending.energy=nullptr;pending.claimed=false;
}
void outer_identity(GraphTask& task,StreamingPublicationReceipt& receipt) noexcept {
    const auto& stamp=task.input.stamp;
    receipt.outer={stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision,stamp.sequence,stamp.source_sequence,
        task.delivery.graph_revision,task.delivery.epoch,task.nodes[task.source].node.id,task.nodes[task.node].node.id,task.ingress_port,0,31};
}
void bind_key(GraphTask& task,std::optional<std::uint64_t> context,const StreamingRhythmTimingPort& port) noexcept {
    auto& receipt=*task.streaming_receipt;receipt={};
    receipt.header.producer_invocation=task.execution_ticket;receipt.header.kernel_profile=port.kernel_profile;
    receipt.header.key_presence_mask=10;receipt.header.flags=flag(StreamingOutcomeFlag::NoPublicationRollback);
    if(context){receipt.header.prepared_context_generation=*context;receipt.header.key_presence_mask|=1;}
    outer_identity(task,receipt);
}
void refused(GraphTask& task,Status status,r::StreamingReason reason) noexcept {
    auto& header=task.streaming_receipt->header;
    header.analysis_version=0;header.key_presence_mask&=~4U;header.disposition=StreamingOutcomeDisposition::RefusedBeforeUpdate;
    header.streaming_reason=reason;header.status_code=std::uint32_t(status);
    header.flags|=flag(StreamingOutcomeFlag::RefusedBeforeUpdate)|flag(StreamingOutcomeFlag::NumericRoutingSuppressed);
}
std::array<std::size_t,2> streaming_shape(const PlanNode& node,unsigned port,const r::Output* output) noexcept {
    const auto& contract=std::get<NumericContract>(node.numeric_outputs[port]);
    auto rows=std::size_t(contract.shape.extents[0].maximum);
    if(output){if(port==13)rows=output->candidate_count;if(port==14 || port==15)rows=output->event_count;}
    return {contract.shape.rank==Rank::Scalar?1:rows,contract.shape.rank==Rank::Matrix?std::size_t(contract.shape.extents[1].maximum):1};
}
Status map_outputs(GraphTask& task,StreamingRhythmPending& pending) noexcept {
    if(task.working_state || task.nodes[task.node].numeric_outputs.size()!=20 || task.outputs.size()!=20 ||
        task.profile.analysis_frame_node==task.nodes[task.node].node.id)return Status::incompatible_contract;
    for(unsigned port=0;port<20;++port){
        const auto at=std::find_if(task.outputs.begin(),task.outputs.end(),[&](const auto& output){return output.producer==task.node && output.port==port;});
        if(at==task.outputs.end() || at->input_alias || at->frame.pinned_history())return Status::incompatible_contract;
        pending.output_indices[port]=std::size_t(at-task.outputs.begin());
    }
    return Status::ok;
}
bool overlaps(std::span<const std::byte> a,std::span<const std::byte> b) noexcept {
    const std::less<const std::byte*> before;
    return !a.empty() && !b.empty() && before(a.data(),b.data()+b.size()) && before(b.data(),a.data()+a.size());
}
bool legacy_contract(const NumericContract& contract) noexcept {
    return contract.dtype==DType::Float32 && contract.shape.rank==Rank::Scalar &&
        contract.representation.encoding==StorageEncoding::Native && !contract.representation.valid_bits &&
        contract.representation.normalization==Normalization::None;
}
Status validate_live_port(const GraphTask& task,const MutableNumericView& view,unsigned port) noexcept {
    const auto* input=std::get_if<NumericView>(&task.input.payload);
    if(port<12 && !legacy_contract(*view.contract))return Status::incompatible_contract;
    const auto valid=validate_mutable(view,task.profile.admission.frame);if(valid!=Status::ok)return valid;
    if(view.ring.capacity || view.planes.size()!=1 || (input && overlaps(view.storage,input->storage)))return Status::incompatible_contract;
    return Status::ok;
}
Status live_port(GraphTask& task,StreamingRhythmPending& pending,const r::Output* output,unsigned port) noexcept {
    const auto& node=task.nodes[task.node];auto& state=task.states[task.node];
    if(state.numeric_outputs[port].silence)return Status::incompatible_contract;
    auto view=mutable_output(node,state,PortId(port));view.actual=streaming_shape(node,port,nullptr);
    const auto valid=validate_live_port(task,view,port);if(valid!=Status::ok)return valid;
    view.actual=streaming_shape(node,port,output);pending.live[port]=view;return Status::ok;
}
Status live_views(GraphTask& task,StreamingRhythmPending& pending,const r::Output* output) noexcept {
    const auto& state=task.states[task.node];
    if(state.numeric_outputs.size()!=20 || state.numeric_frames.size()!=20)return Status::incompatible_contract;
    if(pending.observation.stream_id.size()>state.stream_storage.size() || state.stats.produced>UINT64_MAX-20)return Status::exhausted;
    for(unsigned port=0;port<20;++port){const auto status=live_port(task,pending,output,port);if(status!=Status::ok)return status;}
    return preflight_rhythm_projection(std::span(pending.live).subspan(12,8));
}
Status capture_port(GraphTask& task,StreamingRhythmPending& pending,bool available,unsigned port) noexcept {
    const auto& node=task.nodes[task.node];auto& state=task.states[task.node];
    auto& output=task.outputs[pending.output_indices[port]];
    auto stamp=pending.observation;stamp.available=available;
    DataFrameView frame{stamp,pending.live[port].view()};
    const auto captured=output.frame.preflight_dense_capture(frame,task.profile.admission.frame,pending.captures[port]);
    if(captured!=Status::ok)return captured;
    HistoryPublication publication;
    if(pending.live[port].contract->shape.rank==Rank::Matrix)publication.dense=true;
    return preflight_history_publication(node,state,PortId(port),publication,stamp.stream_id,pending.live[port].planes,pending.metadata[port]);
}
Status capture_plans(GraphTask& task,StreamingRhythmPending& pending,bool available) noexcept {
    for(unsigned port=0;port<20;++port){const auto status=capture_port(task,pending,available,port);if(status!=Status::ok)return status;}
    return Status::ok;
}
Status preflight_streaming(GraphTask& task,StreamingRhythmPending& pending,const r::Output* output,bool available) noexcept {
    if(output && (output->candidate_count>output->candidates.size() || output->event_count>output->events.size() ||
        output->onset_channel_count>output->onset_channels.size()))return Status::invalid_argument;
    const auto mapped=map_outputs(task,pending);if(mapped!=Status::ok)return mapped;
    const auto live=live_views(task,pending,output);if(live!=Status::ok)return live;
    return capture_plans(task,pending,available);
}
bool same_incarnation(const FrameStamp& a,const FrameStamp& b) noexcept {
    return a.epoch==b.epoch && a.producer_epoch==b.producer_epoch && a.generation==b.generation && a.graph_revision==b.graph_revision;
}
void observation_fields(const OperationKernelState& kernel,const StreamingRhythmPending& pending,const FrameStamp& stamp,
    bool boundary,double center,r::Frame& frame) noexcept {
    frame.epoch=stamp.epoch;frame.sequence=stamp.sequence;frame.sample_index=std::uint64_t(stamp.sample_begin);
    frame.profile=pending.port->kernel_profile;frame.sample_rate_hz=kernel.rhythm_sample_rate;frame.t_obs=center;
    const auto features=std::span<const float>(kernel.input);
    frame.features=features.first(kernel.rhythm_primary_width);frame.accents=std::nullopt;
    if(kernel.rhythm_note_onset)frame.onset_features=features.subspan(kernel.rhythm_primary_width);
    frame.discontinuity=boundary || stamp.discontinuity || (pending.has_previous && !same_incarnation(pending.previous,stamp));
}
signal_contracts::WindowContentTiming streaming_window_content(const StreamingRhythmTimingPort& port,const FrameStamp& stamp) noexcept {
    const auto& policy=port.timing.policy;const auto& mapping=policy.mapping;
    const auto error=mapping_has(mapping,r::MappingFlag::CoordinateError)?std::optional{mapping.coordinate_error_s}:std::nullopt;
    const signal_contracts::WindowTimingOrigin origin{mapping.source_origin_sample,mapping.source_origin_s,error};
    return signal_contracts::window_content_time(stamp,port.source_sample_rate,policy.window,origin);
}
Status streaming_frame(OperationKernelState& kernel,StreamingRhythmPending& pending,const DataFrameView& current,bool boundary,r::Frame& frame) noexcept {
    const auto& port=*pending.port;
    const auto* numeric=std::get_if<NumericView>(&current.payload);
    if(!numeric || !numeric->contract || !source_clock_matches(port,numeric->contract->clock))return Status::incompatible_contract;
    if(!kernel.rhythm_window_samples || current.stamp.sample_count!=kernel.rhythm_window_samples || current.stamp.sample_begin<0)return Status::incompatible_contract;
    const auto content=streaming_window_content(port,current.stamp);
    if(!content.available())return Status::invalid_argument;
    observation_fields(kernel,pending,current.stamp,boundary,content.center_s,frame);
    if(content.bounds_known && pending.source_epoch_valid && r::complete_dependency(pending.input.dependency))frame.support_bounds=content.center_bounds;
    return Status::ok;
}
}
StreamingRhythmSlot::StreamingRhythmSlot()=default;
StreamingRhythmSlot::~StreamingRhythmSlot()=default;
StreamingRhythmSlot::StreamingRhythmSlot(StreamingRhythmSlot&&) noexcept=default;
StreamingRhythmSlot& StreamingRhythmSlot::operator=(StreamingRhythmSlot&&) noexcept=default;
StreamingRhythmSlot::StreamingRhythmSlot(const StreamingRhythmSlot& other){
    if(other.value_){value_=std::make_unique<StreamingRhythmPending>();value_->port=other.value_->port;
        value_->contextual_accent=other.value_->contextual_accent;
        value_->config=other.value_->config;value_->mode=other.value_->mode;
        value_->previous=other.value_->previous;value_->has_previous=other.value_->has_previous;}
}
StreamingRhythmSlot& StreamingRhythmSlot::operator=(const StreamingRhythmSlot& other){
    if(this!=&other){StreamingRhythmSlot copy(other);*this=std::move(copy);}return *this;
}
bool StreamingRhythmSlot::prepare(std::shared_ptr<const StreamingRhythmTimingPort> port){
    if(!port || !valid_port(*port))return false;
    auto value=std::make_unique<StreamingRhythmPending>();value->port=std::move(port);value_=std::move(value);return true;
}
std::size_t StreamingRhythmSlot::owned_bytes() const noexcept {return value_?sizeof(StreamingRhythmPending):0;}
std::size_t StreamingRhythmSlot::reservation_bytes() noexcept {return sizeof(StreamingRhythmPending);}
bool StreamingRhythmSlot::busy() const noexcept {return value_ && value_->claimed;}
bool corrected_streaming(const State& state) noexcept {
    const auto* kernel=StreamingRhythmAccess::get(state);return kernel && kernel->streaming_rhythm.get();
}
bool corrected_streaming_pending(const State& state) noexcept {
    const auto* kernel=StreamingRhythmAccess::get(state);const auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    return pending && pending->claimed && pending->acceptance.accepted;
}
bool streaming_copy_target_fresh(const State& state) noexcept {
    const auto* kernel=StreamingRhythmAccess::get(state);
    return !kernel || !kernel->streaming_rhythm.get() || (!kernel->streaming_rhythm.busy() && kernel->rhythm->analysis_version()==0);
}
Status reprepare_streaming_copy_target(State& state) {
    auto* kernel=StreamingRhythmAccess::get(state);auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    if(!pending)return Status::ok;
    if(pending->claimed)return Status::would_block;
    if(!kernel->rhythm->prepare(pending->config,pending->mode,pending->port->timing))return Status::invalid_argument;
    kernel->rhythm_accents.reset();
    pending->has_previous=false;pending->previous={};return Status::ok;
}
namespace {
bool same_owner(const std::shared_ptr<const void>& a,const std::shared_ptr<const void>& b) noexcept {
    return !a.owner_before(b) && !b.owner_before(a);
}
bool same_port(const StreamingRhythmTimingPort& a,const StreamingRhythmTimingPort& b) noexcept {
    return a.resolve_dependency==b.resolve_dependency && a.user==b.user && same_owner(a.owner,b.owner) &&
        a.source_clock_domain==b.source_clock_domain && a.source_tick_seconds==b.source_tick_seconds &&
        a.source_sample_rate==b.source_sample_rate && a.kernel_profile==b.kernel_profile;
}
}
bool copy_streaming_rhythm_state(OperationKernelState& target,const OperationKernelState& source) noexcept {
    auto* a=target.streaming_rhythm.get();const auto* b=source.streaming_rhythm.get();
    if(!a || !b || a->claimed || b->claimed || !same_port(*a->port,*b->port) || !target.rhythm || !source.rhythm)return false;
    if(!rhythm_accent_copy_compatible(target,source))return false;
    if(!target.rhythm->copy_state_from(*source.rhythm))return false;
    copy_rhythm_accent_state(target,source);
    a->previous=b->previous;a->previous.stream_id={};a->has_previous=b->has_previous;return true;
}
const StreamingRhythmTimingPort* streaming_timing(const OperationKernelState& kernel) noexcept {
    const auto* pending=kernel.streaming_rhythm.get();return pending?pending->port.get():nullptr;
}
Status prepare_streaming_rhythm(OperationKernelState& kernel,const NumericRuntimeProfile& profile,const r::Config& config,r::TempoRefinementMode mode,
    const NumericContract& contract){
    if(!profile.streaming_rhythm_timing || !kernel.streaming_rhythm.prepare(profile.streaming_rhythm_timing))return Status::invalid_argument;
    kernel.streaming_rhythm.get()->config=config;kernel.streaming_rhythm.get()->mode=mode;
    kernel.streaming_rhythm.get()->contextual_accent=profile.streaming_contextual_accent;
    if(!source_clock_matches(*profile.streaming_rhythm_timing,contract.clock))return Status::incompatible_contract;
    if(kernel.rhythm_sample_rate!=profile.streaming_rhythm_timing->source_sample_rate || !kernel.rhythm_window_samples || !config.feature_hop_samples)
        return Status::incompatible_contract;
    return kernel.rhythm->prepare(config,mode,profile.streaming_rhythm_timing->timing)?Status::ok:Status::invalid_argument;
}
Status prepare_streaming_task(GraphTask& task){
    if(corrected_streaming(task.states[task.node]))task.streaming_receipt=std::make_unique<StreamingPublicationReceipt>();
    return Status::ok;
}
namespace {
void claim_pending(GraphTask& task,StreamingRhythmPending& pending,std::optional<std::uint64_t> context,
    r::StreamingReason clock_failure,r::StageReceipt dispatch_fence) noexcept {
    bind_key(task,context,*pending.port);pending.task=&task;pending.claimed=true;
    pending.input={};pending.acceptance={};pending.binding_failure=clock_failure;pending.provider_invalid=false;
    pending.alternate.reset();
    pending.tempo={};
    pending.reason=r::StreamingReason::None;pending.observation=task.input.stamp;pending.result={};pending.patch={};
    pending.current_sample=dispatch_fence;
}
Status resolve_dependency(GraphTask& task,StreamingRhythmPending& pending,std::uint64_t context) noexcept {
    r::DependencyTiming dependency;const auto& port=*pending.port;
    if(port.resolve_dependency && port.resolve_dependency(port.user,context,task.event,task.input.stamp,dependency)){
        if(((dependency.flags&1) && dependency.context_generation!=context) || ((dependency.flags&2) && dependency.ticket!=task.event))
            return Status::invalid_argument;
        pending.input.dependency=dependency;
        if(dependency.reason==std::uint32_t(r::StreamingReason::CounterOrder) || dependency.reason==std::uint32_t(r::StreamingReason::IncompatibleClockEpoch))
            pending.binding_failure=r::StreamingReason(dependency.reason);
    }
    pending.input.dependency.context_generation=context;pending.input.dependency.ticket=task.event;
    pending.input.dependency.flags|=std::uint32_t(r::DependencyFlag::Context)|std::uint32_t(r::DependencyFlag::Ticket);
    const auto& mapping=port.timing.policy.mapping;
    pending.source_epoch_valid=mapping_has(mapping,r::MappingFlag::SourceEpoch) && mapping.source_epoch==task.input.stamp.epoch;
    return Status::ok;
}
void accepted_header(GraphTask& task,const r::AnalysisAcceptance& accepted) noexcept {
    auto& header=task.streaming_receipt->header;
    header.analysis_version=accepted.analysis_version;header.key_presence_mask|=4;
    header.flags|=flag(StreamingOutcomeFlag::AnalysisAccepted)|flag(StreamingOutcomeFlag::ClosureSnapshotSealed);
}

Status prepare_claimed_task(GraphTask& task,StreamingRhythmPending& pending,std::optional<std::uint64_t> context) noexcept {
    if(!context){refused(task,Status::invalid_argument,r::StreamingReason::StaleLineage);return Status::invalid_argument;}
    const auto credit=preflight_streaming(task,pending,nullptr,true);
    if(credit!=Status::ok){refused(task,credit,credit==Status::exhausted?r::StreamingReason::VersionOverflow:r::StreamingReason::Layout);return credit;}
    const auto resolved=resolve_dependency(task,pending,*context);
    if(resolved!=Status::ok){refused(task,resolved,r::StreamingReason::StaleLineage);return resolved;}
    task.streaming_receipt->header.flags|=flag(StreamingOutcomeFlag::OwnershipPreflightSucceeded);return Status::ok;
}
void freeze_streaming_energy(GraphTask& task,StreamingRhythmPending& pending,r::StreamingReason clock_failure,StreamingPcmEnergy* energy) noexcept {
    if(energy && pending.source_epoch_valid && clock_failure==r::StreamingReason::None &&
        energy->matches_source(task.nodes[task.source].node.id,task.ingress_port))
        pending.energy=energy->freeze(task.nodes[task.node].node.id,task.input.stamp,pending.input.dependency);
}
void freeze_streaming_owner_proofs(GraphTask& task,StreamingRhythmPending& pending,r::StreamingReason clock_failure,StreamingPcmEnergy* energy,
    StreamingAlternateGrid* alternate,StreamingSelectedTempo* tempo) noexcept {
    freeze_streaming_energy(task,pending,clock_failure,energy);
    if(!pending.source_epoch_valid || clock_failure!=r::StreamingReason::None)return;
    const auto analyzer=task.nodes[task.node].node.id;
    if(alternate)pending.alternate=alternate->freeze(analyzer,pending.energy,pending.input.dependency,task.input.stamp);
    if(tempo)pending.tempo=tempo->freeze(analyzer,pending.energy,pending.input.dependency);
}
Status prepare_streaming_dispatch(GraphTask& task,StreamingRhythmPending& pending,std::optional<std::uint64_t> context,
    r::StreamingReason clock_failure,r::StageReceipt dispatch_fence,StreamingPcmEnergy* energy,StreamingAlternateGrid* alternate,
    StreamingSelectedTempo* tempo) noexcept {
    claim_pending(task,pending,context,clock_failure,dispatch_fence);
    const auto prepared=prepare_claimed_task(task,pending,context);
    if(prepared==Status::ok)freeze_streaming_owner_proofs(task,pending,clock_failure,energy,alternate,tempo);
    return prepared;
}
}
Status begin_streaming_task(GraphTask& task,std::optional<std::uint64_t> context,bool source_unavailable,
    r::StreamingReason clock_failure,r::StageReceipt dispatch_fence,StreamingPcmEnergy* energy,StreamingAlternateGrid* alternate,
    StreamingSelectedTempo* tempo) noexcept {
    auto* kernel=StreamingRhythmAccess::get(task.states[task.node]);auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    if(!pending)return Status::ok;
    if(!task.streaming_receipt || task.source>=task.nodes.size())return Status::invalid_argument;
    task.streaming_control=!task.nodes[task.node].node.enabled?StreamingControlDisposition::Disabled:
        source_unavailable?StreamingControlDisposition::SourceUnavailable:StreamingControlDisposition::None;
    if(task.streaming_control!=StreamingControlDisposition::None)return Status::ok;
    if(pending->claimed)return Status::would_block;
    return prepare_streaming_dispatch(task,*pending,context,clock_failure,dispatch_fence,energy,alternate,tempo);
}
void release_streaming_dispatch(GraphTask& task) noexcept {
    auto* kernel=StreamingRhythmAccess::get(task.states[task.node]);auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    if(pending && pending->task==&task)release_pending(*pending);
}
namespace {
Status analyze_streaming_frame(OperationKernelState& kernel,StreamingRhythmPending& pending,const r::Frame& frame,const FrameStamp& stamp) noexcept {
    r::CompletionPort completion{completion_clock,&pending,&pending.acceptance};
    const auto accepted=kernel.rhythm->analyze_observation(frame,pending.input,completion,{},pending.energy,
        pending.alternate?&*pending.alternate:nullptr);
    if(!accepted.accepted){refused(*pending.task,Status::invalid_argument,
        kernel.rhythm->analysis_version()==UINT64_MAX?r::StreamingReason::VersionOverflow:r::StreamingReason::InputRejected);return Status::invalid_argument;}
    accepted_header(*pending.task,accepted);
    pending.previous=stamp;pending.previous.stream_id={};pending.has_previous=true;
    return Status::ok;
}
Status analyze_typed_streaming_frame(OperationKernelState& kernel,StreamingRhythmPending& pending,r::Frame& frame,const FrameStamp& stamp) noexcept {
    const auto accents=materialize_rhythm_accents(kernel,frame);
    if(accents!=Status::ok){refused(*pending.task,accents,r::StreamingReason::InputRejected);return accents;}
    pending.input.explicit_accents_share_dependency=frame.accents.has_value();
    const auto analyzed=analyze_streaming_frame(kernel,pending,frame,stamp);
    finish_rhythm_accents(kernel,analyzed==Status::ok);return analyzed;
}
}
Status execute_streaming_rhythm(OperationKernelState& kernel,const PlanNode&,State&,const DataFrameView& current,bool boundary) noexcept {
    auto* pending=kernel.streaming_rhythm.get();
    if(!pending || !pending->claimed || !pending->task)return Status::invalid_argument;
    if(!current.stamp.available)return Status::unavailable;
    // Called only after read_latest_row completed its actual owning copy.
    pending->input.input_ready=stage_receipt(*pending,r::StreamingStage::StreamingInputMaterialized);
    r::Frame frame;const auto prepared=streaming_frame(kernel,*pending,current,boundary,frame);if(prepared!=Status::ok)return prepared;
    return analyze_typed_streaming_frame(kernel,*pending,frame,current.stamp);
}
bool streaming_task_preserves_raw(const GraphTask& task) noexcept {
    return task.streaming_receipt && task.streaming_control==StreamingControlDisposition::None;
}
bool streaming_task_suppresses_routing(const GraphTask& task) noexcept {
    return task.streaming_receipt && task.streaming_finalized && task.streaming_control==StreamingControlDisposition::None &&
        (task.streaming_receipt->header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss ||
         task.streaming_receipt->header.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate);
}
namespace {
r::StreamingReason preflight_reason(Status status) noexcept {
    if(status==Status::exhausted || status==Status::overflow)return r::StreamingReason::VersionOverflow;
    return status==Status::invalid_argument?r::StreamingReason::InvalidBounds:r::StreamingReason::Layout;
}
void no_delivery_header(GraphTask& task,const StreamingRhythmPending& pending,Status status,r::StreamingReason reason,bool accepted) noexcept {
    auto& header=task.streaming_receipt->header;
    header.disposition=accepted?StreamingOutcomeDisposition::NoDeliveryMiss:StreamingOutcomeDisposition::RefusedBeforeUpdate;
    header.streaming_reason=reason;header.status_code=std::uint32_t(status);
    header.flags|=flag(StreamingOutcomeFlag::NumericRoutingSuppressed)|flag(StreamingOutcomeFlag::NoPublicationRollback);
    if(pending.failure_observer)header.flags|=flag(StreamingOutcomeFlag::ObserverRegistered);
    if(!accepted)header.flags|=flag(StreamingOutcomeFlag::RefusedBeforeUpdate);
    if(accepted){invalidate_streaming_public(task.states[task.node]);header.flags|=flag(StreamingOutcomeFlag::LivePublicInvalidated);}
}
void no_delivery(GraphTask& task,StreamingRhythmPending& pending,Status status,r::StreamingReason reason,bool accepted) noexcept {
    no_delivery_header(task,pending,status,reason,accepted);
    task.output_count=task.sink_count=task.history_count=task.sample_count=0;task.status=status;
    if(task.terminal!=TaskTerminal::Cancelled && task.terminal!=TaskTerminal::Stale)task.terminal=TaskTerminal::Failed;
    release_pending(pending);task.streaming_finalized=true;
}
bool mandatory_clock_known(const StreamingRhythmPending& pending,const r::ClockReading& publication) noexcept {
    return r::complete_dependency(pending.input.dependency) &&
        reading_reason(pending,publication)==r::StreamingReason::None && known(pending.input.input_ready) &&
        known(pending.result) && publication.ns>=pending.result.ns && publication.ns>=pending.input.input_ready.ns;
}
bool outcome_patch_key(const StreamingOutcomeHeader& header,const r::PublicationPatch& patch) noexcept {
    const auto& d=patch.diagnostics;
    return d[15]==header.prepared_context_generation && d[16]==header.producer_invocation &&
        d[17]==header.analysis_version && d[18]==header.kernel_profile;
}
void apply_live_payloads(StreamingRhythmPending& pending,const r::Output& raw,bool available) noexcept {
    if(!available)return;
    apply_rhythm_projection(raw,&pending.patch,std::span(pending.live).subspan(12,8));
    for(unsigned port=0;port<12;++port)if(pending.patch.legacy_present&(1U<<port))
        std::memcpy(pending.live[port].storage.data()+pending.live[port].planes[0].offset,&pending.patch.legacy[port],sizeof(float));
}
void apply_capture(GraphTask& task,StreamingRhythmPending& pending,unsigned port,FrameStamp stamp,bool present) noexcept {
    auto& state=task.states[task.node];auto& output=task.outputs[pending.output_indices[port]];
    auto& capture=pending.captures[port];capture.source.stamp=stamp;output.frame.apply_dense_capture(capture);
    apply_history_publication(task.nodes[task.node],state,PortId(port),pending.metadata[port],output.history);
    output.status=present?Status::ok:Status::unavailable;output.input_alias=false;output.publication_done=false;
    output.pending_routes=output.alias_readers=0;
}
void apply_port(GraphTask& task,StreamingRhythmPending& pending,unsigned port,bool available) noexcept {
    auto& state=task.states[task.node];
    const bool present=available && (port>=12 || (pending.patch.legacy_present&(1U<<port)));
    auto stamp=state.numeric_stamp;stamp.available=present;
    auto view=pending.live[port].view();if(!present)view=without_numeric_payload(view);
    state.numeric_outputs[port].actual=pending.live[port].actual;state.numeric_frames[port]={stamp,view};
    apply_capture(task,pending,port,stamp,present);
    task.used_outputs[pending.output_indices[port]]=1;task.output_order[port]=pending.output_indices[port];
}
void apply_streaming_cohort(GraphTask& task,StreamingRhythmPending& pending,const r::Output& raw,bool available) noexcept {
    auto& state=task.states[task.node];apply_live_payloads(pending,raw,available);
    auto stamp=pending.observation;stamp.available=available;stamp_state(state,stamp);
    state.numeric_marker=true;state.pending_discontinuity=false;
    for(unsigned port=0;port<20;++port)apply_port(task,pending,port,available);
    state.stats.produced+=20;task.output_count=20;task.streaming_publications_committed=true;
    task.status=Status::ok;task.terminal=TaskTerminal::Succeeded;
}
void issued_header(GraphTask& task,StreamingRhythmPending& pending,bool available) noexcept {
    auto& header=task.streaming_receipt->header;
    header.disposition=available?StreamingOutcomeDisposition::Issued:StreamingOutcomeDisposition::IssuedUnavailable;
    header.streaming_reason=available?r::StreamingReason::None:pending.reason==r::StreamingReason::None?r::StreamingReason::ClockUnavailable:pending.reason;
    header.status_code=std::uint32_t(available?Status::ok:Status::unavailable);
    header.flags|=flag(StreamingOutcomeFlag::CohortIssued)|flag(StreamingOutcomeFlag::NoPublicationRollback);
    if(pending.output_observer)header.flags|=flag(StreamingOutcomeFlag::ObserverRegistered);
    if(!available)header.flags|=flag(StreamingOutcomeFlag::CohortUnavailable);
    if(known(pending.result))header.flags|=flag(StreamingOutcomeFlag::CompletionAttached);
    release_pending(pending);task.streaming_finalized=true;
}
void publication_failure(const OperationKernelState& kernel,StreamingRhythmPending& pending,r::ClockReading publication) noexcept {
    if(pending.binding_failure!=r::StreamingReason::None)pending.reason=pending.binding_failure;
    if(pending.provider_invalid)pending.reason=r::StreamingReason::IncompatibleClockEpoch;
    if(known(pending.result) && reading_reason(pending,publication)==r::StreamingReason::None && publication.ns<pending.result.ns)
        pending.reason=r::StreamingReason::CounterOrder;
    if(kernel.rhythm->timing_failure()!=r::StreamingReason::None && pending.reason==r::StreamingReason::None)pending.reason=kernel.rhythm->timing_failure();
}
bool selected_tempo_bound(const GraphTask& task) noexcept {
    return task.profile.streaming_selected_tempo && task.profile.streaming_pcm_energy &&
        task.nodes[task.node].node.id==task.profile.streaming_pcm_energy->analyzer_node;
}
bool build_patch(const GraphTask& task,OperationKernelState& kernel,StreamingRhythmPending& pending,r::ClockReading publication) noexcept {
    const auto& header=task.streaming_receipt->header;
    const r::PublicationInput input{header.prepared_context_generation,header.producer_invocation,header.analysis_version,
        header.kernel_profile,15,publication,r::PublicationBoundary::OwnerCohortLinearization};
    if(!selected_tempo_bound(task))return kernel.rhythm->publication(input,pending.patch);
    const auto& source=pending.tempo.alternate;
    return kernel.rhythm->publication(input,pending.patch,source?&*source:nullptr,pending.tempo.selected);
}
bool prepare_patch(GraphTask& task,OperationKernelState& kernel,StreamingRhythmPending& pending,r::ClockReading publication,bool& available) noexcept {
    if(!build_patch(task,kernel,pending,publication) || !outcome_patch_key(task.streaming_receipt->header,pending.patch)){
        no_delivery(task,pending,Status::invalid_argument,r::StreamingReason::InternalInvariant,true);return false;
    }
    available=pending.patch.available;
    if(!available)return true;
    const auto valid=validate_rhythm_projection(kernel.rhythm->output(),&pending.patch);
    if(valid!=Status::ok){no_delivery(task,pending,valid,preflight_reason(valid),true);return false;}
    return true;
}
bool preflight_accepted(GraphTask& task,StreamingRhythmPending& pending,const r::Output& raw) noexcept {
    auto& header=task.streaming_receipt->header;
    header.flags&=~flag(StreamingOutcomeFlag::OwnershipPreflightSucceeded);
    const auto preflight=preflight_streaming(task,pending,&raw,true);
    if(preflight!=Status::ok){no_delivery(task,pending,preflight,preflight_reason(preflight),true);return false;}
    header.flags|=flag(StreamingOutcomeFlag::OwnershipPreflightSucceeded);
    return true;
}
void publish_contextual_accent(const GraphTask& task,const OperationKernelState& kernel,
    const StreamingContextualAccentSink& sink,r::ClockReading publication) noexcept {
    if(!sink.receive || task.streaming_receipt->header.disposition!=StreamingOutcomeDisposition::Issued)return;
    if(const auto* accent=kernel.rhythm->contextual_accent())
        sink.receive(sink.user,*task.streaming_receipt,task.event,publication.ns,*accent);
}
void publish_energy_statistics(const GraphTask& task,const OperationKernelState& kernel) noexcept {
    const auto& binding=task.profile.streaming_pcm_energy;
    if(!binding || !binding->observe_statistics || task.nodes[task.node].node.id!=binding->analyzer_node)return;
    if(const auto* values=kernel.rhythm->energy_phase_statistics())binding->observe_statistics(binding->user,*values);
}
void publish_selected_tempo(const GraphTask& task,const StreamingRhythmPending& pending,r::ClockReading publication) noexcept {
    if(!selected_tempo_bound(task))return;
    const auto& sink=*task.profile.streaming_selected_tempo;
    sink.receive(sink.user,*task.streaming_receipt,task.event,publication.ns,pending.tempo);
}
bool finalize_accepted(GraphTask& task,OperationKernelState& kernel,StreamingRhythmPending& pending,r::StageReceipt owner_fence) noexcept {
    const auto& raw=kernel.rhythm->output();
    if(!preflight_accepted(task,pending,raw))return false;
    // Only the NEW owner clock call is after this live fence. The completed
    // worker's older input/stages are never compared against a later ACK.
    include_causal_predecessor(pending.current_sample,owner_fence);
    const auto publication=sample_clock(pending);publication_failure(kernel,pending,publication);
    bool available=mandatory_clock_known(pending,publication) && kernel.rhythm->timing_failure()==r::StreamingReason::None;
    if(available && !prepare_patch(task,kernel,pending,publication,available))return false;
    if(!available && pending.reason==r::StreamingReason::None)pending.reason=reading_reason(pending,publication);
    apply_streaming_cohort(task,pending,raw,available);issued_header(task,pending,available);
    publish_contextual_accent(task,kernel,pending.contextual_accent,publication);
    publish_selected_tempo(task,pending,publication);
    publish_energy_statistics(task,kernel);
    return true;
}
r::StreamingReason discarded_context_reason(const GraphTask& task) noexcept {
    if(task.streaming_receipt->header.flags&flag(StreamingOutcomeFlag::ContextRetired))return r::StreamingReason::RetiredContext;
    return task.terminal==TaskTerminal::Cancelled?r::StreamingReason::Cancelled:r::StreamingReason::StaleLineage;
}
bool discarded_context(const GraphTask& task,bool current) noexcept {
    return !current || task.terminal==TaskTerminal::Cancelled || task.terminal==TaskTerminal::Stale || task.terminal==TaskTerminal::Failed;
}
bool discard_unissued(GraphTask& task,OperationKernelState& kernel,StreamingRhythmPending& pending,bool current) noexcept {
    const auto& header=task.streaming_receipt->header;
    if(!pending.acceptance.accepted){
        no_delivery(task,pending,task.status==Status::ok?Status::invalid_argument:task.status,
            header.streaming_reason==r::StreamingReason::None?r::StreamingReason::InputRejected:header.streaming_reason,false);return true;
    }
    if(discarded_context(task,current)){
        no_delivery(task,pending,task.status==Status::ok?Status::unavailable:task.status,
            discarded_context_reason(task),true);return true;
    }
    const auto failure=kernel.rhythm->timing_failure();
    if(failure!=r::StreamingReason::IdentityOverflow && failure!=r::StreamingReason::InternalInvariant)return false;
    no_delivery(task,pending,Status::overflow,failure,true);return true;
}
}
void invalidate_streaming_public(State& state) noexcept {
    state.numeric_stamp.available=false;state.numeric_marker=false;
    for(auto& frame:state.numeric_frames){frame.stamp.available=false;if(auto* numeric=std::get_if<NumericView>(&frame.payload))*numeric=without_numeric_payload(*numeric);}
    for(auto& history:state.history_sources)history={};
    std::fill(state.history_stream_sizes.begin(),state.history_stream_sizes.end(),0);
}
void invalidate_corrected_public(std::span<State> states) noexcept {
    for(auto& state:states)if(corrected_streaming(state))invalidate_streaming_public(state);
}
bool finalize_streaming_task(GraphTask& task,bool current,bool output_observer,bool failure_observer,
    r::StreamingReason clock_failure,r::StageReceipt& owner_fence) noexcept {
    if(!task.streaming_receipt || task.streaming_control!=StreamingControlDisposition::None)return true;
    auto* kernel=StreamingRhythmAccess::get(task.states[task.node]);auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    if(!pending || pending->task!=&task || !pending->claimed)return false;
    if(clock_failure!=r::StreamingReason::None)pending->binding_failure=clock_failure;
    pending->output_observer=output_observer;pending->failure_observer=failure_observer;
    if(pending->acceptance.accepted)accepted_header(task,pending->acceptance);
    const bool issued=!discard_unissued(task,*kernel,*pending,current) && finalize_accepted(task,*kernel,*pending,owner_fence);
    // All fresh worker/owner samples are predecessors of subsequent dispatches
    // and owner samples, even if this invocation did not publish numeric data.
    include_causal_predecessor(owner_fence,pending->current_sample);
    return issued;
}
r::StreamingReason streaming_clock_failure(const GraphTask& task) noexcept {
    if(!streaming_task_preserves_raw(task))return r::StreamingReason::None;
    if(task.streaming_finalized){
        const auto reason=task.streaming_receipt->header.streaming_reason;
        return reason==r::StreamingReason::CounterOrder || reason==r::StreamingReason::IncompatibleClockEpoch?reason:r::StreamingReason::None;
    }
    const auto* kernel=StreamingRhythmAccess::get(task.states[task.node]);const auto* pending=kernel?kernel->streaming_rhythm.get():nullptr;
    if(!pending || pending->task!=&task || !pending->claimed)return r::StreamingReason::None;
    if(pending->binding_failure==r::StreamingReason::CounterOrder || pending->binding_failure==r::StreamingReason::IncompatibleClockEpoch)return pending->binding_failure;
    if(pending->provider_invalid)return r::StreamingReason::IncompatibleClockEpoch;
    return pending->reason==r::StreamingReason::CounterOrder || kernel->rhythm->timing_failure()==r::StreamingReason::CounterOrder?
        r::StreamingReason::CounterOrder:r::StreamingReason::None;
}
}
