// SPDX-License-Identifier: BSD-3-Clause
// Source PFFFT real_finalize/real_preprocess, four-lane split/merge stages.
#pragma once
#include "lane.h"
#include <numbers>
namespace desktop_fourier::pffft_detail {
template <class T> void transpose_complex(std::array<ComplexLane<T>, 4> &values) {
    transpose(values[0].real, values[1].real, values[2].real, values[3].real);
    transpose(values[0].imag, values[1].imag, values[2].imag, values[3].imag);
}
template <class T> void rotate_complex(std::array<ComplexLane<T>, 4> &values, const Lane<T> *e, bool conjugate) {
    for (std::size_t j = 1; j < 4; ++j)
        values[j] = product(values[j], ComplexLane<T>{e[2 * (j - 1)], e[2 * (j - 1) + 1]}, conjugate);
}
template <class T>
void store_complex(const std::array<ComplexLane<T>, 4> &values, Lane<T> *out, std::size_t first = 0) {
    for (std::size_t j = first; j < 4; ++j) {
        *out++ = values[j].real;
        *out++ = values[j].imag;
    }
}
template <class T> std::array<ComplexLane<T>, 4> finalized_values(const std::array<ComplexLane<T>, 4> &x) {
    const auto sr0 = add(x[0].real, x[2].real), dr0 = subtract(x[0].real, x[2].real);
    const auto sr1 = add(x[1].real, x[3].real), dr1 = subtract(x[3].real, x[1].real);
    const auto si0 = add(x[0].imag, x[2].imag), di0 = subtract(x[0].imag, x[2].imag);
    const auto si1 = add(x[1].imag, x[3].imag), di1 = subtract(x[3].imag, x[1].imag);
    return {ComplexLane<T>{add(sr0, sr1), add(si0, si1)}, ComplexLane<T>{add(dr0, di1), subtract(dr1, di0)},
            ComplexLane<T>{subtract(dr0, di1), add(dr1, di0)}, ComplexLane<T>{subtract(sr0, sr1), subtract(si1, si0)}};
}
template <class T>
void finalize_block(const Lane<T> &real0, const Lane<T> &imag0, const Lane<T> *in, const Lane<T> *e, Lane<T> *out) {
    std::array<ComplexLane<T>, 4> values{ComplexLane<T>{real0, imag0}, ComplexLane<T>{in[0], in[1]},
                                         ComplexLane<T>{in[2], in[3]}, ComplexLane<T>{in[4], in[5]}};
    transpose_complex(values);
    rotate_complex(values, e, false);
    store_complex(finalized_values(values), out);
}
template <class T> void finalize_endpoints(Lane<T> cr, Lane<T> ci, Lane<T> *out) {
    const T s = T(std::numbers::sqrt2 / 2);
    out[0].f[0] = (cr.f[0] + cr.f[2]) + (cr.f[1] + cr.f[3]);
    out[1].f[0] = (cr.f[0] + cr.f[2]) - (cr.f[1] + cr.f[3]);
    out[4].f[0] = cr.f[0] - cr.f[2];
    out[5].f[0] = cr.f[3] - cr.f[1];
    out[2].f[0] = ci.f[0] + s * (ci.f[1] - ci.f[3]);
    out[3].f[0] = -ci.f[2] - s * (ci.f[1] + ci.f[3]);
    out[6].f[0] = ci.f[0] - s * (ci.f[1] - ci.f[3]);
    out[7].f[0] = ci.f[2] - s * (ci.f[1] + ci.f[3]);
}
template <class T> void real_finalize(int count, const Lane<T> *input, Lane<T> *out, const Lane<T> *e) {
    const auto cr = input[0], ci = input[count * 2 - 1];
    auto save = input[7];
    const Lane<T> zero{};
    finalize_block(zero, zero, input + 1, e, out);
    finalize_endpoints(cr, ci, out);
    for (int k = 1; k < count / 4; ++k) {
        const auto next = input[8 * k + 7];
        finalize_block(save, input[8 * k], input + 8 * k + 1, e + k * 6, out + k * 8);
        save = next;
    }
}
template <class T> std::array<ComplexLane<T>, 4> preprocessed_values(const std::array<ComplexLane<T>, 4> &x) {
    const auto sr0 = add(x[0].real, x[3].real), dr0 = subtract(x[0].real, x[3].real);
    const auto sr1 = add(x[1].real, x[2].real), dr1 = subtract(x[1].real, x[2].real);
    const auto si0 = add(x[0].imag, x[3].imag), di0 = subtract(x[0].imag, x[3].imag);
    const auto si1 = add(x[1].imag, x[2].imag), di1 = subtract(x[1].imag, x[2].imag);
    return {ComplexLane<T>{add(sr0, sr1), subtract(di0, di1)}, ComplexLane<T>{subtract(dr0, si1), subtract(si0, dr1)},
            ComplexLane<T>{subtract(sr0, sr1), add(di0, di1)}, ComplexLane<T>{add(dr0, si1), add(si0, dr1)}};
}
template <class T> void preprocess_block(const Lane<T> *in, const Lane<T> *e, Lane<T> *out, bool first) {
    const std::array<ComplexLane<T>, 4> values{ComplexLane<T>{in[0], in[1]}, ComplexLane<T>{in[2], in[3]},
                                               ComplexLane<T>{in[4], in[5]}, ComplexLane<T>{in[6], in[7]}};
    auto merged = preprocessed_values(values);
    rotate_complex(merged, e, true);
    transpose_complex(merged);
    store_complex(merged, out, first ? 1 : 0);
}
template <class T> void preprocess_endpoints(Lane<T> xr, Lane<T> xi, Lane<T> *out, int count) {
    const T s = T(std::numbers::sqrt2);
    out[0].f[0] = (xr.f[0] + xi.f[0]) + 2 * xr.f[2];
    out[0].f[1] = (xr.f[0] - xi.f[0]) - 2 * xi.f[2];
    out[0].f[2] = (xr.f[0] + xi.f[0]) - 2 * xr.f[2];
    out[0].f[3] = (xr.f[0] - xi.f[0]) + 2 * xi.f[2];
    out[2 * count - 1].f[0] = 2 * (xr.f[1] + xr.f[3]);
    out[2 * count - 1].f[1] = s * (xr.f[1] - xr.f[3]) - s * (xi.f[1] + xi.f[3]);
    out[2 * count - 1].f[2] = 2 * (xi.f[3] - xi.f[1]);
    out[2 * count - 1].f[3] = -s * (xr.f[1] - xr.f[3]) - s * (xi.f[1] + xi.f[3]);
}
template <class T> void real_preprocess(int count, const Lane<T> *in, Lane<T> *out, const Lane<T> *e) {
    Lane<T> xr, xi;
    for (std::size_t k = 0; k < 4; ++k) {
        xr.f[k] = scalar(in, 8 * k);
        xi.f[k] = scalar(in, 8 * k + 4);
    }
    preprocess_block(in, e, out + 1, true);
    for (int k = 1; k < count / 4; ++k)
        preprocess_block(in + 8 * k, e + k * 6, out - 1 + k * 8, false);
    preprocess_endpoints(xr, xi, out, count);
}
} // namespace desktop_fourier::pffft_detail
