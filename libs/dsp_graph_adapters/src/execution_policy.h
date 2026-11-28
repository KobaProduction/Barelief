#pragma once
#include <dataflow_runtime/numeric_operation.h>

namespace dsp_graph_adapters::detail {
void common_execution_policy(const dataflow_runtime::NumericOperationNodeView&,
    dataflow_runtime::NumericOperationPolicy&) noexcept;
void sequence_execution_policy(const dataflow_runtime::NumericOperationNodeView&,
    dataflow_runtime::NumericOperationPolicy&,bool nested_workers) noexcept;
}
