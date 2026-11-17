// SPDX-License-Identifier: BSD-3-Clause
#include "native_kiss_backend.h"
#include <kiss_backend.h>

namespace mir_fourier {
std::shared_ptr<const NativeFourierBackendFactory> make_native_kiss_backend(std::size_t maximum_samples) {
    return desktop_fourier::make_native_kiss_backend(maximum_samples);
}
}
