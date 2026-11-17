// SPDX-License-Identifier: BSD-3-Clause
// Source PFFFT real zreorder/reversed_copy/unreversed_copy with typed lanes.
#pragma once
#include "lane.h"
namespace desktop_fourier::pffft_detail {
template <class T> void reversed_copy(int count, const Lane<T> *in, int stride, Lane<T> *out) {
    Lane<T> g0, g1;
    interleave(in[0], in[1], g0, g1);
    *--out = swap_halves(g0, g1);
    for (int k = 1; k < count; ++k) {
        in += stride;
        Lane<T> h0, h1;
        interleave(in[0], in[1], h0, h1);
        *--out = swap_halves(g1, h0);
        *--out = swap_halves(h0, h1);
        g1 = h1;
    }
    *--out = swap_halves(g1, g0);
}
template <class T> void unreversed_copy(int count, const Lane<T> *in, Lane<T> *out, int stride) {
    const auto g0 = *in++;
    auto g1 = g0;
    for (int k = 1; k < count; ++k) {
        auto h0 = *in++;
        const auto h1 = *in++;
        g1 = swap_halves(g1, h0);
        h0 = swap_halves(h0, h1);
        uninterleave(h0, g1, out[0], out[1]);
        out += stride;
        g1 = h1;
    }
    auto h0 = *in++;
    g1 = swap_halves(g1, h0);
    h0 = swap_halves(h0, g0);
    uninterleave(h0, g1, out[0], out[1]);
}
template <class T> void forward_order(int n, const Lane<T> *input, Lane<T> *output) {
    const int groups = n / 32;
    for (int k = 0; k < groups; ++k) {
        interleave(input[k * 8], input[k * 8 + 1], output[2 * k], output[2 * k + 1]);
        interleave(input[k * 8 + 4], input[k * 8 + 5], output[2 * (2 * groups + k)], output[2 * (2 * groups + k) + 1]);
    }
    reversed_copy(groups, input + 2, 8, output + n / 8);
    reversed_copy(groups, input + 6, 8, output + n / 4);
}
template <class T> void backward_order(int n, const Lane<T> *input, Lane<T> *output) {
    const int groups = n / 32;
    for (int k = 0; k < groups; ++k) {
        uninterleave(input[2 * k], input[2 * k + 1], output[k * 8], output[k * 8 + 1]);
        uninterleave(input[2 * (2 * groups + k)], input[2 * (2 * groups + k) + 1], output[k * 8 + 4],
                     output[k * 8 + 5]);
    }
    unreversed_copy(groups, input + n / 16, output + n / 4 - 6, -8);
    unreversed_copy(groups, input + 3 * n / 16, output + n / 4 - 2, -8);
}
} // namespace desktop_fourier::pffft_detail
