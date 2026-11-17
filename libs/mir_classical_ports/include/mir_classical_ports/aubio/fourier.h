// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <mir_reference_ports/aubio_ooura.h>
namespace mir_classical_ports::aubio {
using OouraBackendFactory=mir_fourier::AubioOouraBackendFactory;
std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> make_ooura_backend(std::size_t maximum_samples);
}
