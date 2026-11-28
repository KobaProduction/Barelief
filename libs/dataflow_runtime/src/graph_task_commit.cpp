#include "graph_tasks.h"
#include <algorithm>

namespace dataflow_runtime::detail {
namespace {
std::size_t task_frame_payload_bytes(const GraphTask& task) noexcept {
    std::size_t bytes=0;
    for(const auto& output:task.outputs)bytes+=output.frame.owned_bytes();
    for(const auto& input:task.ingress)bytes+=input.owned_bytes();
    for(const auto& history:task.histories) {
        bytes+=history.endpoint_stream.capacity();
        for(const auto& compact:history.compact)if(compact)bytes+=compact->owned_bytes();
    }
    return bytes;
}
void swap_working_state(State& live,State& working) noexcept {
    std::swap(live,working);
    std::swap(live.history_sources,working.history_sources);std::swap(live.history_versions,working.history_versions);
    std::swap(live.history_generations,working.history_generations);
    std::swap(live.history_streams,working.history_streams);std::swap(live.history_stream_sizes,working.history_stream_sizes);std::swap(live.history_planes,working.history_planes);
    if(live.extension)live.extension->rebind_outputs(live);
    if(working.extension)working.extension->rebind_outputs(working);
}
}
domain::ProcessingResources GraphTasks::resources() const noexcept {
    domain::ProcessingResources result;
    for(const auto& task:work_->tasks) {
        result.payload_bytes+=source_retention_bytes(task.node);
        result.payload_bytes+=task_frame_payload_bytes(task);
    }
    for(std::size_t node=0;node<work_->workspaces.size();++node)if(staged(node)) {
        result.payload_bytes+=work_->workspaces[node].size()*staged_costs_[node].payload_bytes;
        result.scratch_bytes+=work_->workspaces[node].size()*staged_costs_[node].scratch_bytes;
    }
    result.plan_bytes=owned_bytes()-result.payload_bytes-result.scratch_bytes;
    return result;
}
Status GraphTasks::drain_inline(DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,const DataFrameView* ingress) noexcept {
    inline_ticket_=last_ticket();inline_status_=Status::exhausted;
    inline_ingress_=ingress;
    while(pending()) {
        bool computed=false;
        while(queue()->run_one())computed=true;
        commit(delivery,callbacks);
        if(!computed && !completions() && !queue()->has_ready())break;
    }
    inline_ingress_=nullptr;inline_ticket_=0;
    return inline_status_;
}
namespace {
std::uint64_t add_delta(std::uint64_t accumulated,std::uint64_t after,std::uint64_t before) noexcept {
    const auto delta=after>=before?after-before:after;
    return accumulated+std::min(delta,UINT64_MAX-accumulated);
}
NodeStats accumulated_stats(const NodeStats& committed,const NodeStats& after,const NodeStats& before) noexcept {
    auto result=committed;result.node=after.node;
    result.calls=add_delta(result.calls,after.calls,before.calls);
    result.produced=add_delta(result.produced,after.produced,before.produced);
    result.errors=add_delta(result.errors,after.errors,before.errors);
    result.self_nanoseconds=add_delta(result.self_nanoseconds,after.self_nanoseconds,before.self_nanoseconds);
    result.deadline_misses=add_delta(result.deadline_misses,after.deadline_misses,before.deadline_misses);
    result.clipped_frames=add_delta(result.clipped_frames,after.clipped_frames,before.clipped_frames);
    result.clipped_values=add_delta(result.clipped_values,after.clipped_values,before.clipped_values);
    result.max_self_nanoseconds=std::max(result.max_self_nanoseconds,after.max_self_nanoseconds);
    result.maximum_before_clamp=std::max(result.maximum_before_clamp,after.maximum_before_clamp);
    for(std::size_t bucket=0;bucket<result.self_histogram.size();++bucket)
        result.self_histogram[bucket]=add_delta(result.self_histogram[bucket],after.self_histogram[bucket],before.self_histogram[bucket]);
    return result;
}
}

bool GraphTasks::may_stage(const GraphTask& candidate) const noexcept {
    if(!staged(candidate.node))return false;
    std::size_t free=0;
    for(std::size_t slot=candidate.node*records_;slot<(candidate.node+1)*records_;++slot)
        if(work_->tasks[slot].phase==GraphTask::Phase::Free)++free;
    free=std::min(free,free_workspaces(candidate.node));
    if(free>1)return true;
    if(!free)return false;
    // Keep the final record for the earliest unresolved promise. A future
    // completed value must never occupy the storage needed by its predecessor.
    return final_workspace_blocker(candidate)==absent;
}

void GraphTasks::commit_state(GraphTask& task) noexcept {
    auto& live=(*work_->states)[task.node];auto& working=*task.working_state;
    const auto stats=accumulated_stats(live.stats,working.stats,task.stats_before);
    if(task.terminal!=TaskTerminal::Succeeded) {live.stats=stats;return;}
    if(!live.numeric_marker && live.pending_discontinuity) {
        working.numeric_stamp.discontinuity=true;
        for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal)
            task.outputs[task.output_order[ordinal]].frame.mark_discontinuity();
    }
    working.stats=stats;swap_working_state(live,working);
}

void GraphTasks::commit_finished() noexcept {
    for(std::size_t budget=32;budget;--budget) {
        const auto slot=events_->tasks.pop(Commit);if(slot==absent)break;
        commit_finished(work_->tasks[slot]);
    }
}
void GraphTasks::commit_finished(GraphTask& task) noexcept {
    if(!delivery_current(task) || !lineage_current(task)) {
        stale_result(task);finish_workspace(task);return;
    }
    const auto order=causal_blocker(task);
    if(order!=absent){events_->tasks.push(task_key(order),task.slot);return;}
    const auto strand=publication_strand(task.node);
    if(strand!=absent){events_->tasks.push(strand_key(strand),task.slot);return;}
    commit_state(task);retain_outputs(task);commit_publications(task);release_unused_input(task);
    finish_workspace(task);
}
void GraphTasks::finish_workspace(GraphTask& task) noexcept {
    release_workspace(task);transition(task,GraphTask::Phase::Routing);
}
} // namespace dataflow_runtime::detail
