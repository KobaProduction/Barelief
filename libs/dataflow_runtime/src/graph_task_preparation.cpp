#include "numeric_preparation.h"
#include "history_publication.h"
#include "preparation_support.h"

namespace dataflow_runtime {
using namespace detail;
using namespace signal_contracts;
namespace {
bool add_scheduler_memory(graph_core::MemoryRequirements& memory,const domain::ProcessingResources& extra) noexcept {
    return numeric_add(memory.state_bytes,extra.plan_bytes) && numeric_add(memory.buffer_bytes,extra.payload_bytes) &&
        numeric_add(memory.scratch_bytes,extra.scratch_bytes);
}
bool add_scheduler_admission(domain::ProcessingGraphAdmission& admission,const domain::ProcessingResources& extra) noexcept {
    return numeric_add(admission.resources.plan_bytes,extra.plan_bytes) && numeric_add(admission.resources.payload_bytes,extra.payload_bytes) &&
        numeric_add(admission.resources.scratch_bytes,extra.scratch_bytes) && numeric_add(admission.peak_bytes,extra.plan_bytes) &&
        numeric_add(admission.peak_bytes,extra.payload_bytes) && numeric_add(admission.peak_bytes,extra.scratch_bytes);
}
bool scheduler_dimensions_fit(const domain::ProcessingResources& used,const domain::ProcessingResources& maximum) noexcept {
    return used.plan_bytes<=maximum.plan_bytes && used.payload_bytes<=maximum.payload_bytes && used.scratch_bytes<=maximum.scratch_bytes;
}
bool scheduler_peak_fits(const graph_core::MemoryRequirements& memory,std::size_t retained,std::size_t maximum) noexcept {
    std::size_t peak=memory.state_bytes;
    return numeric_add(peak,memory.buffer_bytes) && numeric_add(peak,memory.scratch_bytes) &&
        numeric_add(peak,retained) && peak<=maximum;
}
}
Status NumericPreparation::prepare_ready_tasks() {
    const auto capability=bind_execution_capabilities();if(capability!=Status::ok)return capability;
    std::size_t baseline=plan->impl_->memory.state_bytes;
    if(!numeric_add(baseline,plan->impl_->memory.buffer_bytes) || !numeric_add(baseline,plan->impl_->memory.scratch_bytes) ||
       !numeric_add(baseline,checked_profile.resources.retained_working_bytes) || baseline>profile.resources.max_peak_bytes)return Status::exhausted;
    return allocate_task_scheduler(profile.resources.max_peak_bytes-baseline);
}
Status NumericPreparation::bind_execution_capabilities() {
    for(std::size_t at=0;at<plan->impl_->nodes.size();++at) {
        auto& node=plan->impl_->nodes[at];const auto& state=c->impl_->states[at];
        node.execution=state.extension?state.extension->execution_capability():execution_capability(node.operation);
        if(profile.ready_task_executor && !execution_parallel_compatible(node.execution,profile.ready_task_workers))return Status::incompatible_contract;
        if(state.extension && node.execution.independent_invocations && !state.extension->independent_invocations_compatible())return Status::incompatible_contract;
        if(node.execution.workspace==ExecutionWorkspace::PerInvocation && node.execution.independent_invocations &&
           (node.execution.work==ExecutionClass::Pure || node.execution.work==ExecutionClass::IndependentWindow))
            node.execution.read_side=ExecutionReadSide::Staged;
    }
    return Status::ok;
}
Status NumericPreparation::validate_committed_versions() const noexcept {
    for(const auto& state:c->impl_->states)if(!history_state_usable(state))return Status::exhausted;
    return Status::ok;
}
Status NumericPreparation::allocate_task_scheduler(std::size_t available) {
    auto tasks=std::make_unique<detail::GraphTasks>(plan,c->impl_->state_storage,plan->impl_->nodes,*plan->impl_->numeric_graph,plan->impl_->numeric_profile,plan->impl_->routing_aliases,available);
    const auto status=tasks->preparation_status();if(status!=Status::ok)return status;
    const auto accounted=account_task_scheduler(tasks->resources());if(accounted!=Status::ok)return accounted;
    c->impl_->tasks=std::move(tasks);return Status::ok;
}
Status NumericPreparation::account_task_scheduler(const domain::ProcessingResources& scheduler) noexcept {
    auto memory=plan->impl_->memory;
    if(!add_scheduler_memory(memory,scheduler))return Status::overflow;
    if(!scheduler_peak_fits(memory,checked_profile.resources.retained_working_bytes,profile.resources.max_peak_bytes))return Status::exhausted;
    auto& admission=*plan->impl_->numeric_admission;
    if(!add_scheduler_admission(admission,scheduler))return Status::overflow;
    if(admission.peak_bytes>profile.resources.max_peak_bytes ||
       !scheduler_dimensions_fit(admission.resources,profile.resources.maximum))return Status::exhausted;
    plan->impl_->memory=memory;return Status::ok;
}
} // namespace dataflow_runtime
