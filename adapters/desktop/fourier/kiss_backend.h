#pragma once
#include <dsp_kernels/fourier_backend.h>
namespace mir_fourier {class NativeFourierBackendFactory;}
namespace desktop_fourier {
// Optional pinned KISS FFT130 Float32 provider. No application/SDK default
// selects it. The returned static factory is borrowed only during preparation.
const dsp_kernels::FourierBackendFactory& kiss_backend_factory() noexcept;
// Same KISS plan with a caller-supplied ceiling and an explicit IEEE path.
std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> make_native_kiss_backend(std::size_t maximum_samples);
}
