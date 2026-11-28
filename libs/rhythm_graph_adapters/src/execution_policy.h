// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dataflow_runtime/numeric_operation.h>
#include <dsp_kernels/prepared_resampler.h>

namespace rhythm_graph_adapters::detail {
void execution_policy(const dataflow_runtime::NumericOperationNodeView&,
    dataflow_runtime::NumericOperationPolicy&,const dsp_kernels::ResamplerBackendFactory*) noexcept;
}
