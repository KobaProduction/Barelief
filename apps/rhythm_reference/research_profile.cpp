// SPDX-License-Identifier: AGPL-3.0-or-later
#include "research_profile.h"
#include <rhythm_graph_adapters/profile.h>
#include <sinc_backend.h>
#include <speex_backend.h>
#include <algorithm>
#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
#include <mir_native_execution/reference_graph.h>
#include <stdexcept>
#endif

namespace {
constexpr std::size_t research_elements=4194304,research_payload=16777216;
constexpr signal_contracts::FrameLimits research_frames{8,4194304,16777216,1048576,4096,65536};

dataflow_runtime::NumericRuntimeProfile research_operations(dataflow_runtime::NumericRuntimeProfile profile,
    std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows) {
    profile.kernels.max_elements=std::max(profile.kernels.max_elements,research_elements);
    profile.kernels.max_input_bytes=std::max(profile.kernels.max_input_bytes,research_payload);
    profile.kernels.max_output_bytes=std::max(profile.kernels.max_output_bytes,research_payload);
    auto result=rhythm_graph_adapters::with_reference_operations(std::move(profile),{},
        std::shared_ptr<const dsp_kernels::ResamplerBackendFactory>(&desktop_resampling::sinc_backend_factory(),[](auto*){}),std::move(rows));
#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
    if(mir_native_execution::install_reference_graph_operations(result)!=signal_contracts::Status::ok)
        throw std::runtime_error("Cannot install native MIR graph operations");
#endif
    return result;
}
}

dataflow_runtime::NumericRuntimeProfile attach_research_operations(dataflow_runtime::NumericRuntimeProfile profile) {
    return research_operations(std::move(profile),{});
}

namespace {
dataflow_runtime::NumericRuntimeProfile with_research_profile(dataflow_runtime::NumericRuntimeProfile profile,
    std::shared_ptr<const dsp_kernels::FourierBackendFactory> fourier,
    std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows) {
    profile.admission.frame=research_frames;
    profile.admission.max_nodes=512;profile.admission.max_edges=4096;
    profile.admission.max_ports_per_node=128;profile.admission.max_parameters_per_node=128;
    profile.admission.max_owned_metadata_bytes=std::max(std::size_t{4194304},profile.admission.max_owned_metadata_bytes);
    profile.resources.maximum.plan_bytes=33554432;
    profile.resources.maximum.payload_bytes=536870912;
    profile.resources.maximum.scratch_bytes=536870912;
    profile.resources.max_peak_bytes=2147483648ULL;
    profile.resources.retained_working_bytes=std::max(std::size_t{335544320},profile.resources.retained_working_bytes);
    profile.shared_silence_bytes=research_payload;
    profile.resampler_backend=&desktop_resampling::speex_backend_factory();
    profile.fourier_backend=std::move(fourier);
    return research_operations(std::move(profile),std::move(rows));
}
}

dataflow_runtime::NumericRuntimeProfile research_profile(dataflow_runtime::NumericRuntimeProfile profile,
    std::shared_ptr<const dsp_kernels::FourierBackendFactory> fourier) {
    return with_research_profile(std::move(profile),std::move(fourier),{});
}

dataflow_runtime::NumericRuntimeProfile offline_research_profile(
    std::shared_ptr<const dsp_kernels::FourierBackendFactory> fourier,
    std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows) {
    dataflow_runtime::NumericRuntimeProfile profile{{512,2048,16,32,1048576,4194304,research_frames},
        // Input/collector, bounded captures and serialization/decoder ownership
        // are charged against the same process peak before graph preparation.
        {{33554432,536870912,536870912,1048576},335544320,2147483648ULL},
        {4194304,8,16777216,16777216,16777216},{true,true,true}};
    profile.music_enabled=true;profile.experimental_resampling_enabled=true;
    return with_research_profile(std::move(profile),std::move(fourier),std::move(rows));
}
