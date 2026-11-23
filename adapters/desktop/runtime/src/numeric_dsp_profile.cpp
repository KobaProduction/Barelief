#include <desktop/numeric_dsp_profile.h>
#include <graph_core/host_dsp_profile.h>
#include <utility>

namespace desktop {
dataflow_runtime::NumericRuntimeProfile with_numeric_dsp(dataflow_runtime::NumericRuntimeProfile profile) {
    return graph_core::with_host_dsp(std::move(profile));
}
}
