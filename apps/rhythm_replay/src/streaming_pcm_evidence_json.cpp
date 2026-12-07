#include "streaming_pcm_evidence_state.h"
#include <domain/music/rhythm_projection.h>
#include <rhythm_replay/window_timing.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <QJsonArray>
#include <QByteArray>
#include <QCryptographicHash>
#include <array>
#include <bit>
#include <span>

namespace rhythm_replay::detail {
namespace geometry=signal_contracts::streaming_rhythm_profile;
const char* streaming_evidence_profile_id(bool corrected,bool source_prefix) noexcept {
    if(corrected)return "streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2";
    if(source_prefix)return "streaming-r4.shared-peak96.36k4096h600.diagnostic-source-prefix.v1";
    return "streaming-r4.shared-peak96.36k4096h600.v1";
}
QJsonObject streaming_adaptive_refinement_json(const StreamingAdaptiveRefinement& value) {
    return {{"maximum_period_frames",qint64(value.maximum_period_frames)},{"stable_frames",qint64(value.stable_frames)}};
}
namespace {
QJsonValue null() {return QJsonValue(QJsonValue::Null);}
QJsonValue exact(std::uint64_t value) {return QString::number(qulonglong(value));}
QJsonValue signed_exact(std::int64_t value) {return QString::number(qlonglong(value));}
QJsonValue optional_exact(bool present,std::uint64_t value) {return present?exact(value):null();}
QJsonValue optional_number(bool present,double value) {return present?QJsonValue(value):null();}
QJsonObject availability(bool present,const char* reason) {
    return {{"availability",present?"available":"unavailable"},{"reason",present?null():QJsonValue(reason)}};
}
signal_contracts::FrameStamp stamp(const StreamingFrameRecord& record) {
    signal_contracts::FrameStamp value;
    value.sample_begin=record.sample_begin;value.sample_count=record.sample_count;
    value.has_sample_interval=record.flags&HasInterval;
    value.frequency_dependent_latency=record.flags&FrequencyDependent;
    value.latency_seconds={record.delay_numerator,record.delay_denominator};
    return value;
}
WindowContentTiming timing(const StreamingFrameRecord& record) {return window_content_time(stamp(record),geometry::analysis_rate_hz);}
const char* timing_reason(WindowTimingStatus status) {
    switch(status) {
    case WindowTimingStatus::Available:return "available";
    case WindowTimingStatus::MissingInterval:return "missing_interval";
    case WindowTimingStatus::InvalidInterval:return "invalid_interval";
    case WindowTimingStatus::FrequencyDependentLatency:return "frequency_dependent_latency";
    }
    return "invalid_interval";
}
QJsonObject key(const StreamingFrameRecord& record) {
    constexpr std::array names{"epoch","producer_epoch","generation","graph_revision","sequence",
                               "source_sequence","producer_invocation","prepared_context_generation"};
    QJsonObject result;
    for(std::size_t index=0;index<names.size();++index)result[names[index]]=exact(record.key[index]);
    const bool invocation=record.flags&HasInvocation;
    result["producer_invocation"]=optional_exact(invocation,record.key[6]);
    result["availability"]=invocation?"available":"unavailable";
    result["reason"]=invocation?null():QJsonValue("missing_producer_invocation");
    return result;
}
QJsonObject window(const StreamingFrameRecord& record) {
    const auto mapped=timing(record);
    const bool present=record.flags&HasInterval;
    const bool mapped_valid=mapped.available() || mapped.status==WindowTimingStatus::FrequencyDependentLatency;
    const bool valid=mapped_valid && record.sample_count==geometry::fft_size && record.tick_numerator>0 && record.tick_denominator;
    auto result=availability(valid,mapped_valid?"invalid_interval":timing_reason(mapped.status));
    result["target_sample_begin"]=present?signed_exact(record.sample_begin):null();
    result["target_sample_count"]=optional_exact(present,record.sample_count);
    result["stamp_ticks"]=signed_exact(record.stamp_ticks);
    result["tick_numerator"]=signed_exact(record.tick_numerator);
    result["tick_denominator"]=exact(record.tick_denominator);
    result["nominal_delay_numerator"]=signed_exact(record.delay_numerator);
    result["nominal_delay_denominator"]=exact(record.delay_denominator);
    result["latency_samples"]=exact(record.latency_samples);
    result["frequency_dependent_latency"]=bool(record.flags&FrequencyDependent);
    result["discontinuity"]=bool(record.flags&Discontinuity);
    return result;
}
QJsonObject content(const StreamingFrameRecord& record) {
    const auto mapped=timing(record);
    auto result=availability(mapped.available(),timing_reason(mapped.status));
    result["start_s"]=optional_number(mapped.available(),mapped.start_s);
    result["center_s"]=optional_number(mapped.available(),mapped.center_s);
    result["end_exclusive_s"]=optional_number(mapped.available(),mapped.end_s);
    return result;
}
QJsonObject dependency(const StreamingFrameRecord& record,std::uint32_t source_rate) {
    const bool present=record.flags&HasDependency;
    auto result=availability(present,"missing_dependency");
    result["scope"]="triggering_feature_window";
    result["ingress_ticket"]=optional_exact(present,record.dependency[0]);
    result["accepted_source_end"]=optional_exact(present,record.dependency[1]);
    result["offer_monotonic_ns"]=optional_exact(record.flags&HasSourceOffer,record.dependency[2]);
    result["available_source_s"]=optional_number(present,double(record.dependency[1])/source_rate);
    return result;
}
QJsonObject publication(const StreamingFrameRecord& record,const StreamingTimingFrameRecord& timing,std::uint32_t source_rate) {
    const bool first=record.flags&HasFirstClock,last=record.flags&HasLastClock;
    auto result=availability(first && last,"missing_publication_clock");
    result["first_selected_callback_ns"]=optional_exact(first,record.publication[0]);
    result["last_selected_callback_ns"]=optional_exact(last,record.publication[1]);
    result["first_accepted_source_frontier_end"]=exact(record.publication[2]);
    result["last_accepted_source_frontier_end"]=exact(record.publication[3]);
    result["first_source_frontier_s"]=double(record.publication[2])/source_rate;
    result["last_source_frontier_s"]=double(record.publication[3])/source_rate;
    result["clock_alignment"]=record.timing_kind==2?"declared_replay_source_clock":"unavailable";
    result["clock_alignment_reason"]=record.timing_kind==2?"same_pinned_provider_and_explicit_release_schedule":"independent_source_and_monotonic_clocks";
    result["owner_linearization_ns"]=optional_exact(record.flags&HasOwnerClock,timing.owner_publication[0]);
    result["owner_mapping_ref"]=optional_exact(record.flags&HasOwnerMapping,timing.owner_publication[1]);
    return result;
}
const char* status_name(std::uint32_t value) {
    using signal_contracts::Status;
    constexpr std::array entries{
        std::pair{Status::ok,"ok"},std::pair{Status::unavailable,"unavailable"},
        std::pair{Status::invalid_argument,"invalid_argument"},std::pair{Status::incompatible_contract,"incompatible_contract"},
        std::pair{Status::buffer_too_small,"buffer_too_small"},std::pair{Status::exhausted,"exhausted"},
        std::pair{Status::overflow,"overflow"},std::pair{Status::would_block,"would_block"},
        std::pair{Status::disconnected,"disconnected"},std::pair{Status::malformed,"malformed"},
        std::pair{Status::unsupported_version,"unsupported_version"}};
    for(const auto& [status,name]:entries)if(value==std::uint32_t(status))return name;
    return "other_error";
}
QJsonObject projection(const StreamingFrameRecord& record,const StreamingTimingFrameRecord& timing) {
    QJsonArray statuses,raw,shapes;
    for(std::size_t index=0;index<8;++index) {
        statuses.append(status_name(record.status[index]));raw.append(qint64(record.status[index]));
        shapes.append(QJsonArray{record.shapes[index][0],record.shapes[index][1]});
    }
    const QByteArray digest(reinterpret_cast<const char*>(record.fingerprint.data()),qsizetype(record.fingerprint.size()));
    const QByteArray musical(reinterpret_cast<const char*>(timing.musical_fingerprint.data()),qsizetype(timing.musical_fingerprint.size()));
    QJsonArray legacy_status,legacy;
    for(unsigned port=0;port<12;++port){legacy_status.append(qint64(timing.legacy_status[port]));legacy.append(optional_number(timing.legacy_available_mask&(1u<<port),timing.legacy[port]));}
    return {{"complete_port_mask",record.complete_mask},{"available_port_mask",record.available_mask},
        {"status_codes",statuses},{"raw_status_codes",raw},{"actual_shapes",shapes},
        {"candidate_count",record.shapes[1][0]},
        {"event_count",record.shapes[2][0]},{"streaming_timing_kind",qint64(record.timing_kind)},
        {"payload_fingerprint_sha256",QString::fromLatin1(digest.toHex())},
        {"musical_fingerprint_sha256",QString::fromLatin1(musical.toHex())},{"musical_payload_available",(record.available_mask&142)==142},
        {"legacy_complete_port_mask",timing.legacy_complete_mask},{"legacy_available_port_mask",timing.legacy_available_mask},
        {"legacy_raw_status_codes",legacy_status},{"legacy_values",legacy}};
}
QJsonObject top1(const StreamingFrameRecord& record) {
    const bool present=record.flags&HasTop1;
    return {{"present",present},{"bpm",optional_number(present,record.top1[0])},
        {"raw_score",optional_number(present,record.top1[1])},{"ioi_support",optional_number(present,record.top1[2])},
        {"acf_support",optional_number(present,record.top1[3])}};
}
QJsonObject acoustic_event(const StreamingFrameRecord& record) {
    const bool present=record.flags&HasEvent;
    const auto mapped=timing(record);
    auto origin=stamp(record);origin.sample_begin=0;
    const auto correction=window_content_time(origin,geometry::analysis_rate_hz);
    return {{"present",present},{"sequence",optional_exact(present,record.event_sequence)},
        {"raw_t_obs_s",optional_number(present,record.event[0])},
        {"corrected_t_obs_s",optional_number(present && mapped.available(),record.timing_kind==2?record.event[0]:record.event[0]+correction.center_s)},
        {"event_coordinate",record.timing_kind==2?"center_reference_already_corrected":"diagnostic_window_start"},
        {"raw_t_ready_s",optional_number(present,record.event[1])},{"strength",optional_number(present,record.event[2])},
        {"kind",present?QJsonValue(qint64(record.event_categories[0])):null()},
        {"provenance",present?QJsonValue(qint64(record.event_categories[1])):null()},
        {"group",present?QJsonValue(qint64(record.event_categories[2])):null()},
        {"source_channels",present?QJsonValue(record.event_channels):null()},
        {"evidence_omitted",present?QJsonValue(record.event_omitted):null()}};
}
QJsonObject streaming_outcome(const dataflow_runtime::StreamingPublicationReceipt& receipt) {
    const auto& h=receipt.header;const auto& o=receipt.outer;
    const QJsonObject header{{"prepared_context_generation",optional_exact(h.key_presence_mask&1,h.prepared_context_generation)},
        {"producer_invocation",optional_exact(h.key_presence_mask&2,h.producer_invocation)},
        {"analysis_version",optional_exact(h.key_presence_mask&4,h.analysis_version)},{"kernel_profile",optional_exact(h.key_presence_mask&8,h.kernel_profile)},
        {"key_presence_mask",h.key_presence_mask},{"disposition",int(h.disposition)},{"reason",int(h.streaming_reason)},
        {"status_code",qint64(h.status_code)},{"flags",qint64(h.flags)}};
    const QJsonObject outer{{"frame_epoch",exact(o.frame_epoch)},{"frame_producer_epoch",exact(o.frame_producer_epoch)},
        {"frame_generation",exact(o.frame_generation)},{"frame_graph_revision",exact(o.frame_graph_revision)},
        {"frame_sequence",exact(o.frame_sequence)},{"frame_source_sequence",exact(o.frame_source_sequence)},
        {"delivery_graph_revision",exact(o.delivery_graph_revision)},{"delivery_epoch",exact(o.delivery_epoch)},
        {"source_node_id",o.source_node_id},{"analyzer_node_id",o.analyzer_node_id},{"source_port_id",o.source_port_id},{"identity_mask",qint64(o.identity_mask)}};
    return {{"header",header},{"outer",outer}};
}
QJsonArray decision_columns(std::span<const domain::rhythm_projection::Column> columns) {
    QJsonArray result;
    for(const auto& column:columns)result.append(QString::fromUtf8(column.id.data(),qsizetype(column.id.size())));
    return result;
}
QJsonArray decision_values(std::span<const std::uint64_t> values) {
    QJsonArray result;
    for(const auto bits:values)result.append(decision_float64(bits));
    return result;
}
QJsonObject estimate_projection(const StreamingFrameRecord& record,domain::rhythm_projection::EstimateRow row,
                               std::span<const std::uint64_t> values) {
    const bool present=record.status[0]==0 && (record.available_mask&1);
    return {{"port",int(domain::rhythm_projection::Port::Estimates)},{"row",int(row)},
        {"availability",present?"available":"unavailable"},{"raw_status_code",qint64(record.status[0])},
        {"columns",decision_columns(domain::rhythm_projection::estimates)},
        {"values",present?QJsonValue(decision_values(values)):null()}};
}
QJsonObject forecast_diagnostics(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[6]==0 && (record.available_mask&64);
    const auto columns=std::span(domain::rhythm_projection::diagnostics).subspan(
        StreamingDecisionFrameRecord::forecast_begin,decision.forecast.size());
    QJsonArray values;
    if(present)for(const auto value:decision.forecast)values.append(exact(value));
    return {{"port",18},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[6])},{"columns",decision_columns(columns)},
        {"values",present?QJsonValue(values):null()}};
}
QJsonObject refinement_diagnostics(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[6]==0 && (record.available_mask&64);
    QJsonArray columns,values;
    for(std::size_t i=0;i<decision.refinement.size();++i){
        const auto name=domain::rhythm_projection::diagnostics[StreamingDecisionFrameRecord::refinement_columns[i]].id;
        columns.append(QString::fromUtf8(name.data(),qsizetype(name.size())));
        if(present)values.append(exact(decision.refinement[i]));
    }
    return {{"port",18},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[6])},{"columns",columns},{"values",present?QJsonValue(values):null()}};
}
QJsonObject alternatives(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[1]==0 && (record.available_mask&2);
    QJsonArray rows;
    if(present)for(std::size_t row=0;row<record.shapes[1][0];++row)
        rows.append(decision_values(std::span(decision.alternatives).subspan(row*9,9)));
    return {{"port",13},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[1])},{"columns",decision_columns(domain::rhythm_projection::alternatives)},
        {"rows",present?QJsonValue(rows):null()}};
}
QJsonObject octave(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[7]==0 && (record.available_mask&128);
    const auto mask=std::bit_cast<double>(decision.octave[0]);
    return {{"port",19},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[7])},{"columns",decision_columns(domain::rhythm_projection::octave)},
        {"values",present?QJsonValue(decision_values(decision.octave)):null()},
        {"chosen_bpm",optional_number(present && (mask==1 || mask==3),std::bit_cast<double>(decision.octave[3]))},
        {"gap",optional_number(present && (mask==2 || mask==3),std::bit_cast<double>(decision.octave[4]))}};
}
QJsonObject state_projection(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[4]==0 && (record.available_mask&16);
    return {{"port",16},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[4])},{"columns",decision_columns(domain::rhythm_projection::state)},
        {"values",present?QJsonValue(decision_values(decision.state)):null()}};
}
QJsonObject changes_projection(const StreamingFrameRecord& record,const StreamingDecisionFrameRecord& decision) {
    const bool present=record.status[5]==0 && (record.available_mask&32);
    QJsonArray rows;
    if(present)for(std::size_t row=0;row<record.shapes[5][0];++row)
        rows.append(decision_values(std::span(decision.changes).subspan(row*9,9)));
    return {{"port",17},{"availability",present?"available":"unavailable"},
        {"raw_status_code",qint64(record.status[5])},{"columns",decision_columns(domain::rhythm_projection::changes)},
        {"rows",present?QJsonValue(rows):null()}};
}
QJsonObject receiver_acceptance(const StreamingFrameRecord& record,const StreamingTimingFrameRecord& timing,
                                const dsp_kernels::rhythm::ClockMappingRecord& mapping) {
    const auto& key=timing.outcome.header;
    return {{"monotonic_ns",exact(record.receiver_acceptance_ns)},
        {"provider_epoch",exact(mapping.provider_epoch)},{"mapping_ref",exact(mapping.mapping_ref)},
        {"prepared_context_generation",exact(key.prepared_context_generation)},{"producer_invocation",exact(key.producer_invocation)},
        {"analysis_version",exact(key.analysis_version)},{"kernel_profile",exact(key.kernel_profile)},
        {"source_epoch",exact(record.key[0])},{"ingress_ticket",exact(record.dependency[0])},
        {"accepted_source_frontier_end",exact(record.receiver_source_frontier_end)}};
}
QJsonObject frame(const StreamingFrameRecord& record,const StreamingTimingFrameRecord& timing,
                  const StreamingDecisionFrameRecord& decision,const StreamingEvidenceState& state) {
    using domain::rhythm_projection::EstimateRow;
    const auto source_rate=state.settings.source_rate;
    auto delivery=publication(record,timing,source_rate);
    if(state.finished && !state.errors && record.flags&HasReceiverAcceptance)
        delivery["replay_receiver_acceptance"]=receiver_acceptance(record,timing,state.settings.timing_policy->mapping);
    return {{"key",key(record)},{"window",window(record)},
        {"raw_projection_obs_s",optional_number(record.flags&HasRawObservation,record.raw_observation)},
        {"content",content(record)},{"feature_dependency",dependency(record,source_rate)},
        {"publication",delivery},{"projection",projection(record,timing)},
        {"top1",top1(record)},{"acoustic_event",acoustic_event(record)},
        {"decision_trace",QJsonObject{{"alternatives",alternatives(record,decision)},{"octave",octave(record,decision)},
            {"state",state_projection(record,decision)},{"changes",changes_projection(record,decision)},
            {"grid_estimate",estimate_projection(record,EstimateRow::RhythmGrid,decision.grid_estimate)},
            {"tempo_dynamics",estimate_projection(record,EstimateRow::TempoDynamics,decision.tempo_dynamics)},
            {"forecast",forecast_diagnostics(record,decision)},
            {"refinement",refinement_diagnostics(record,decision)}}},
        {"streaming_control",int(timing.control)},{"outcome",record.flags&HasOutcome?QJsonValue(streaming_outcome(timing.outcome)):null()}};
}
QJsonObject profile(const StreamingEvidenceState& state) {
    const bool corrected=state.settings.timing_kind==2;
    const bool controlled=state.settings.controlled_c1;
    QJsonObject result{{"id",streaming_evidence_profile_id(corrected,bool(state.settings.source_file_samples))},
        {"source_rate_hz",qint64(state.settings.source_rate)},{"target_rate_hz",int(geometry::analysis_rate_hz)},
        {"fft_size",int(geometry::fft_size)},{"hop_samples",int(geometry::hop_samples)},
        {"feature_rate_hz",int(geometry::feature_rate_fps)},{"feature_count",int(geometry::feature_bins)},
        {"representation","peak_amplitude"},{"center_convention","periodic_hann_interval_center"},
        {"end_convention","exclusive"},{"streaming_timing_kind",int(state.settings.timing_kind)},{"configured_onset_channels",0},
        {"source_release_policy",corrected?"integer_ceil_source_packet_end_from_preparation_origin":"unpaced_diagnostic"},
        // The controlled views produce typed accents from this graph's PCM.
        {"effective_onset_channels",controlled?2:1},{"external_accents",controlled},{"policy_id",QString::fromStdString(state.settings.policy_id)},
        {"tempo_refinement",QString::fromStdString(state.settings.tempo_refinement)},{"budget_ops",qint64(state.settings.budget_ops)},
        {"refinement_period_frames",qint64(state.settings.refinement_period_frames)}};
    if(controlled)result["accent_source_model"]="controlled-signatures.v1";
    if(state.settings.peak96_spectral_roles)result["accent_source_model"]="peak96-role-majority.v1";
    if(state.settings.postdurational_accents)result["contextual_accent_model"]="postdurational-median3.v1";
    if(state.settings.adaptive_refinement)
        result["adaptive_refinement"]=streaming_adaptive_refinement_json(*state.settings.adaptive_refinement);
    return result;
}
QJsonObject identity(const StreamingEvidenceState& state,const StreamingEvidenceIdentity& value) {
    return {{"source_sha256",value.source_sha256},{"graph_sha256",value.graph_sha256},
        {"binary_sha256",value.binary_sha256},{"monotonic_provider",value.monotonic_provider},
        {"workers",value.workers?QJsonValue(qint64(value.workers)):null()},
        {"packet_samples",value.packet_samples?QJsonValue(qint64(value.packet_samples)):null()},
        {"source_clock_domain",QString::fromStdString(state.settings.source_clock_domain)},
        {"source_clock_epoch",exact(state.settings.source_clock_epoch)},
        {"prepared_context_generation",exact(state.settings.prepared_context_generation)}};
}
QJsonArray reasons(const StreamingEvidenceState& state) {
    constexpr std::array entries{
        std::pair{BadIngress,"invalid_ingress_receipt"},std::pair{BadTerminal,"invalid_or_missing_terminal"},
        std::pair{MissingDependency,"missing_dependency"},std::pair{MissingClock,"missing_publication_clock"},
        std::pair{IncompleteCohort,"incomplete_cohort"},std::pair{DuplicatePort,"duplicate_port"},
        std::pair{MismatchedCohort,"mismatched_cohort"},std::pair{InvalidPayload,"invalid_projection"},
        std::pair{RecordCapacity,"frame_capacity_exhausted"},std::pair{MultipleEvents,"unexpected_multiple_events"},
        std::pair{ProcessingFailure,"processing_failure"},std::pair{IncompleteInput,"incomplete_input"},
        std::pair{WrongFrameCount,"unexpected_frame_count"},std::pair{MissingContent,"missing_content_timing"}};
    QJsonArray result;
    for(const auto& [bit,name]:entries)if(state.errors&bit)result.append(name);
    if(!state.finished)result.append("not_finished");
    return result;
}
QJsonObject run(const StreamingEvidenceState& state) {
    QJsonObject result{{"complete",state.prepared && state.finished && !state.errors},{"incomplete_reasons",reasons(state)},
        {"intended_source_samples",exact(state.settings.intended_source_samples)},
        {"accepted_source_samples",exact(state.ledger->accepted_samples())},
        {"accepted_source_frontier_end",exact(state.ledger->source_frontier_end())},
        {"emitted_target_samples",exact(state.emitted)}};
    if(state.settings.source_file_samples)result["source_file_samples"]=exact(*state.settings.source_file_samples);
    return result;
}
QJsonObject owner_storage(const StreamingEvidenceState& state,const StreamingEvidenceOwnership& ownership) {
    const auto arrays=state.records.capacity()*sizeof(StreamingFrameRecord)+state.timing_records.capacity()*sizeof(StreamingTimingFrameRecord)+
        state.decision_records.capacity()*sizeof(StreamingDecisionFrameRecord)+
        state.contextual_accents.capacity()*sizeof(StreamingContextualAccentRecord)+
        state.selected_tempos.capacity()*sizeof(StreamingSelectedTempoRecord)+
        state.failures.capacity()*sizeof(dataflow_runtime::StreamingPublicationReceipt)+(state.external_ledger?0:state.ledger->reserved_bytes())+
        (state.energy_phase?state.energy_phase->reserved_bytes():0);
    return {{"observer_owner_object_bytes",qint64(ownership.owner_object_bytes)},
        {"observer_impl_object_bytes",qint64(ownership.impl_object_bytes)},
        {"observer_known_object_and_arrays_bytes",qint64(ownership.owner_object_bytes+ownership.impl_object_bytes+arrays)},
        {"settings_source_domain_capacity",qint64(state.settings.source_clock_domain.capacity())},
        {"settings_source_domain_extra_heap_bytes",null()},
        {"accounting_scope","known_object_and_arrays excludes unknown string_heap/hash_backend/allocator_overhead/stack; cohort fields are a breakdown of impl, never additive"}};
}
QJsonObject storage(const StreamingEvidenceState& state,const StreamingEvidenceOwnership& ownership) {
    auto result=owner_storage(state,ownership);
    const QJsonObject components{
        {"observer_enabled",true},{"parity_schema","rhythm-projection-parity.v2"},
        {"musical_parity_schema","rhythm-musical-candidates-events.v1"},
        {"musical_parity_scope","Alternatives, EventSequence, Octave and Events excluding physical ready; full RAW invariance is a kernel-test obligation"},
        {"frame_capacity",qint64(state.records.capacity())},{"frame_record_bytes",qint64(sizeof(StreamingFrameRecord))},
        {"frame_reserved_bytes",qint64(state.records.capacity()*sizeof(StreamingFrameRecord))},
        {"timing_frame_capacity",qint64(state.timing_records.capacity())},{"timing_frame_record_bytes",qint64(sizeof(StreamingTimingFrameRecord))},
        {"timing_frame_reserved_bytes",qint64(state.timing_records.capacity()*sizeof(StreamingTimingFrameRecord))},
        {"timing_frame_owner","observer"},{"timing_frame_accounting","separate_paid_array_not_contained_in_frame_records"},
        {"decision_frame_capacity",qint64(state.decision_records.capacity())},{"decision_frame_record_bytes",qint64(sizeof(StreamingDecisionFrameRecord))},
        {"decision_frame_reserved_bytes",qint64(state.decision_records.capacity()*sizeof(StreamingDecisionFrameRecord))},
        {"decision_frame_scope","owned published Alternatives/State/Changes/Octave and Grid/forecast slices; separate diagnostic array, no DSP or sort"},
        {"cohort_numeric_capacity_bytes",23624},{"cohort_metadata_reserved_bytes",qint64(ownership.cohort_metadata_bytes)},
        {"failure_outcome_capacity",qint64(state.failures.capacity())},{"failure_outcome_reserved_bytes",qint64(state.failures.capacity()*sizeof(dataflow_runtime::StreamingPublicationReceipt))},
        {"ingress_ledger_capacity",qint64(state.ledger->capacity())},{"ingress_record_bytes",qint64(sizeof(StreamingIngressRecord))},
        {"ingress_reserved_bytes",qint64(state.ledger->reserved_bytes())},{"ingress_ledger_owner",state.external_ledger?"functional_session":"diagnostic_observer"},
        {"opaque_hash_backend_bytes",null()},{"allocator_overhead_bytes",null()},
        {"stack_peak_bytes",null()},{"complete_process_ram",false}};
    for(auto at=components.begin();at!=components.end();++at)result[at.key()]=at.value();
    return result;
}
QJsonObject evaluation() {
    return {{"availability","unavailable"},{"reason","no_reference_labels"},
        {"candidate_relative_tolerance",.04},{"event_tolerance_s",.070},{"quality_claim","bridge_functional_only"},
        {"reference_semantics","synthetic_declared_gain_attack_clock.v1"},{"candidate_target_bpm",null()},
        {"selected_final_frame_sequences",null()},{"candidate_top1_pass",null()},{"late_acoustic_event_pass",null()},
        {"event_metrics",null()}};
}
QJsonObject timing_binding(const StreamingEvidenceState& state) {
    if(!state.settings.timing_policy)return {{"availability","unavailable"},{"reason","diagnostic_unpaced_no_clock_mapping"}};
    const auto& policy=*state.settings.timing_policy;const auto& m=policy.mapping;
    QJsonArray leases;for(const auto lease:policy.leases)leases.append(lease?QJsonValue(*lease):null());
    return {{"availability","available"},{"meaning","declared_replay_source_clock_not_ADC_or_UTC_synchronization"},
        {"provider_id",optional_exact(m.flags&1,m.provider_id)},{"provider_epoch",optional_exact(m.flags&2,m.provider_epoch)},
        {"source_domain_id",optional_exact(m.flags&4,m.source_domain_id)},{"source_epoch",optional_exact(m.flags&8,m.source_epoch)},
        {"mapping_ref",optional_exact(m.flags&16,m.mapping_ref)},{"mapping_flags",qint64(m.flags)},
        {"monotonic_origin_ns",optional_exact(m.flags&32,m.monotonic_origin_ns)},
        {"valid_ns_begin",optional_exact(m.flags&1024,m.valid_ns_begin)},{"valid_ns_end",optional_exact(m.flags&1024,m.valid_ns_end)},
        {"source_origin_sample",m.flags&4096?signed_exact(m.source_origin_sample):null()},
        {"source_origin_s",optional_number(m.flags&64,m.source_origin_s)},{"affine_rate",optional_number(m.flags&128,m.affine_rate)},
        {"offset_error_s",optional_number(m.flags&256,m.offset_error_s)},{"drift_error",optional_number(m.flags&512,m.drift_error)},
        {"coordinate_error_s",optional_number(m.flags&2048,m.coordinate_error_s)},
        {"primitive_leases_s",leases},{"required_lead_s",policy.required_lead_s?QJsonValue(*policy.required_lead_s):null()},
        {"visibility_lag_bound_s",policy.visibility_lag_bound_s?QJsonValue(*policy.visibility_lag_bound_s):null()},
        {"visibility_boundary",int(policy.visibility_boundary)},{"source_boundary",int(policy.source_boundary)}};
}
QJsonObject timing_report(const StreamingEvidenceState& state) {
    auto result=timing_binding(state);
    if(const auto& declaration=state.settings.owner_timing_declaration){
        const auto digest=QCryptographicHash::hash(declaration->toUtf8(),QCryptographicHash::Sha256).toHex();
        result["caller_owner_timing"]=QJsonObject{{"declaration",*declaration},{"sha256",QString::fromLatin1(digest)}};
    }
    return result;
}
const char* contextual_status(dsp_kernels::rhythm::ContextualAccentStatus status) noexcept {
    using Status=dsp_kernels::rhythm::ContextualAccentStatus;
    switch(status){
    case Status::NoFinalizedCandidate:return "no_finalized_candidate";
    case Status::ContextUnavailable:return "context_unavailable";
    case Status::NoAccent:return "no_accent";
    case Status::Predicted:return "predicted";
    }
    return "context_unavailable";
}
QJsonObject contextual_row(const StreamingContextualAccentRecord& record) {
    const auto& value=record.accent;const auto& key=record.key;
    QJsonArray support;
    if(value.salience)for(const auto event:value.supporting_events)support.append(exact(event));
    return {{"status",contextual_status(value.status)},{"event_sequence",optional_exact(bool(value.event_sequence),value.event_sequence.value_or(0))},
        {"window_start_sample",optional_exact(bool(value.window_start_sample),value.window_start_sample.value_or(0))},
        {"t_obs_s",optional_number(bool(value.t_obs),value.t_obs.value_or(0))},
        {"t_support_s",optional_number(bool(value.t_support),value.t_support.value_or(0))},
        {"salience",optional_number(bool(value.salience),value.salience.value_or(0))},{"supporting_event_sequences",support},
        {"context_generation",exact(key.prepared_context_generation)},{"invocation",exact(key.producer_invocation)},
        {"analysis_version",exact(key.analysis_version)},{"kernel_profile",exact(key.kernel_profile)},
        {"trigger_ingress_ticket",exact(record.ingress)},{"trigger_accepted_source_end",exact(record.source_end)},
        {"source_offer_ns",optional_exact(bool(value.source_offer_ns),value.source_offer_ns.value_or(0))},
        {"input_ready_ns",optional_exact(bool(value.input_ready_ns),value.input_ready_ns.value_or(0))},
        {"result_ready_ns",optional_exact(bool(value.result_ready_ns),value.result_ready_ns.value_or(0))},
        {"owner_publication_ns",exact(record.owner_ns)}};
}
QJsonObject contextual_report(const StreamingEvidenceState& state) {
    QJsonArray records;
    for(std::size_t i=0;i<state.contextual_used;++i)records.append(contextual_row(state.contextual_accents[i]));
    return {{"model","postdurational-median3.v1"},{"context_horizon_s",8.0},
        {"complete_issued_delivery",state.finished && !state.errors && !state.contextual_error},
        {"reserved_bytes",qint64(state.contextual_accents.capacity()*sizeof(StreamingContextualAccentRecord))},
        {"records",records}};
}
QJsonObject update_witness(const dsp_kernels::rhythm::TempoUpdateWitness& witness,const dataflow_runtime::StreamingTempoWitnessKey& key) {
    const auto& source=witness.dependency;
    return {{"window_start_sample",exact(witness.sample)},{"ingress_ticket",exact(source.ticket)},
        {"accepted_source_end",exact(source.accepted_source_end)},{"source_offer_ns",exact(source.source_offer_ns)},
        {"context_generation",exact(source.context_generation)},{"mapping_ref",exact(source.mapping_ref)},
        {"owner_ready_ns",exact(witness.ready.ns)},{"producer_invocation",exact(key.producer_invocation)},
        {"causal_ticket",exact(key.causal_ticket)}};
}
QJsonValue alternate_tempo(const dataflow_runtime::StreamingTempoSelectionReceipt& value) {
    if(!value.alternate)return null();
    const auto& candidate=*value.alternate;
    return QJsonObject{{"bpm",candidate.bpm},{"source_epoch",exact(candidate.source_epoch)},
        {"comb",update_witness(candidate.comb,value.comb_key)},{"update",update_witness(candidate.update,value.update_key)}};
}
QString tempo_method(dsp_kernels::rhythm::SelectedTempoMethod method) {
    using Method=dsp_kernels::rhythm::SelectedTempoMethod;
    if(method==Method::StreamingRhythm)return "streaming-rhythm";
    if(method==Method::BTrack)return "btrack";
    return "unavailable";
}
QJsonObject selected_tempo_value(const StreamingSelectedTempoRecord& record) {
    const auto& value=record.value.selected;
    const auto accepted=record.receiver_status==StreamingTempoReceiverStatus::Accepted;
    return {{"owner_method",tempo_method(value.method)},{"receiver_method",accepted?tempo_method(value.method):"unavailable"},
        {"owner_bpm",optional_number(bool(value.bpm),value.bpm.value_or(0))},
        {"receiver_bpm",optional_number(accepted && bool(value.bpm),value.bpm.value_or(0))},
        {"timing_status",int(value.timing_status)},{"timing_reason",int(value.timing_reason)},
        {"selection_rejection",int(value.rejection)},
        {"receiver_status",int(record.receiver_status)},{"t_obs_s",optional_number(bool(value.t_obs_s),value.t_obs_s.value_or(0))},
        {"original_ready_ns",optional_exact(bool(value.ready_ns),value.ready_ns.value_or(0))},
        {"expiry_lower_s",value.expiry_s?QJsonValue(value.expiry_s->lower):null()},
        {"expiry_upper_s",value.expiry_s?QJsonValue(value.expiry_s->upper):null()}};
}
QJsonObject selected_tempo_row(const StreamingSelectedTempoRecord& record) {
    const auto& key=record.key;
    return {{"context_generation",exact(key.prepared_context_generation)},{"invocation",exact(key.producer_invocation)},
        {"analysis_version",exact(key.analysis_version)},{"kernel_profile",exact(key.kernel_profile)},
        {"trigger_ingress_ticket",exact(record.ingress)},{"trigger_accepted_source_end",exact(record.source_end)},
        {"owner_publication_ns",exact(record.owner_ns)},
        {"receiver_acceptance_ns",optional_exact(bool(record.receiver_ns),record.receiver_ns.value_or(0))},
        {"selection",selected_tempo_value(record)},{"alternate_source_status",int(record.value.alternate_status)},
        {"alternate_update",alternate_tempo(record.value)}};
}
QJsonObject selected_tempo_report(const StreamingEvidenceState& state) {
    QJsonArray rows;
    for(std::size_t i=0;i<state.tempo_used;++i)rows.append(selected_tempo_row(state.selected_tempos[i]));
    return {{"complete_issued_delivery",state.finished && !state.errors && !state.tempo_error},
        {"receiver_status_order",QJsonArray{"unavailable","accepted","uncertified","expired"}},
        {"alternate_source_status_order",QJsonArray{"no_update","missing_pcm","zero_pcm","discontinuity","invalid_update","available"}},
        {"selection_rejection_order",QJsonArray{"none","streaming_conflict","incompatible_candidate"}},
        {"reserved_bytes",qint64(state.selected_tempos.capacity()*sizeof(StreamingSelectedTempoRecord))},{"records",rows}};
}
void add_sidecar_reports(const StreamingEvidenceState& state,QJsonObject& result) {
    if(state.settings.postdurational_accents)result["contextual_accents"]=contextual_report(state);
    if(state.settings.selected_tempo)result["selected_tempo"]=selected_tempo_report(state);
    if(state.energy_phase)result["pcm_energy_phase"]=state.energy_phase->report();
}
}
QJsonObject streaming_evidence_report(const StreamingEvidenceState& state,const StreamingEvidenceIdentity& value,const StreamingEvidenceOwnership& ownership) {
    QJsonArray frames;
    for(std::size_t index=0;index<state.used;++index)
        frames.append(frame(state.records[index],state.timing_records[index],state.decision_records[index],state));
    QJsonArray failures;for(std::size_t index=0;index<state.failures_used;++index)failures.append(streaming_outcome(state.failures[index]));
    QJsonObject result{{"schema","rhythm-streaming-pcm-evidence.v2"},{"profile",profile(state)},{"identity",identity(state,value)},
        {"timing_binding",timing_report(state)},{"run",run(state)},{"storage",storage(state,ownership)},
        {"frames",frames},{"failure_outcomes",failures},{"evaluation",evaluation()}};
    add_sidecar_reports(state,result);
    return result;
}
}
