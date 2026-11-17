// SPDX-License-Identifier: GPL-3.0-or-later
#include <mir_classical_ports/aubio/fourier.h>

namespace mir_classical_ports::aubio {
std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> make_ooura_backend(std::size_t maximum) {
    return std::make_shared<OouraBackendFactory>(maximum);
}
}
