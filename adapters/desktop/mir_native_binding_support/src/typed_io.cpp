// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_native_binding_support/typed_io.h>
namespace mir_native_binding_support {
Status validate_input(const dataflow_runtime::NumericOperationInput& input,const signal_contracts::NumericBufferContract& expected,
    const signal_contracts::FrameLimits& limits,signal_contracts::ValueDomain values) noexcept {
    if(input.status!=Status::ok)return Status::unavailable;
    if(!input.value.contract || input.value.planes.size()!=1 || !signal_contracts::same_physical_contract(*input.value.contract,expected))return Status::incompatible_contract;
    auto status=signal_contracts::validate_view(input.value,limits);if(status!=Status::ok)return status;
    return signal_contracts::validate_values(input.value,values,limits);
}
Status validate_output(const dataflow_runtime::NumericOperationOutput& output,const signal_contracts::FrameLimits& limits) noexcept {
    if(!output.value.contract || output.value.planes.size()!=1)return Status::invalid_argument;
    return signal_contracts::validate_mutable(output.value,limits);
}
}
