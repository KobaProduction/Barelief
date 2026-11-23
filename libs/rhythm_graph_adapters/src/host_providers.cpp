// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_graph_adapters/host_providers.h>

#include <rhythm_graph_adapters/profile.h>
#include <kiss_backend.h>
#include <ooura_backend.h>
#include <pffft_backend.h>
#include <sinc_backend.h>
#include <speex_backend.h>
#include <utility>

namespace rhythm_graph_adapters {
dataflow_runtime::NumericRuntimeProfile with_host_reference_operations(
    dataflow_runtime::NumericRuntimeProfile profile,std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows) {
    const auto resampler=std::shared_ptr<const dsp_kernels::ResamplerBackendFactory>(
        &desktop_resampling::sinc_backend_factory(),[](const auto*){});
    return with_reference_operations(std::move(profile),{},resampler,std::move(rows));
}
void select_host_reference_speex(dataflow_runtime::NumericRuntimeProfile& profile) noexcept {
    profile.resampler_backend=&desktop_resampling::speex_backend_factory();
}
void attach_host_reference_fourier(dataflow_runtime::NumericRuntimeProfile& profile) {
    const auto static_factory=[](const auto*){};
    profile.additional_fourier_backends.emplace_back(&desktop_fourier::kiss_backend_factory(),static_factory);
    profile.additional_fourier_backends.emplace_back(&desktop_fourier::ooura_backend_factory(),static_factory);
    profile.additional_fourier_backends.emplace_back(&desktop_fourier::pffft_backend_factory(),static_factory);
}
}
