// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mir_reference_ports/native_fourier_backend.h>

namespace mir_fourier {
// Pinned aubio Float32 real FFT, power-of-two N>=2. Native preparation
// takes an explicit caller ceiling and preserves defined IEEE arithmetic.
class AubioOouraBackendFactory final:public NativeFourierBackendFactory {
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    explicit AubioOouraBackendFactory(std::size_t maximum_samples) noexcept:maximum_(maximum_samples) {}
    const char* id() const noexcept override;
    bool query(dsp_kernels::FourierBackendRequest,dsp_kernels::FourierBackendResources&) const noexcept override;
    std::unique_ptr<NativeFourierBackend> prepare_native(dsp_kernels::FourierBackendRequest) const override;
private:
    std::size_t maximum_;
};
// The ordinary research FFT profile offers finite-only processing up to the
// lower of the compiled FFT cap and 16384 samples.
const dsp_kernels::FourierBackendFactory& finite_aubio_ooura_backend_factory() noexcept;
}
