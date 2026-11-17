// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dataflow_runtime/numeric_operation.h>
#include <domain/processing_contracts.h>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
namespace mir_native_binding_support {
const domain::ProcessingParameterValue* parameter(const dataflow_runtime::NumericOperationNodeView&,std::string_view) noexcept;
bool integer_parameter(const dataflow_runtime::NumericOperationNodeView&,std::string_view,std::size_t,std::size_t&) noexcept;
bool signed_integer_parameter(const dataflow_runtime::NumericOperationNodeView&,std::string_view,std::int64_t,std::int64_t&) noexcept;
bool boolean_parameter(const dataflow_runtime::NumericOperationNodeView&,std::string_view,bool,bool&) noexcept;
bool string_parameter(const dataflow_runtime::NumericOperationNodeView&,std::string_view,std::string_view,std::string_view&) noexcept;
bool numeric_port(const dataflow_runtime::NumericOperationNodeView&,bool,domain::PortId,signal_contracts::NumericBufferContract&) noexcept;
const dataflow_runtime::NumericOperationInput* input_at(std::span<const dataflow_runtime::NumericOperationInput>,domain::PortId) noexcept;
dataflow_runtime::NumericOperationOutput* output_at(std::span<dataflow_runtime::NumericOperationOutput>,domain::PortId) noexcept;
bool disjoint_operation_buffers(std::span<const dataflow_runtime::NumericOperationInput>,std::span<const dataflow_runtime::NumericOperationOutput>) noexcept;
void invalidate_outputs(std::span<dataflow_runtime::NumericOperationOutput>) noexcept;
dataflow_runtime::NumericOperationOrigin frame_origin(const dataflow_runtime::NumericOperationInput*,bool enabled=true) noexcept;
bool equal_frame_identity(const dataflow_runtime::NumericOperationInput&,const dataflow_runtime::NumericOperationInput&) noexcept;
bool fixed_mono_shape(const signal_contracts::NumericBufferContract&,signal_contracts::DType,signal_contracts::Rank,std::size_t,std::size_t=1) noexcept;
template<class T> bool number_parameter(const dataflow_runtime::NumericOperationNodeView& node,std::string_view key,T fallback,T& out,
    signal_contracts::ValueDomain values=signal_contracts::ValueDomain::FiniteOnly) noexcept {
    const auto* found=parameter(node,key);if(!found)out=fallback;
    else {const auto* literal=std::get_if<signal_contracts::NumericLiteral>(found);if(!literal)return false;
        out=std::visit([](auto number){return T(number);},*literal);}
    return values==signal_contracts::ValueDomain::AnyIeee || std::isfinite(out);
}
}
