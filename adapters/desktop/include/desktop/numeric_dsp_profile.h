#pragma once
#include <dataflow_runtime/runtime.h>

namespace desktop {
// Compose the desktop DSP operation factory and Speex backend with caller-owned limits.
dataflow_runtime::NumericRuntimeProfile with_numeric_dsp(dataflow_runtime::NumericRuntimeProfile);
}
