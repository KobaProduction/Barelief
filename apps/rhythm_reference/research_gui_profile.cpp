// SPDX-License-Identifier: AGPL-3.0-or-later
#include "research_profile.h"
#include <rhythm_graph_adapters/host_providers.h>

dataflow_runtime::NumericRuntimeProfile research_profile_for_gui(dataflow_runtime::NumericRuntimeProfile profile) {
    rhythm_graph_adapters::attach_host_reference_fourier(profile);
    const auto backend = profile.fourier_backend;
    return research_profile(std::move(profile), backend);
}
