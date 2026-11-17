// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <mir_reference_ports/native_fourier_service.h>
namespace mir_fourier {
// Uses the existing locally pinned PocketFFT C++ math. Cold and allocating;
// independent from GPL KISS/Ooura research targets and Float32-only APIs.
std::shared_ptr<const NativeFourierService> make_pocketfft_native_service(std::size_t maximum_samples);
}
