// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <dsp_kernels/prepared_resampler.h>

namespace desktop_resampling {
// Opt-in constant-rate finite-window provider; prepared streaming is unsupported.
const dsp_kernels::ResamplerBackendFactory &soxr_backend_factory() noexcept;
} // namespace desktop_resampling
