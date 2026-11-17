// SPDX-License-Identifier: BSD-3-Clause
// NumPy2.5.4 loops_utils.h.src pairwise sum and npy_math_complex.c.src cdiv.
// Operation-local source closure for CENS window normalization; no NumPy link.
#pragma once
#include <algorithm>
#include <array>
#include <complex>
#include <span>
namespace mir_librosa_ports::detail {
template <class T> T window_pairwise_sum(std::span<const T> values);
template <class T, std::size_t N> T fold_window_lanes(std::array<T, N> sums) {
    for (std::size_t width = N; width > 1; width /= 2)
        for (std::size_t j = 0; j < width / 2; ++j)
            sums[j] = sums[j * 2] + sums[j * 2 + 1];
    return sums[0];
}
template <class T, std::size_t N> T window_sum_block(std::span<const T> values) {
    std::array<T, N> sums;
    std::copy_n(values.begin(), N, sums.begin());
    std::size_t k = N;
    for (; k + N <= values.size(); k += N)
        for (std::size_t j = 0; j < N; ++j)
            sums[j] += values[k + j];
    auto out = fold_window_lanes(sums);
    for (; k < values.size(); ++k)
        out += values[k];
    return out;
}
template <class T> T window_pairwise_sum(std::span<const T> values) {
    constexpr std::size_t unroll = requires(T x) { x.real(); } ? 4 : 8;
    if (values.size() < unroll) {
        T out = T(-0.);
        for (auto value : values)
            out += value;
        return out;
    }
    if (values.size() <= 16 * unroll)
        return window_sum_block<T, unroll>(values);
    auto middle = values.size() / 2;
    middle -= middle % unroll;
    return window_pairwise_sum(values.first(middle)) + window_pairwise_sum(values.subspan(middle));
}
template <class T> std::complex<T> window_complex_divide(std::complex<T> a, std::complex<T> b) {
    const auto ar = a.real(), ai = a.imag(), br = b.real(), bi = b.imag();
    const auto real_abs = std::abs(br), imag_abs = std::abs(bi);
    if (real_abs >= imag_abs) {
        if (real_abs == 0 && imag_abs == 0)
            return {ar / real_abs, ai / imag_abs};
        const T ratio = bi / br, scale = T(1) / (br + bi * ratio);
        return {(ar + ai * ratio) * scale, (ai - ar * ratio) * scale};
    }
    const T ratio = br / bi, scale = T(1) / (bi + br * ratio);
    return {(ar * ratio + ai) * scale, (ai * ratio - ar) * scale};
}
} // namespace mir_librosa_ports::detail
