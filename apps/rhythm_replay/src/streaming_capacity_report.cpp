#include "streaming_capacity.h"
#include <QJsonArray>

namespace rhythm_replay::detail {
namespace {
QString exact(std::uint64_t value) {return QString::number(qulonglong(value));}
QJsonArray output_rows(const std::array<StreamingOutputCounter,20>& counters) {
    QJsonArray rows;
    for(unsigned port=0;port<20;++port) {
        const auto& row=counters[port];
        rows.append(QJsonObject{{"port",int(port)},{"total",exact(row.total)},{"available",exact(row.available)},
            {"unavailable",exact(row.unavailable)},{"error",exact(row.error)}});
    }
    return rows;
}
QJsonArray incomplete_reasons(std::uint32_t errors) {
    constexpr std::array<const char*,10> names{"invalid_payload","missing_or_mixed_identity","duplicate_port_or_outcome",
        "incomplete_cohort","counter_overflow","processing_failure","terminal_or_drain_failure","source_or_frame_extent",
        "streaming_outcome_coverage","functional_clock_unavailable"};
    QJsonArray result;
    for(unsigned bit=0;bit<names.size();++bit)if(errors&(1U<<bit))result.append(names[bit]);
    return result;
}
QJsonObject observer_policy() {
    return {{"heavy_evidence",false},{"frame_history",false},{"payload_digest",false},{"kernel_self_timing",false},
        {"execution_samples",false},{"runtime_retry_diagnostics",false},{"optional_task_trace",false},
        {"functional_timing",true},{"functional_ledger",true},{"streaming_outcome_summary",true},
        {"compile_time_tracy","matched_build_condition_not_disabled"}};
}
QJsonObject storage_report(const StreamingCapacityStorage& value) {
    return {{"heavy_observer_constructed",false},{"heavy_observer_heap_bytes",exact(0)},
        {"functional_ledger_capacity",exact(value.ledger_capacity)},{"functional_ledger_record_bytes",exact(sizeof(StreamingIngressRecord))},
        {"functional_ledger_reserved_bytes",exact(value.ledger_reserved_bytes)},{"fixed_sink_object_bytes",exact(sizeof(StreamingCapacity))},
        {"session_stack_contains_bytes",exact(value.session_bytes)},{"session_scope","contains_sink_and_inline_optional_storage_do_not_add_again"},
        {"runtime_owned_requested_row_sum_bytes",value.runtime_sum_valid?QJsonValue(exact(value.runtime_owned_requested_bytes)):QJsonValue(QJsonValue::Null)},
        {"runtime_borrowed_requested_row_sum_bytes",value.runtime_sum_valid?QJsonValue(exact(value.runtime_borrowed_requested_bytes)):QJsonValue(QJsonValue::Null)},
        {"runtime_inventory_scope","sum_of_existing_buffer_rows_may_alias_excludes_opaque_provider_allocator_stack"},
        {"total_graph_peak_bytes",QJsonValue::Null},{"reason","partial_accounting"},
        {"graph_peak_ram_complete",false},{"mcu_ram_admissible",QJsonValue::Null}};
}
QJsonObject scheduler_report(const dataflow_runtime::SchedulerDiagnostics& value) {
    return {{"accepted",exact(value.accepted)},{"not_accepted",exact(value.not_accepted)},{"rejected",exact(value.rejected)},
        {"terminal",exact(value.terminal)},{"failed",exact(value.failed)},{"cancelled",exact(value.cancelled)},{"stale",exact(value.stale)},
        {"dropped_packets",exact(value.dropped_packets)},{"dropped_samples",exact(value.dropped_samples)},
        {"active_ingress",exact(value.active_ingress)},{"active_tasks",exact(value.active_tasks)},
        {"dispatcher_passes",exact(value.dispatcher_passes)},{"dispatcher_candidates",exact(value.dispatcher_candidates)},
        {"streaming_issued",exact(value.streaming_issued)},{"streaming_unavailable",exact(value.streaming_unavailable)},
        {"streaming_no_delivery",exact(value.streaming_no_delivery)},{"streaming_refused",exact(value.streaming_refused)},
        {"streaming_unobserved",exact(value.streaming_unobserved)},{"streaming_controls",exact(value.streaming_controls)}};
}
}
QJsonObject StreamingCapacity::report(const StreamingCapacityIdentity& identity,const StreamingCapacityStorage& storage,const StreamingIngressLedger& ledger,
    const dataflow_runtime::SchedulerDiagnostics& scheduler,std::uint64_t decoded,std::size_t packet,unsigned workers) const {
    const QJsonObject run{{"complete",complete()},{"processing_status",complete()?"complete":"incomplete"},
        {"incomplete_reasons",incomplete_reasons(errors_)},{"intended_source_samples",exact(intended_)},{"decoded_source_samples",exact(decoded)},
        {"accepted_source_samples",exact(ledger.accepted_samples())},{"accepted_source_frontier_end",exact(ledger.source_frontier_end())},
        {"emitted_target_samples",exact(emitted_)},{"complete_analyzer_cohorts",exact(cohorts_)},{"streaming_no_delivery_misses",exact(no_delivery_)},
        {"streaming_refused_before_update",exact(refused_)},{"outcome_coverage",!(errors_&CapacityOutcome)},
        {"output_callbacks",output_rows(counters_)}};
    return {{"schema","rhythm-streaming-pcm-capacity.v1"},{"identity",QJsonObject{{"source_sha256",identity.source_sha256},
        {"graph_sha256",identity.graph_sha256},{"binary_sha256",identity.binary_sha256},{"profile_id","streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2"},
        {"timing_kind",2},{"functional_timing_binding",identity.timing_binding},{"policy",identity.policy},
        {"packet_samples",int(packet)},{"workers",int(workers)}}},
        {"consumer_scope","prepared_producer_plus_minimal_synchronous_sink"},{"observer_policy",observer_policy()},
        {"run",run},{"scheduler",scheduler_report(scheduler)},{"process_resources",resources_.report()},
        {"steady_interval",QJsonObject{{"first_ns",measured_?QJsonValue(exact(steady_started_)):QJsonValue(QJsonValue::Null)},
            {"last_ns",measured_?QJsonValue(exact(steady_finished_)):QJsonValue(QJsonValue::Null)},
            {"scope","after_cold_prepare_through_same_pid_ingest_and_full_eof_drain_excludes_report_teardown_switch"}}},
        {"storage",storage_report(storage)},{"quality_claim","bridge_functional_only_not_full_J_capacity_or_MCU_acceptance"}};
}
}
