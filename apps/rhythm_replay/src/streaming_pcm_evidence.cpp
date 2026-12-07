#include "streaming_pcm_evidence.h"
#include "streaming_pcm_cohort.h"
#include <domain/music/rhythm_projection.h>
#include <rhythm_replay/window_timing.h>
#include <dsp_kernels/detail/float_publication.h>
#include <algorithm>
#include <bit>
#include <limits>

namespace rhythm_replay::detail {
struct StreamingPcmEvidence::Impl:StreamingEvidenceState {StreamingPcmCohort cohort;};
std::optional<std::uint64_t> sample_receiver_clock(const StreamingEvidenceState& state,std::uint64_t epoch,
    std::uint64_t not_before) noexcept {
    if(state.errors || state.settings.timing_kind!=2 ||
       !state.settings.receiver_clock.sample_clock || !state.settings.timing_policy)return {};
    const auto& mapping=state.settings.timing_policy->mapping;
    constexpr auto fields=1|2|4|8|16|32|1024;
    if((mapping.flags&fields)!=fields || !mapping.mapping_ref || !mapping.provider_epoch || mapping.source_epoch!=epoch ||
       not_before<mapping.valid_ns_begin || not_before<mapping.monotonic_origin_ns)return {};
    const auto& clock=state.settings.receiver_clock;
    const auto observed=clock.sample_clock(clock.user);
    if(observed.flags!=7 || observed.reason || observed.observed_provider_epoch!=mapping.provider_epoch ||
       observed.ns<not_before || observed.ns>mapping.valid_ns_end)return {};
    return observed.ns;
}
StreamingTempoReceiverStatus qualify_tempo_receiver(const StreamingSelectedTempoRecord& row,
    const dsp_kernels::rhythm::ClockMappingRecord& mapping) noexcept {
    using Method=dsp_kernels::rhythm::SelectedTempoMethod;
    using Status=StreamingTempoReceiverStatus;
    const auto& value=row.value.selected;
    if(value.method==Method::None)return Status::Unavailable;
    if(value.timing_status!=dsp_kernels::rhythm::TemporalStatus::CertifiedFresh ||
        !value.bpm || !value.ready_ns || !value.expiry_s || !row.receiver_ns ||
        *value.ready_ns>row.owner_ns || row.owner_ns>*row.receiver_ns)return Status::Uncertified;
    const auto observed=dsp_kernels::rhythm::mapped_time(mapping,*row.receiver_ns);
    if(!observed)return Status::Uncertified;
    if(observed->bounds.upper<=value.expiry_s->lower)return Status::Accepted;
    return observed->bounds.lower>value.expiry_s->upper?Status::Expired:Status::Uncertified;
}
namespace {
void reset_run(StreamingEvidenceState& state) noexcept {
    state.failures_used=0;state.used=0;state.emitted=0;state.errors=0;
    state.finished=false;state.prepared=true;
    state.contextual_used=0;state.contextual_error=false;
    state.tempo_used=0;state.tempo_delivered=0;state.tempo_error=false;
}
void dependency(StreamingEvidenceState& state,StreamingPcmCohort& cohort) noexcept {
    const auto& receipt=cohort.receipt;
    const auto record=receipt.ingress_ticket?state.ledger->find(receipt.prepared_context_generation,*receipt.ingress_ticket):std::nullopt;
    if(!record || !receipt.producer_invocation || !*receipt.producer_invocation) {
        state.errors|=MissingDependency;return;
    }
    cohort.record.dependency={record->ticket,record->accepted_source_end,record->offer_monotonic_ns};
    cohort.record.flags|=HasDependency;
    if(record->offer_flags==7 && !record->offer_reason)cohort.record.flags|=HasSourceOffer;
}
void callback_time(StreamingEvidenceState& state,StreamingPcmCohort& cohort,const StreamingPublicationReceipt& receipt) noexcept {
    auto& record=cohort.record;
    if(!record.complete_mask) {
        record.publication[2]=state.ledger->source_frontier_end();
        if(receipt.monotonic_ns){record.publication[0]=*receipt.monotonic_ns;record.flags|=HasFirstClock;}
    }
    record.publication[3]=state.ledger->source_frontier_end();
    if(!receipt.monotonic_ns){state.errors|=MissingClock;return;}
    if((record.flags&HasLastClock) && *receipt.monotonic_ns<record.publication[1])state.errors|=MissingClock;
    record.publication[1]=*receipt.monotonic_ns;record.flags|=HasLastClock;
}
void validate_cohort_window(StreamingEvidenceState& state,const StreamingPcmCohort& cohort) noexcept {
    namespace profile=signal_contracts::streaming_rhythm_profile;
    const auto content=window_content_time(cohort.stamp,profile::analysis_rate_hz);
    if(cohort.stamp.epoch!=state.settings.source_clock_epoch || cohort.stamp.sample_count!=profile::fft_size ||
       (!content.available() && content.status!=WindowTimingStatus::FrequencyDependentLatency))state.errors|=InvalidPayload;
    if(!content.available())state.errors|=MissingContent;
    if(state.used && cohort.record.key[6]<=state.records[state.used-1].key[6])state.errors|=DuplicatePort;
}
void retain_estimates(const StreamingPcmCohort& cohort,StreamingDecisionFrameRecord& destination) noexcept {
    namespace projection=domain::rhythm_projection;
    constexpr auto grid=std::size_t(projection::EstimateRow::RhythmGrid)*projection::estimates.size();
    constexpr auto dynamics=std::size_t(projection::EstimateRow::TempoDynamics)*projection::estimates.size();
    if(cohort.record.status[0]!=0 || !(cohort.record.available_mask&1))return;
    const auto estimates=cohort.payload.begin()+StreamingPcmCohort::offsets[0];
    std::copy_n(estimates+grid,destination.grid_estimate.size(),destination.grid_estimate.begin());
    std::copy_n(estimates+dynamics,destination.tempo_dynamics.size(),destination.tempo_dynamics.begin());
}
void retain_timing_decision(const StreamingPcmCohort& cohort,StreamingDecisionFrameRecord& destination) noexcept {
    const auto& record=cohort.record;
    retain_estimates(cohort,destination);
    if(record.status[6]==0 && (record.available_mask&64)){
        const auto diagnostics=cohort.payload.begin()+StreamingPcmCohort::offsets[6];
        std::copy_n(diagnostics+StreamingDecisionFrameRecord::forecast_begin,destination.forecast.size(),destination.forecast.begin());
        for(std::size_t i=0;i<destination.refinement.size();++i)
            destination.refinement[i]=diagnostics[StreamingDecisionFrameRecord::refinement_columns[i]];
    }
}
void retain_decision(const StreamingPcmCohort& cohort,StreamingDecisionFrameRecord& destination) noexcept {
    const auto& record=cohort.record;
    retain_timing_decision(cohort,destination);
    if(record.status[1]==0 && (record.available_mask&2))
        std::copy_n(cohort.payload.begin()+StreamingPcmCohort::offsets[1],
            std::size_t(record.shapes[1][0])*record.shapes[1][1],destination.alternatives.begin());
    if(record.status[4]==0 && (record.available_mask&16))
        std::copy_n(cohort.payload.begin()+StreamingPcmCohort::offsets[4],destination.state.size(),destination.state.begin());
    if(record.status[5]==0 && (record.available_mask&32))
        std::copy_n(cohort.payload.begin()+StreamingPcmCohort::offsets[5],
            std::size_t(record.shapes[5][0])*record.shapes[5][1],destination.changes.begin());
    if(record.status[7]==0 && (record.available_mask&128))
        std::copy_n(cohort.payload.begin()+StreamingPcmCohort::offsets[7],destination.octave.size(),destination.octave.begin());
}
void record_receiver_acceptance(const StreamingEvidenceState& state,StreamingFrameRecord& record) noexcept {
    constexpr auto required=HasDependency|HasFirstClock|HasLastClock|HasOutcome;
    if((record.flags&required)!=required || !state.settings.timing_policy)return;
    const auto& mapping=state.settings.timing_policy->mapping;
    if(record.publication[0]<mapping.valid_ns_begin || record.publication[0]<mapping.monotonic_origin_ns)return;
    const auto observed=sample_receiver_clock(state,record.key[0],record.publication[1]);
    if(!observed)return;
    record.receiver_acceptance_ns=*observed;
    record.receiver_source_frontier_end=state.ledger->source_frontier_end();
    record.flags|=HasReceiverAcceptance;
}
void receive_selected_tempo(StreamingEvidenceState& state,const StreamingFrameRecord& record,const StreamingTimingFrameRecord& timing) noexcept {
    if(!state.settings.selected_tempo || timing.control!=dataflow_runtime::StreamingControlDisposition::None)return;
    if(state.tempo_delivered>=state.tempo_used || !state.settings.timing_policy){state.tempo_error=true;return;}
    auto& tempo=state.selected_tempos[state.tempo_delivered++];
    if(tempo.key!=timing.outcome.header || tempo.ingress!=record.dependency[0]){state.tempo_error=true;return;}
    if(record.flags&HasReceiverAcceptance)tempo.receiver_ns=record.receiver_acceptance_ns;
    tempo.receiver_status=qualify_tempo_receiver(tempo,state.settings.timing_policy->mapping);
}
void retain_cohort_records(StreamingEvidenceState& state,const StreamingPcmCohort& cohort) noexcept {
    const auto index=state.used;
    state.records[index]=cohort.record;
    state.timing_records[index]=cohort.timing;
    retain_decision(cohort,state.decision_records[index]);
    ++state.used;
    if(cohort.timing.control==dataflow_runtime::StreamingControlDisposition::None)
        record_receiver_acceptance(state,state.records[index]);
    receive_selected_tempo(state,state.records[index],state.timing_records[index]);
    if(state.energy_phase)state.energy_phase->assess(state,state.records[index],
        state.timing_records[index],state.decision_records[index]);
}
void retain_cohort(StreamingEvidenceState& state,StreamingPcmCohort& cohort) noexcept {
    validate_cohort_window(state,cohort);
    cohort.extract(state.errors);cohort.fingerprint();
    if(state.settings.timing_kind==2 && cohort.timing.control==dataflow_runtime::StreamingControlDisposition::None && !(cohort.record.flags&HasOutcome))state.errors|=MissingDependency;
    if(!cohort.record.timing_kind)cohort.record.timing_kind=state.settings.timing_kind;
    if(state.used==state.records.size() || state.used==state.timing_records.size() || state.used==state.decision_records.size())state.errors|=RecordCapacity;
    else retain_cohort_records(state,cohort);
    cohort.active=false;
}
struct EvidenceBuffers {
    StreamingEvidenceSettings settings;
    std::vector<StreamingFrameRecord> records;
    std::vector<StreamingTimingFrameRecord> timing;
    std::vector<StreamingDecisionFrameRecord> decisions;
    std::vector<dataflow_runtime::StreamingPublicationReceipt> failures;
    std::vector<StreamingContextualAccentRecord> contextual;
    std::vector<StreamingSelectedTempoRecord> tempo;
    std::unique_ptr<StreamingEnergyPhase> energy_phase;
    explicit EvidenceBuffers(const StreamingEvidenceSettings& value):settings(value),records(value.frame_capacity),
        timing(value.frame_capacity),decisions(value.frame_capacity),failures(value.frame_capacity),
        contextual(value.postdurational_accents?value.frame_capacity:0),
        tempo(value.selected_tempo?value.frame_capacity:0),
        energy_phase(value.energy_phase?std::make_unique<StreamingEnergyPhase>(value):nullptr){}
    void commit(StreamingEvidenceState& state) noexcept {
        state.settings=std::move(settings);state.records=std::move(records);
        state.timing_records=std::move(timing);state.decision_records=std::move(decisions);
        state.failures=std::move(failures);state.contextual_accents=std::move(contextual);
        state.selected_tempos=std::move(tempo);
        state.energy_phase=std::move(energy_phase);reset_run(state);
    }
};
bool valid_failure(const dataflow_runtime::StreamingPublicationReceipt& receipt,std::uint64_t context) noexcept {
    const auto& header=receipt.header;using D=dataflow_runtime::StreamingOutcomeDisposition;
    const auto expected=header.disposition==D::NoDeliveryMiss?15:header.disposition==D::RefusedBeforeUpdate?11:0;
    return expected && header.key_presence_mask==expected && header.prepared_context_generation==context &&
        !header.reserved35 && !header.reserved38 && !(header.flags&~4095U) && std::uint32_t(header.streaming_reason)<=16 && receipt.outer.identity_mask==31;
}
bool start_cohort(StreamingEvidenceState& state,StreamingPcmCohort& cohort,
                  const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    if(cohort.active && !cohort.matches(event,receipt)) {
        state.errors|=MismatchedCohort;
        if(cohort.receipt.producer_invocation==receipt.producer_invocation)return false;
        state.errors|=IncompleteCohort;cohort.active=false;
    }
    if(cohort.active)return true;
    if(!cohort.begin(event,receipt)){state.errors|=InvalidPayload;return false;}
    dependency(state,cohort);return true;
}
bool copy_legacy_port(StreamingEvidenceState& state,StreamingPcmCohort& cohort,const dataflow_runtime::NumericPortFrameView& event) noexcept {
    if(cohort.timing.legacy_complete_mask&(1u<<event.identity.port)){state.errors|=DuplicatePort;return false;}
    if(cohort.copy_legacy(event.identity.port,event))return true;
    state.errors|=InvalidPayload;return false;
}
bool copy_projection_port(StreamingEvidenceState& state,StreamingPcmCohort& cohort,
    const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    const auto index=std::size_t(event.identity.port-12);
    if(cohort.record.complete_mask&(1u<<index)){state.errors|=DuplicatePort;return false;}
    callback_time(state,cohort,receipt);
    if(cohort.copy(index,event))return true;
    state.errors|=InvalidPayload;return false;
}
void observe_selected(StreamingEvidenceState& state,StreamingPcmCohort& cohort,
                      const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    if(!start_cohort(state,cohort,event,receipt))return;
    if(event.status!=signal_contracts::Status::ok && event.status!=signal_contracts::Status::unavailable)state.errors|=InvalidPayload;
    const bool copied=event.identity.port<12?copy_legacy_port(state,cohort,event):copy_projection_port(state,cohort,event,receipt);
    if(!copied)return;
    if(cohort.record.complete_mask==255 && (state.settings.timing_kind==1 || cohort.timing.legacy_complete_mask==4095))retain_cohort(state,cohort);
}
}
StreamingPcmEvidence::StreamingPcmEvidence():impl_(std::make_unique<Impl>()) {
    // Warm Qt's selected SHA256 backend outside the processing interval. This
    // build uses Qt's fixed builtin context; resultView avoids an output copy.
    impl_->cohort.hash.addData(QByteArrayView("",0));
    (void)impl_->cohort.hash.resultView();impl_->cohort.hash.reset();
}
StreamingPcmEvidence::~StreamingPcmEvidence()=default;
bool StreamingPcmEvidence::prepare(const StreamingEvidenceSettings& settings) {
    auto& state=*impl_;
    if(state.ledger->active() || state.cohort.active || (state.prepared && !state.finished))return false;
    if(settings.analyzer<0 || !settings.source_rate || !settings.ingress_capacity || !settings.frame_capacity || settings.frame_capacity>1456)return false;
    EvidenceBuffers buffers(settings);
    if(state.local_ledger.prepare(settings.ingress_capacity,settings.prepared_context_generation)!=StreamingIngressStatus::Ok)return false;
    state.ledger=&state.local_ledger;state.external_ledger=false;
    buffers.commit(state);
    return true;
}
bool StreamingPcmEvidence::prepare(const StreamingEvidenceSettings& settings,StreamingIngressLedger& ledger) {
    auto& state=*impl_;
    if(state.ledger->active() || state.cohort.active || (state.prepared && !state.finished))return false;
    if(settings.analyzer<0 || !settings.source_rate || !settings.frame_capacity || settings.frame_capacity>1456 ||
        settings.ingress_capacity!=ledger.capacity() || settings.prepared_context_generation!=ledger.context_generation() || ledger.active())return false;
    EvidenceBuffers buffers(settings);
    state.local_ledger=StreamingIngressLedger{};state.ledger=&ledger;state.external_ledger=true;
    buffers.commit(state);return true;
}
StreamingIngressStatus StreamingPcmEvidence::accepted(std::uint64_t context,std::uint64_t ticket,
    std::int64_t begin,std::uint64_t count,std::uint64_t offer) noexcept {
    const auto status=impl_->ledger->accept(context,ticket,begin,count,offer);
    if(status!=StreamingIngressStatus::Ok)impl_->errors|=BadIngress;
    return status;
}
StreamingIngressStatus StreamingPcmEvidence::terminal(std::uint64_t context,const dataflow_runtime::NumericTerminalEvent& event) noexcept {
    const auto status=impl_->external_ledger?(context==impl_->ledger->context_generation()?StreamingIngressStatus::Ok:StreamingIngressStatus::ContextMismatch):
        impl_->ledger->terminal(context,event.ticket);
    if(status!=StreamingIngressStatus::Ok || event.status!=signal_contracts::Status::ok)impl_->errors|=BadTerminal;
    if(event.terminal!=dataflow_runtime::NumericTerminal::Succeeded && event.terminal!=dataflow_runtime::NumericTerminal::NoResult)
        impl_->errors|=BadTerminal;
    return status;
}
void StreamingPcmEvidence::observe(const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    auto& state=*impl_;
    if(state.energy_phase && state.prepared && !state.finished)state.energy_phase->observe(event,receipt,state);
    if(event.direction!=domain::PortDirection::Output || event.identity.node!=state.settings.analyzer ||
       event.identity.port>19)return;
    if(!state.prepared || state.finished){state.errors|=ProcessingFailure;return;}
    observe_selected(state,state.cohort,event,receipt);
}
namespace {
bool admit_failure_record(StreamingEvidenceState& state,const dataflow_runtime::StreamingPublicationReceipt& receipt) noexcept {
    if(!valid_failure(receipt,state.settings.prepared_context_generation)){state.errors|=InvalidPayload;return false;}
    const auto used=std::span(state.failures).first(state.failures_used);
    if(std::ranges::any_of(used,[&](const auto& value){return value.header.producer_invocation==receipt.header.producer_invocation;})){
        state.errors|=DuplicatePort;return false;
    }
    if(state.failures_used==state.failures.size()){state.errors|=RecordCapacity;return false;}
    return true;
}
}

void StreamingPcmEvidence::observe_failure(const std::optional<dataflow_runtime::StreamingPublicationReceipt>& receipt) noexcept {
    auto& state=*impl_;state.errors|=ProcessingFailure;
    if(!receipt || !state.prepared || state.finished){state.errors|=MissingDependency;return;}
    if(!admit_failure_record(state,*receipt))return;
    state.failures[state.failures_used++]=*receipt;
}
void StreamingPcmEvidence::emitted_target_samples(std::uint64_t count) noexcept {
    if(count>UINT64_MAX-impl_->emitted){impl_->errors|=ProcessingFailure;return;}
    impl_->emitted+=count;
}
void StreamingPcmEvidence::processing_failed() noexcept {impl_->errors|=ProcessingFailure;}
void StreamingPcmEvidence::observe_contextual_accent(const dataflow_runtime::StreamingPublicationReceipt& receipt,
    std::uint64_t ingress,std::uint64_t publication_ns,const dsp_kernels::rhythm::ContextualAccent& accent) noexcept {
    auto& state=*impl_;
    const auto& key=receipt.header;
    const auto record=state.ledger->find(key.prepared_context_generation,ingress);
    if(!record || state.finished || state.contextual_used>=state.contextual_accents.size() ||
        key.disposition!=dataflow_runtime::StreamingOutcomeDisposition::Issued || key.key_presence_mask!=15 ||
        receipt.outer.analyzer_node_id!=state.settings.analyzer || !accent.result_ready_ns ||
        *accent.result_ready_ns>publication_ns){
        state.contextual_error=true;return;
    }
    state.contextual_accents[state.contextual_used++]={key,ingress,record->accepted_source_end,publication_ns,accent};
}
void StreamingPcmEvidence::observe_selected_tempo(const dataflow_runtime::StreamingPublicationReceipt& receipt,
    std::uint64_t ingress,std::uint64_t publication_ns,const dataflow_runtime::StreamingTempoSelectionReceipt& value) noexcept {
    using D=dataflow_runtime::StreamingOutcomeDisposition;
    auto& state=*impl_;
    const auto& key=receipt.header;
    const auto record=state.ledger->find(key.prepared_context_generation,ingress);
    if(!record || state.finished || state.tempo_used>=state.selected_tempos.size() || key.key_presence_mask!=15 ||
        receipt.outer.analyzer_node_id!=state.settings.analyzer ||
        (key.disposition!=D::Issued && key.disposition!=D::IssuedUnavailable)){state.tempo_error=true;return;}
    state.selected_tempos[state.tempo_used++]={key,ingress,record->accepted_source_end,publication_ns,value};
}
namespace {
bool contextual_delivery_complete(const StreamingEvidenceState& state) noexcept {
    std::size_t count=0;
    for(std::size_t i=0;i<state.used;++i){
        const auto& key=state.timing_records[i].outcome.header;
        if(key.disposition!=dataflow_runtime::StreamingOutcomeDisposition::Issued)continue;
        if(count>=state.contextual_used || state.contextual_accents[count].key!=key ||
            state.contextual_accents[count].ingress!=state.records[i].dependency[0])return false;
        ++count;
    }
    return count==state.contextual_used;
}
void finish_sidecar_delivery(StreamingEvidenceState& state) noexcept {
    if(state.settings.postdurational_accents && !contextual_delivery_complete(state))state.contextual_error=true;
    if(state.tempo_delivered!=state.tempo_used)state.tempo_error=true;
}
}
void StreamingPcmEvidence::finish() noexcept {
    auto& state=*impl_;
    if(state.cohort.active)state.errors|=IncompleteCohort;
    if(state.ledger->active())state.errors|=BadTerminal;
    if(state.ledger->accepted_samples()!=state.settings.intended_source_samples)state.errors|=IncompleteInput;
    const auto expected=signal_contracts::streaming_rhythm_profile::complete_analysis_windows(state.emitted);
    if(expected!=state.used)state.errors|=WrongFrameCount;
    finish_sidecar_delivery(state);
    state.finished=true;
}
bool StreamingPcmEvidence::complete() const noexcept {return impl_->prepared && impl_->finished && !impl_->errors && !impl_->tempo_error;}
std::size_t StreamingPcmEvidence::frame_count() const noexcept {return impl_->used;}
const StreamingIngressLedger& StreamingPcmEvidence::ledger() const noexcept {return *impl_->ledger;}
QJsonObject StreamingPcmEvidence::report(const StreamingEvidenceIdentity& identity) const {
    const StreamingEvidenceOwnership ownership{sizeof(StreamingPcmEvidence),sizeof(Impl),sizeof(StreamingPcmCohort)-sizeof(impl_->cohort.payload)};
    return streaming_evidence_report(*impl_,identity,ownership);
}
}
