#include "execution_policy.h"
#include <domain/numeric/common_operations.h>
#include <domain/numeric/sequence_operations.h>

namespace dsp_graph_adapters::detail {
namespace {
using namespace dataflow_runtime;
ExecutionCapability invocation(ExecutionClass work,std::size_t outputs,std::size_t inputs) noexcept {
    ExecutionCapability result;
    result.backend_participants=1;result.affinity=ExecutionThreadAffinity::AnyWorker;
    result.work=work;result.max_emissions=outputs;result.max_pending_inputs=inputs;
    result.serial_reason="exclusive prepared operation scratch and output storage";
    return result;
}
bool held_inputs(const NumericOperationPolicy& policy) noexcept {
    for(const auto& input:policy.inputs)
        if(input.use!=NumericInputUse::Frame)return true;
    return false;
}
ExecutionClass common_class(const NumericOperationNodeView& node,const NumericOperationPolicy& policy) noexcept {
    if(policy.mode==NumericOperationMode::ContinuingStream)return ExecutionClass::OrderedStream;
    if(node.kind=="TemporalFrameSequence")return ExecutionClass::IndependentWindow;
    if(held_inputs(policy) || node.inputs.size()>1)return ExecutionClass::Join;
    return ExecutionClass::Pure;
}
void unknown(ExecutionCapability& result) noexcept {
    result.backend_participants=0;result.affinity=ExecutionThreadAffinity::Unknown;
    result.serial_reason="binding has no declared execution capability";
}
}
void common_execution_policy(const dataflow_runtime::NumericOperationNodeView& node,
    dataflow_runtime::NumericOperationPolicy& policy) noexcept {
    policy.execution=invocation(common_class(node,policy),node.outputs.size(),node.inputs.size());
    if(!domain::common_operation_spec(node.kind))unknown(policy.execution);
    // These concrete CommonKernel clones deep-copy all mutable vectors and
    // primitive scratch. Descriptor/configuration sharing is immutable. A
    // held-input convolution remains a Join with its exclusive input version.
    if(policy.execution.work==ExecutionClass::Pure &&
       (node.kind=="FilterMatrixProjection" || node.kind=="SameConvolution")){
        policy.execution.workspace=ExecutionWorkspace::PerInvocation;
        policy.execution.independent_invocations=true;
        policy.execution.serial_reason="independent invocation requires a cold-prepared deep clone and separate outputs";
    }
    // InverseFourier's selected backend policy is checked by Prepare, rather
    // than inferred from a kind, backend ID, or scratch byte estimate.
}
void sequence_execution_policy(const dataflow_runtime::NumericOperationNodeView& node,
    dataflow_runtime::NumericOperationPolicy& policy,bool nested_workers) noexcept {
    const auto work=policy.mode==NumericOperationMode::ContinuingStream?
        ExecutionClass::OrderedStream:ExecutionClass::IndependentWindow;
    policy.execution=invocation(work,node.outputs.size(),node.inputs.size());
    if(!domain::sequence_operation_spec(node.kind))unknown(policy.execution);
    if(nested_workers){
        policy.execution.affinity=ExecutionThreadAffinity::FixedLane;
        policy.execution.serial_reason="nested row executor is excluded from the shared worker profile";
    }
}
}
