// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dataflow_runtime/runtime.h>
namespace dsp_graph_adapters { class TempogramRowExecutor; }
inline constexpr std::size_t research_local_control_envelope_bytes=8*1024*1024;

dataflow_runtime::NumericRuntimeProfile attach_research_operations(dataflow_runtime::NumericRuntimeProfile);
dataflow_runtime::NumericRuntimeProfile research_profile_for_gui(dataflow_runtime::NumericRuntimeProfile);

dataflow_runtime::NumericRuntimeProfile research_profile(
    dataflow_runtime::NumericRuntimeProfile,
    std::shared_ptr<const dsp_kernels::FourierBackendFactory>);
// Bounded, optional offline composition; no desktop capture/transport owner.
dataflow_runtime::NumericRuntimeProfile offline_research_profile(
    std::shared_ptr<const dsp_kernels::FourierBackendFactory>,
    std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> tempogram_rows={});
