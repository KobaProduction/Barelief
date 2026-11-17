// SPDX-License-Identifier: BSD-3-Clause
// Source PFFFT rffti1_ps/rfftf1_ps/rfftb1_ps, reached real power2 closure.
#pragma once
#include "radix2.h"
#include "radix4.h"
#include <cmath>
#include <numbers>
#include <span>
#include <vector>
namespace desktop_fourier::pffft_detail {
inline std::vector<int> real_factors(int n) {
    std::vector<int> out;
    while (n % 4 == 0) {
        out.push_back(4);
        n /= 4;
    }
    if (n == 2)
        out.insert(out.begin(), 2);
    return out;
}
template <class T> void real_twiddle_group(std::span<T> wa, int ido, T argld) {
    int frequency = 0;
    for (int ii = 3; ii <= ido; ii += 2) {
        ++frequency;
        const T angle = T(frequency) * argld;
        wa[static_cast<std::size_t>(ii - 3)] = std::cos(angle);
        wa[static_cast<std::size_t>(ii - 2)] = std::sin(angle);
    }
}
template <class T> std::vector<T> real_twiddles(int n, std::span<const int> factors) {
    std::vector<T> out(static_cast<std::size_t>(n));
    const T argh = T((2 * std::numbers::pi) / n);
    int offset = 0, l1 = 1;
    for (std::size_t stage = 0; stage + 1 < factors.size(); ++stage) {
        const int ip = factors[stage], l2 = l1 * ip, ido = n / l2;
        int ld = 0;
        for (int j = 1; j < ip; ++j) {
            ld += l1;
            const T argld = T(ld) * argh;
            real_twiddle_group(std::span<T>(out).subspan(static_cast<std::size_t>(offset)), ido, argld);
            offset += ido;
        }
        l1 = l2;
    }
    return out;
}
template <class T> std::vector<Lane<T>> edge_twiddles(int n) {
    const int count = n / 8;
    std::vector<Lane<T>> out(static_cast<std::size_t>(3 * count / 2));
    for (int k = 0; k < count; ++k)
        for (int m = 0; m < 3; ++m) {
            const T angle = T(-2 * std::numbers::pi * (m + 1) * k / n);
            out[static_cast<std::size_t>(2 * ((k / 4) * 3 + m))].f[static_cast<std::size_t>(k % 4)] = std::cos(angle);
            out[static_cast<std::size_t>(2 * ((k / 4) * 3 + m) + 1)].f[static_cast<std::size_t>(k % 4)] =
                std::sin(angle);
        }
    return out;
}
template <class T>
void forward_pass(int radix, int ido, int groups, const Lane<T> *input, Lane<T> *output, const T *wa) {
    if (radix == 4)
        forward_radix4(ido, groups, input, output, wa, wa + ido, wa + 2 * ido);
    else
        forward_radix2(ido, groups, input, output, wa);
}
template <class T>
void inverse_pass(int radix, int ido, int groups, const Lane<T> *input, Lane<T> *output, const T *wa) {
    if (radix == 4)
        inverse_radix4(ido, groups, input, output, wa, wa + ido, wa + 2 * ido);
    else
        inverse_radix2(ido, groups, input, output, wa);
}
template <class T>
const Lane<T> *forward_passes(int n, const Lane<T> *input, Lane<T> *a, Lane<T> *b, std::span<const T> twiddle,
                              std::span<const int> factors) {
    auto *output = input == b ? a : b;
    int length = n, offset = n - 1;
    for (std::size_t stage = factors.size(); stage-- > 0;) {
        const int radix = factors[stage], groups = length / radix, ido = n / length;
        offset -= (radix - 1) * ido;
        forward_pass(radix, ido, groups, input, output, twiddle.data() + offset);
        length = groups;
        input = output;
        output = output == b ? a : b;
    }
    return input;
}
template <class T>
const Lane<T> *inverse_passes(int n, const Lane<T> *input, Lane<T> *a, Lane<T> *b, std::span<const T> twiddle,
                              std::span<const int> factors) {
    auto *output = input == b ? a : b;
    int groups = 1, offset = 0;
    for (int radix : factors) {
        const int length = radix * groups, ido = n / length;
        inverse_pass(radix, ido, groups, input, output, twiddle.data() + offset);
        groups = length;
        offset += (radix - 1) * ido;
        input = output;
        output = output == b ? a : b;
    }
    return input;
}
} // namespace desktop_fourier::pffft_detail
