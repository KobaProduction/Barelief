#pragma once
#include <dsp_kernels/fourier_backend.h>
#include <memory>

namespace mir_fourier {
// Portable source-native extension: shape/disjointness are checked, while
// nonfinite input and resulting IEEE values are preserved like pinned KISS130.
// Ordinary FourierBackend::process retains its finite-only contract.
class NativeFourierBackend:public dsp_kernels::FourierBackend {
public:
    bool supports_ieee() const noexcept final {return true;}
    virtual bool process_ieee(std::span<const float>,std::span<float>) noexcept=0;
};
class NativeFourierBackendFactory:public dsp_kernels::FourierBackendFactory {
public:
    bool supports_ieee() const noexcept final {return true;}
    virtual std::unique_ptr<NativeFourierBackend> prepare_native(dsp_kernels::FourierBackendRequest) const=0;
    std::unique_ptr<dsp_kernels::FourierBackend> prepare(dsp_kernels::FourierBackendRequest request) const final {
        return prepare_native(request);
    }
};
}
