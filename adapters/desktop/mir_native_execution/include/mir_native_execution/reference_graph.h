// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_graph_adapters/profile.h>

namespace mir_native_execution {
// Immutable prepared capabilities and placement defaults from their source
// owners. Descriptions and runtime installation share the same factories.
const std::vector<mir_graph_adapters::OperationRegistration>& reference_prepared_registrations();
signal_contracts::Status install_reference_graph_operations(dataflow_runtime::NumericRuntimeProfile&);
}
