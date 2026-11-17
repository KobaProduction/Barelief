// SPDX-License-Identifier: BSD-3-Clause
// Source PFFFT radf2_ps/radb2_ps decomposed into row/interior/edge steps.
#pragma once
#include "lane.h"
namespace desktop_fourier::pffft_detail {
template <class T>
void forward_two_middle(const Lane<T> *cc, Lane<T> *ch, const T *wa, int i, int k, int ido, int stride) {
    const auto second = rotated(cc + i - 1 + k + stride, wa + i - 2, true);
    const auto br = cc[i - 1 + k], bi = cc[i + k];
    ch[i + 2 * k] = add(bi, second.imag);
    ch[2 * (k + ido) - i] = subtract(second.imag, bi);
    ch[i - 1 + 2 * k] = add(br, second.real);
    ch[2 * (k + ido) - i - 1] = subtract(br, second.real);
}
template <class T> bool forward_two_interiors(int ido, int stride, const Lane<T> *cc, Lane<T> *ch, const T *wa) {
    if (ido < 2)
        return false;
    if (ido != 2)
        for (int k = 0; k < stride; k += ido)
            for (int i = 2; i < ido; i += 2)
                forward_two_middle(cc, ch, wa, i, k, ido, stride);
    return ido % 2 == 0;
}
template <class T> void forward_radix2(int ido, int groups, const Lane<T> *cc, Lane<T> *ch, const T *wa) {
    const int stride = groups * ido;
    for (int k = 0; k < stride; k += ido) {
        ch[2 * k] = add(cc[k], cc[k + stride]);
        ch[2 * (k + ido) - 1] = subtract(cc[k], cc[k + stride]);
    }
    if (!forward_two_interiors(ido, stride, cc, ch, wa))
        return;
    for (int k = 0; k < stride; k += ido) {
        ch[2 * k + ido] = scaled(T(-1), cc[ido - 1 + k + stride]);
        ch[2 * k + ido - 1] = cc[k + ido - 1];
    }
}
template <class T>
void inverse_two_middle(const Lane<T> *cc, Lane<T> *ch, const T *wa, int i, int k, int ido, int stride) {
    const auto a = cc[i - 1 + 2 * k], b = cc[2 * (k + ido) - i - 1], c = cc[i + 2 * k], d = cc[2 * (k + ido) - i];
    ch[i - 1 + k] = add(a, b);
    ch[i + k] = subtract(c, d);
    const auto value =
        product(ComplexLane<T>{subtract(a, b), add(c, d)}, ComplexLane<T>{broadcast(wa[i - 2]), broadcast(wa[i - 1])});
    ch[i - 1 + k + stride] = value.real;
    ch[i + k + stride] = value.imag;
}
template <class T> bool inverse_two_interiors(int ido, int stride, const Lane<T> *cc, Lane<T> *ch, const T *wa) {
    if (ido < 2)
        return false;
    if (ido != 2)
        for (int k = 0; k < stride; k += ido)
            for (int i = 2; i < ido; i += 2)
                inverse_two_middle(cc, ch, wa, i, k, ido, stride);
    return ido % 2 == 0;
}
template <class T> void inverse_radix2(int ido, int groups, const Lane<T> *cc, Lane<T> *ch, const T *wa) {
    const int stride = groups * ido;
    for (int k = 0; k < stride; k += ido) {
        ch[k] = add(cc[2 * k], cc[2 * (k + ido) - 1]);
        ch[k + stride] = subtract(cc[2 * k], cc[2 * (k + ido) - 1]);
    }
    if (!inverse_two_interiors(ido, stride, cc, ch, wa))
        return;
    for (int k = 0; k < stride; k += ido) {
        ch[k + ido - 1] = add(cc[2 * k + ido - 1], cc[2 * k + ido - 1]);
        ch[k + ido - 1 + stride] = scaled(T(-2), cc[2 * k + ido]);
    }
}
} // namespace desktop_fourier::pffft_detail
