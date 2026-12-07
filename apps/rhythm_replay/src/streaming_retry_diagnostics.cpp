#include "streaming_retry_diagnostics.h"
#include <QJsonArray>
#include <algorithm>
#include <limits>

namespace rhythm_replay::detail {
namespace {
using namespace dataflow_runtime;
QString exact(std::uint64_t value) {return QString::number(qulonglong(value));}
QJsonValue key(std::size_t value) {
    return value==std::numeric_limits<std::size_t>::max()?QJsonValue{QJsonValue::Null}:QJsonValue{exact(value)};
}
QJsonValue node(domain::NodeId value) {return value==-1?QJsonValue{QJsonValue::Null}:QJsonValue{qint64(value)};}
void increment(std::uint64_t& value,bool& overflow) noexcept {
    if(value==UINT64_MAX)overflow=true;
    else ++value;
}
constexpr std::array<const char*,9> names{
    "ready","inactive","invalid_source","servicing","history_fence","resume_barrier","terminal_credit","task_credit","unknown"};
StreamingRetryInputSnapshot input_snapshot(const signal_contracts::FrameStamp& value) noexcept {
    return {value.sequence,value.source_sequence,value.epoch,value.graph_revision,value.producer_epoch,value.generation,value.sample_count,
        value.sample_begin,value.timestamp_ticks,value.has_sample_interval,value.discontinuity,value.available};
}
QJsonObject input_json(const StreamingRetryInputSnapshot& value) {
    return {{"sequence",exact(value.sequence)},{"source_sequence",exact(value.source_sequence)},
        {"epoch",exact(value.epoch)},{"graph_revision",exact(value.revision)},
        {"producer_epoch",exact(value.producer_epoch)},{"generation",exact(value.generation)},
        {"timestamp_ticks",QString::number(qlonglong(value.timestamp_ticks))},{"available",value.available},
        {"has_sample_interval",value.has_interval},{"discontinuity",value.discontinuity},
        {"sample_begin",value.has_interval?QJsonValue{QString::number(qlonglong(value.sample_begin))}:QJsonValue{QJsonValue::Null}},
        {"sample_count",value.has_interval?QJsonValue{exact(value.sample_count)}:QJsonValue{QJsonValue::Null}}};
}
QJsonObject scheduler_snapshot_json(const SchedulerDiagnostics& value) {
    return {{"accepted",exact(value.accepted)},{"not_accepted",exact(value.not_accepted)},{"terminal",exact(value.terminal)},
        {"active_ingress",exact(value.active_ingress)},{"ingress_capacity",exact(value.ingress_capacity)},
        {"active_tasks",exact(value.active_tasks)},{"task_capacity",exact(value.task_capacity)},
        {"active_result_records",exact(value.active_result_records)},{"result_record_capacity",exact(value.result_record_capacity)},
        {"ready",exact(value.ready)},{"finished",exact(value.finished)},
        {"dispatcher_passes",exact(value.dispatcher_passes)},{"dispatcher_candidates",exact(value.dispatcher_candidates)}};
}
QJsonObject refusal_json(const StreamingRetryRefusalSnapshot& value) {
    const auto raw=std::uint8_t(value.state);
    return {{"input",input_json(value.input)},{"scheduler",scheduler_snapshot_json(value.scheduler)},
        {"state_id",int(raw)},{"state",names[raw<8?raw:8]},
        {"observation_order","scheduler_then_retry_state_before_owner_service"},{"atomic_snapshot",false}};
}
QJsonObject record_lineage(const SourceResultRecord& value) {
    return {{"epoch",exact(value.epoch)},{"revision",exact(value.revision)},
        {"producer_epoch",exact(value.producer_epoch)},{"generation",exact(value.generation)},
        {"sequence",exact(value.sequence)},{"timestamp_ticks",QString::number(qlonglong(value.timestamp_ticks))},
        {"has_sample_interval",value.has_sample_interval},
        {"sample_begin",value.has_sample_interval?QJsonValue{QString::number(qlonglong(value.sample_begin))}:QJsonValue{QJsonValue::Null}},
        {"sample_count",value.has_sample_interval?QJsonValue{exact(value.sample_count)}:QJsonValue{QJsonValue::Null}},
        {"discontinuity",value.discontinuity}};
}
QJsonObject record_json(const SourceResultRecord& value) {
    return {{"slot",exact(value.slot)},{"event",exact(value.event)},
        {"invocation",value.invocation?QJsonValue{exact(value.invocation)}:QJsonValue{QJsonValue::Null}},
        {"invocation_reason",value.invocation?QJsonValue{QJsonValue::Null}:QJsonValue{"no_active_ticket"}},
        {"phase_id",int(value.phase)},{"work_id",int(value.work)},{"published",value.published},
        {"readers",exact(value.readers)},{"ring_readers",exact(value.ring_readers)},
        {"wait_key",key(value.wait_key)},{"wait_node",node(value.wait_node)},
        {"ingress_port",int(value.ingress_port)},{"lineage",record_lineage(value)}};
}
QJsonObject link_json(const SourceResultLink& value) {
    return {{"owner_slot",exact(value.owner_slot)},{"slot",exact(value.slot)},{"lane",exact(value.lane)},
        {"wait_key",key(value.wait_key)},{"workspace_wait_key",key(value.workspace_wait_key)},
        {"invocation",value.invocation?QJsonValue{exact(value.invocation)}:QJsonValue{QJsonValue::Null}},
        {"node",node(value.node)},{"wait_node",node(value.wait_node)},
        {"port",value.port?QJsonValue{int(*value.port)}:QJsonValue{QJsonValue::Null}},
        {"kind_id",int(value.kind)},{"phase_id",int(value.phase)},{"work_id",int(value.work)},
        {"ring_reader",value.ring_reader}};
}
QJsonObject witness_json(const SourceResultWitness& value) {
    QJsonArray records,links;
    for(std::size_t at=0;at<std::min(value.occupied,value.records.size());++at)records.append(record_json(value.records[at]));
    for(std::size_t at=0;at<std::min(value.links_used,value.links.size());++at)links.append(link_json(value.links[at]));
    return {{"occupied",exact(value.occupied)},{"records",records},{"links",links},
        {"records_truncated",value.occupied>value.records.size()},
        {"links_truncated",value.links_truncated || value.links_used>value.links.size()},
        {"record_capacity",int(value.records.size())},{"link_capacity",int(value.links.size())},
        {"per_relation_scan_limit",64},{"simultaneous_worker_snapshot",false}};
}
QJsonArray counter_json(const std::array<std::uint64_t,9>& counts) {
    QJsonArray result;
    for(std::size_t at=0;at<counts.size();++at)
        result.append(QJsonObject{{"state",names[at]},{"state_id",at<8?QJsonValue{int(at)}:QJsonValue{QJsonValue::Null}},
            {"observations",exact(counts[at])}});
    return result;
}
}
void StreamingRetryDiagnostics::count(dataflow_runtime::SourceRetryState state) noexcept {
    const auto raw=std::uint8_t(state);
    const auto bucket=raw<8?std::size_t(raw):std::size_t(8);
    if(!total_ && first_refusal_)first_refusal_->state=state;
    increment(total_,overflow_);increment(counts_[bucket],overflow_);
    if(bucket==8 && !first_unknown_)first_unknown_=raw;
}
void StreamingRetryDiagnostics::remember(const signal_contracts::FrameStamp& stamp,const dataflow_runtime::SourceResultWitness& value) noexcept {
    first_task_=value;task_input_=input_snapshot(stamp);
}
void StreamingRetryDiagnostics::observe(const dataflow_runtime::PreparedGraph& plan,const dataflow_runtime::RuntimeContext& context,
    const signal_contracts::FrameStamp& stamp) noexcept {
    if(!total_)first_refusal_=StreamingRetryRefusalSnapshot{input_snapshot(stamp),context.scheduler_diagnostics()};
    if(first_task_){count(plan.source_retry_state(1,0,stamp,context));return;}
    // Existing API leaves unsupported witness outputs untouched. Never reuse a
    // previous query's witness as evidence for another readiness observation.
    dataflow_runtime::SourceResultWitness witness{};
    const auto state=plan.source_retry_state(1,0,stamp,context,&witness);
    count(state);
    if(state==dataflow_runtime::SourceRetryState::TaskCredit)remember(stamp,witness);
}
QJsonObject StreamingRetryDiagnostics::report(std::uint64_t scheduler_not_accepted) const {
    QJsonObject report{{"observation_kind","post_refusal_snapshot"},{"source_node",1},{"source_port",0},
        {"scope","every_streaming_not_accepted_including_fallback_submit"},
        {"latched_admission_cause",false},{"all_blockers_enumerated",false},
        {"observer_overhead_included",true},{"observer_fixed_bytes",int(sizeof(*this))},
        {"observations",exact(total_)},{"counter_overflow",overflow_},{"states",counter_json(counts_)},
        {"first_unknown_state_id",first_unknown_?QJsonValue{int(*first_unknown_)}:QJsonValue{QJsonValue::Null}},
        {"scheduler_not_accepted",exact(scheduler_not_accepted)},
        {"refusal_counter_matches_scheduler",overflow_?QJsonValue{QJsonValue::Null}:QJsonValue{total_==scheduler_not_accepted}},
        {"reconciliation_reason",overflow_?QJsonValue{"counter_overflow"}:QJsonValue{QJsonValue::Null}},
        {"first_refusal",first_refusal_?QJsonValue{refusal_json(*first_refusal_)}:QJsonValue{QJsonValue::Null}},
        {"first_task_credit",QJsonValue::Null},{"witness_availability",first_task_?"available":"unavailable"}};
    if(first_task_)report["first_task_credit"]=QJsonObject{{"input",input_json(task_input_)},{"witness",witness_json(*first_task_)}};
    else report["witness_reason"]="no_task_credit_observation";
    return report;
}
}
