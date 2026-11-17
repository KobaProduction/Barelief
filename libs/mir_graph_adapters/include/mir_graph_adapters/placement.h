// SPDX-License-Identifier: MIT
#pragma once
#include <domain/graph/node_factory.h>

namespace mir_graph_adapters {
// Explicit, caller-selected editor geometry for the new block. There is no
// graph/link inspection. The active device profile validates the authored DTO.
struct OperationPlacement {
    const domain::NodeFactorySettings& settings;
    const domain::ProcessingPort& pcm_input;
    const domain::ProcessingAdmissionLimits& limits;
};

// A scalar derived from the declared input clock, with its own physical type.
bool placement_scalar_output(const OperationPlacement&,domain::PortId,
    signal_contracts::NumericUnit,domain::ProcessingPort&);
}
