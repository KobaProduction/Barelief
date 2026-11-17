// SPDX-License-Identifier: Zlib
#pragma once
#include <dsp_kernels/fourier_backend.h>
namespace mir_fourier {
// Optional pinned LibXtract Double FFTSG, ordered real forward.
const dsp_kernels::FourierBackendFactory& fftsg64_backend_factory() noexcept;
}
