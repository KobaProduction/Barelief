// SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later
#pragma once
#include <dsp_kernels/fourier_backend.h>

namespace desktop_fourier {
// Optional ordered real power-of-two backend. No default selects it.
const dsp_kernels::FourierBackendFactory &pffft_backend_factory() noexcept;
} // namespace desktop_fourier
