// SPDX-License-Identifier: GPL-3.0-or-later
#include "ooura_backend.h"
#include <mir_reference_ports/aubio_ooura.h>

namespace desktop_fourier {
const dsp_kernels::FourierBackendFactory& ooura_backend_factory() noexcept {
    return mir_fourier::finite_aubio_ooura_backend_factory();
}
}
