#pragma once

namespace dataflow_runtime {
struct NumericRuntimeProfile;
}

namespace graph_core {
dataflow_runtime::NumericRuntimeProfile with_host_dsp(dataflow_runtime::NumericRuntimeProfile);
}
