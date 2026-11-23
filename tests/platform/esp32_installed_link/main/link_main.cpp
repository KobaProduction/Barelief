#include <dataflow_runtime/runtime.h>
#include <dsp_kernels/dsp.h>
#include <embedded_support/profile.h>
#include <embedded_support/synthetic_pipeline.h>

extern "C" void app_main() {
    dsp_kernels::PreparedRfft transform;
    if (!transform.prepare(dsp_kernels::max_fft_samples)) {
        return;
    }
    const embedded_support::Profile profile{};
    const auto composition = embedded_support::device_profile(profile);
    const auto graph = embedded_support::default_processing_graph(profile, "installed-esp32");
    dataflow_runtime::GraphExecutor executor(composition.runtime);
    const graph_core::NumericRuntimeLimits limits{composition.runtime.admission, composition.runtime.resources,
        composition.runtime.preparation_values};
    graph_core::PreparedExecution candidate;
    if (executor.prepare_numeric(graph, limits, candidate) != signal_contracts::Status::ok ||
        executor.apply(std::move(candidate)) != signal_contracts::Status::ok) {
        return;
    }
    executor.plan()->inspect_numeric_buffers(*executor.context(), nullptr, nullptr);
}
