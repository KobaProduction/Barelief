// SPDX-License-Identifier: AGPL-3.0-or-later
#include "execution_policy.h"

namespace rhythm_graph_adapters::detail {
namespace {
using namespace dataflow_runtime;
ExecutionClass work_class(const NumericOperationPolicy& policy) noexcept {
    if(policy.mode==NumericOperationMode::ContinuingStream)return ExecutionClass::OrderedStream;
    for(const auto& input:policy.inputs)
        if(input.use!=NumericInputUse::Frame)return ExecutionClass::Join;
    return ExecutionClass::IndependentWindow;
}
bool needs_resampler(std::string_view kind) noexcept {
    return kind=="BTrackHistoryResample" || kind=="AdaptedBTrackHistoryResample";
}
}
void execution_policy(const dataflow_runtime::NumericOperationNodeView& node,
    dataflow_runtime::NumericOperationPolicy& policy,const dsp_kernels::ResamplerBackendFactory* resampler) noexcept {
    auto& capability=policy.execution;
    capability.work=work_class(policy);capability.backend_participants=1;
    capability.affinity=ExecutionThreadAffinity::AnyWorker;
    capability.max_emissions=node.outputs.size();capability.max_pending_inputs=node.inputs.size();
    capability.serial_reason="source processor and scratch belong to one exclusive invocation";
    if(needs_resampler(node.kind) && resampler){
        capability.backend_participants=resampler->execution_participants();
        capability.affinity=resampler->execution_any_worker()?ExecutionThreadAffinity::AnyWorker:ExecutionThreadAffinity::Unknown;
        capability.serial_reason="window resampler execution policy is part of the invocation budget";
    }
}
}
