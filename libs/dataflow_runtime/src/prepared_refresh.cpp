#include "runtime_internal.h"
#include "preparation_support.h"
#include "history_publication.h"
#include "streaming_rhythm_publication.h"
#include <algorithm>
#include <new>
#include <stdexcept>

namespace dataflow_runtime {
using signal_contracts::Status;
namespace {
Status reprepare_copy_targets(std::span<detail::State> states) {
    for(auto& state:states)if(!detail::streaming_copy_target_fresh(state)){
        const auto status=detail::reprepare_streaming_copy_target(state);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
bool usable_history_states(std::span<const detail::State> states) noexcept {
    return std::all_of(states.begin(),states.end(),detail::history_state_usable);
}
}
Status GraphExecutor::retain_prepared_context(const std::shared_ptr<RuntimeContext>& context,graph_core::MemoryRequirements memory) noexcept {
    if(!reserve_context(context,memory)) {
        if(!unregistered_.context.expired() && unregistered_.identity!=context.get())return Status::would_block;
        unregistered_={context,memory,context.get()};return Status::exhausted;
    }
    if(unregistered_.identity==context.get())unregistered_={};
    return Status::ok;
}

bool GraphExecutor::refresh_target_matches(const graph_core::PreparedExecution& execution,
    const std::shared_ptr<const PreparedGraph>& expected) const noexcept {
    return refresh_gate_.use_count()==1 && !has_pending_tasks() && execution && expected &&
        execution.plan.get()==expected.get() && execution.context.get()==prepared_context_ && plan_.get()==prepared_base_plan_;
}
GraphExecutor::PreparedRefreshLease GraphExecutor::pin_prepared_refresh(const graph_core::PreparedExecution& execution) const noexcept {
    PreparedRefreshLease lease;
    const auto expected=prepared_.lock();
    if(!refresh_target_matches(execution,expected) || !admit_refresh(*expected))return lease;
    lease.base_=pin_preparation_base();if(!lease.base_)return {};
    const auto candidate=std::static_pointer_cast<RuntimeContext>(execution.context);
    if(!reserve_context(candidate,expected->memory_requirements()))return lease;
    lease.claim_=refresh_gate_;
    lease.owner_=this;lease.plan_=expected;lease.context_=candidate;
    lease.generation_=prepared_generation_;return lease;
}

Status GraphExecutor::refresh_prepared_detached(PreparedRefreshLease& lease) const noexcept {
#if defined(__cpp_exceptions)
    try {
#endif
    if(lease.owner_!=this || !lease || !lease.base_)return Status::invalid_argument;
    return refresh_candidate_state(lease);
#if defined(__cpp_exceptions)
    }catch(const std::bad_alloc&){return Status::exhausted;}
    catch(const std::length_error&){return Status::exhausted;}
#endif
}
Status GraphExecutor::refresh_candidate_retained_state(PreparedRefreshLease& lease) const {
    if(!lease.base_.plan || !lease.base_.context_owner)return Status::ok;
    if(!retained_streams_fit(*lease.plan_,*lease.context_,*lease.base_.plan,*lease.base_.context_owner))return Status::exhausted;
    lease.plan_->refresh_state(*lease.context_,*lease.base_.plan,*lease.base_.context_owner);
    detail::invalidate_corrected_public(lease.context_->impl_->states);
    return Status::ok;
}

Status GraphExecutor::refresh_candidate_state(PreparedRefreshLease& lease) const {
    auto* tasks=lease.context_->impl_->tasks.get();
    if(lease.context_.get()==context_.get() || (tasks && !tasks->streaming_refresh_eligible()))return Status::would_block;
    if(tasks)tasks->streaming_refresh_ready(false);
    const auto prepared=reprepare_copy_targets(lease.context_->impl_->states);if(prepared!=Status::ok)return prepared;
    const auto retained=refresh_candidate_retained_state(lease);if(retained!=Status::ok)return retained;
    if(!usable_history_states(lease.context_->impl_->states))return Status::exhausted;
    finish_refresh_state(lease);
    return Status::ok;
}
void GraphExecutor::finish_refresh_state(PreparedRefreshLease& lease) const noexcept {
    auto* tasks=lease.context_->impl_->tasks.get();
    lease.context_->impl_->mutation_revision=lease.base_.state_revision;
    if(lease.context_->impl_->tasks)lease.context_->impl_->tasks->synchronize_admission();
    if(tasks)tasks->streaming_refresh_ready(true);
    lease.finished_=true;
}

Status GraphExecutor::register_prepared_refresh(const PreparedRefreshLease& lease) noexcept {
    const auto expected=prepared_.lock();
    if(lease.owner_!=this || !lease.finished_ || !lease || !expected ||
       lease.generation_!=prepared_generation_ || expected!=lease.plan_ || lease.context_.get()!=prepared_context_)return Status::invalid_argument;
    if(has_pending_tasks() || plan_.get()!=lease.base_.plan.get() ||
       (context_ && context_->mutation_revision()!=lease.base_.state_revision))return Status::would_block;
    prepared_state_revision_=lease.base_.state_revision;return Status::ok;
}

graph_core::frames::Status GraphExecutor::refresh_platform_prepared_detached(PreparedRefreshLease& lease) const noexcept {
    return graph_core::frames::Status(refresh_prepared_detached(lease));
}

graph_core::frames::Status GraphExecutor::register_platform_prepared_refresh(const PreparedRefreshLease& lease) noexcept {
    return graph_core::frames::Status(register_prepared_refresh(lease));
}

void GraphExecutor::discard_prepared() noexcept {
    prepared_.reset();prepared_context_=nullptr;prepared_base_plan_=nullptr;
    if(prepared_generation_!=UINT64_MAX)++prepared_generation_;
}

std::size_t GraphExecutor::retired_bytes() const noexcept {
    std::size_t total=0;
    if(!unregistered_.context.expired()) {
        if(!detail::numeric_add(total,unregistered_.memory.state_bytes) || !detail::numeric_add(total,unregistered_.memory.buffer_bytes) ||
           !detail::numeric_add(total,unregistered_.memory.scratch_bytes))return SIZE_MAX;
    }
    for(const auto& retired:retired_)if(!retired.context.expired() && retired.identity!=context_.get() && retired.identity!=prepared_context_) {
        if(!detail::numeric_add(total,retired.memory.state_bytes) ||
           !detail::numeric_add(total,retired.memory.buffer_bytes) ||
           !detail::numeric_add(total,retired.memory.scratch_bytes))return SIZE_MAX;
    }
    return total;
}

bool GraphExecutor::admit_cutover(const PreparedGraph& candidate) const noexcept {
    auto total=prepared_external_retained_;
    const auto add=[&](graph_core::MemoryRequirements memory) {
        return detail::numeric_add(total,memory.state_bytes) && detail::numeric_add(total,memory.buffer_bytes) &&
            detail::numeric_add(total,memory.scratch_bytes);
    };
    return add(candidate.memory_requirements()) && (!plan_ || add(plan_->memory_requirements())) &&
        detail::numeric_add(total,retired_bytes()) && total<=candidate.impl_->numeric_profile.resources.max_peak_bytes;
}
bool GraphExecutor::admit_refresh(const PreparedGraph& candidate) const noexcept {
    auto total=prepared_external_retained_;
    const auto add=[&](graph_core::MemoryRequirements memory) {
        return detail::numeric_add(total,memory.state_bytes) && detail::numeric_add(total,memory.buffer_bytes) &&
            detail::numeric_add(total,memory.scratch_bytes);
    };
    // Cold fallback cloning can temporarily coexist with the candidate's old
    // processor. Reserve an entire candidate as a conservative bounded ledger.
    return add(candidate.memory_requirements()) && add(candidate.memory_requirements()) &&
        (!plan_ || add(plan_->memory_requirements())) && detail::numeric_add(total,retired_bytes()) &&
        total<=candidate.impl_->numeric_profile.resources.max_peak_bytes;
}

bool GraphExecutor::retire_context() noexcept {
    if(!context_)return true;
    if(context_.use_count()==1){if(context_->impl_->tasks)context_->impl_->tasks->retire_streaming_context();return true;}
    const auto slot=std::find_if(retired_.begin(),retired_.end(),[&](const RetiredContext& retired){return retired.context.expired() || retired.identity==context_.get() || retired.identity==prepared_context_;});
    if(slot==retired_.end())return false;
    *slot={context_,plan_->memory_requirements(),context_.get()};
    if(context_->impl_->tasks)context_->impl_->tasks->retire_streaming_context();
    return true;
}
bool GraphExecutor::reserve_context(const std::shared_ptr<const RuntimeContext>& context,graph_core::MemoryRequirements memory) const noexcept {
    for(const auto& retired:retired_)if(!retired.context.expired() && retired.identity==context.get())return true;
    const auto slot=std::find_if(retired_.begin(),retired_.end(),[&](const RetiredContext& retired){return retired.context.expired() || retired.identity==context_.get();});
    if(slot==retired_.end())return false;
    *slot={context,memory,context.get()};return true;
}
} // namespace dataflow_runtime
