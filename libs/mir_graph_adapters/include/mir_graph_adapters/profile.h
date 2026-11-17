#pragma once
#include <mir_graph_adapters/factory.h>
#include <dataflow_runtime/runtime.h>

namespace mir_graph_adapters {
// Caller opts into the already linked family factories. Keep all admission,
// backend, clock and resource settings unchanged; preserve the previous factory
// as the final fallback. Failure preserves the entire profile.
signal_contracts::Status install_mir_operations(dataflow_runtime::NumericRuntimeProfile&,
    std::vector<OperationRegistration>);
}
