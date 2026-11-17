// SPDX-License-Identifier: ISC
#pragma once
#include <mir_librosa_ports/native.h>
#include <limits>
#include <stdexcept>
namespace mir_librosa_ports::detail {
inline const mir_fourier::NativeFourierService &service(const FourierService &provider) {
    if (!provider)
        throw std::invalid_argument("Native Fourier service must be explicitly injected by the composition root");
    return *provider;
}
std::size_t next_fast_len(std::size_t size, bool real = true);
} // namespace mir_librosa_ports::detail
