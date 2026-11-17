// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_runtime/execution.h>
#include <dataflow_runtime/numeric_operation.h>
namespace mir_native_execution {
// Explicit cold conversion to existing numeric observation storage. Uses the
// shared public binding helper; never reinterprets string/bool/ragged records.
// Those remain fully typed in the common Result/Observation interface.
// Graph provenance and coordinate leases must come from the invoking runtime.
signal_contracts::Status publish_numeric(const mir_native_runtime::Output&,
    dataflow_runtime::NumericOperationOrigin,dataflow_runtime::NumericOperationOutput&,
    const signal_contracts::FrameLimits&,signal_contracts::ValueDomain);
}
