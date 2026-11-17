// SPDX-License-Identifier: ISC
#include "fft.h"
namespace mir_librosa_ports::detail {
namespace {
bool supported(std::size_t n, bool real) {
    for (auto factor : {2U, 3U, 5U})
        while (n > 1 && n % factor == 0)
            n /= factor;
    if (!real)
        for (auto factor : {7U, 11U})
            while (n > 1 && n % factor == 0)
                n /= factor;
    return n == 1;
}
} // namespace
std::size_t next_fast_len(std::size_t size, bool real) {
    if (!size)
        return 0;
    while (!supported(size, real)) {
        if (size == std::numeric_limits<std::size_t>::max())
            throw std::length_error("FFT padding geometry overflow");
        ++size;
    }
    return size;
}
} // namespace mir_librosa_ports::detail
