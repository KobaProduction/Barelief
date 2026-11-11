#include <desktop/numeric_dsp_profile.h>
#include <dsp_graph_adapters/profile.h>
#include <speex_backend.h>
#include <utility>

namespace desktop {
dataflow_runtime::NumericRuntimeProfile with_numeric_dsp(dataflow_runtime::NumericRuntimeProfile profile) {
    profile.music_enabled=true;
    profile.experimental_resampling_enabled=true;
    profile.resampler_backend=&desktop_resampling::speex_backend_factory();
    return dsp_graph_adapters::with_dsp_operations(std::move(profile));
}
}
