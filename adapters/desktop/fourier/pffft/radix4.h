// SPDX-License-Identifier: BSD-3-Clause
// Source PFFFT radf4_ps/radb4_ps: no reassociation or precision promotion.
#pragma once
#include "lane.h"
namespace desktop_fourier::pffft_detail {
template <class T> void forward_four_first(int ido, int stride, const Lane<T> *cc, Lane<T> *ch) {
    const auto a0 = cc[0], a1 = cc[stride], a2 = cc[2 * stride], a3 = cc[3 * stride];
    const auto tr1 = add(a1, a3), tr2 = add(a0, a2);
    ch[2 * ido - 1] = subtract(a0, a2);
    ch[2 * ido] = subtract(a3, a1);
    ch[0] = add(tr1, tr2);
    ch[4 * ido - 1] = subtract(tr2, tr1);
}
template <class T> struct ForwardFourTerms {
    Lane<T> tr1, tr2, tr3, tr4, ti1, ti2, ti3, ti4;
};
template <class T> ForwardFourTerms<T> forward_four_terms(const Lane<T> *pc, const std::array<ComplexLane<T>, 3> &x) {
    return {add(x[0].real, x[2].real),      add(pc[0], x[1].real),         subtract(pc[0], x[1].real),
            subtract(x[2].real, x[0].real), add(x[0].imag, x[2].imag),     add(pc[1], x[1].imag),
            subtract(pc[1], x[1].imag),     subtract(x[0].imag, x[2].imag)};
}
template <class T> void forward_four_store(const ForwardFourTerms<T> &x, Lane<T> *ch, int i, int ido) {
    const int ic = ido - i;
    ch[i - 1] = add(x.tr1, x.tr2);
    ch[ic - 1 + 3 * ido] = subtract(x.tr2, x.tr1);
    ch[i - 1 + 2 * ido] = add(x.ti4, x.tr3);
    ch[ic - 1 + ido] = subtract(x.tr3, x.ti4);
    ch[i] = add(x.ti1, x.ti2);
    ch[ic + 3 * ido] = subtract(x.ti1, x.ti2);
    ch[i + 2 * ido] = add(x.tr4, x.ti3);
    ch[ic + ido] = subtract(x.tr4, x.ti3);
}
template <class T>
void forward_four_middle(const Lane<T> *cc, Lane<T> *ch, const std::array<const T *, 3> &wa, int i, int ido,
                         int stride) {
    const std::array<ComplexLane<T>, 3> x{rotated(cc + stride, wa[0] + i - 2, true),
                                          rotated(cc + 2 * stride, wa[1] + i - 2, true),
                                          rotated(cc + 3 * stride, wa[2] + i - 2, true)};
    forward_four_store(forward_four_terms(cc, x), ch, i, ido);
}
template <class T> void forward_four_edge(int ido, int stride, const Lane<T> *cc, Lane<T> *ch) {
    const auto a = cc[ido - 1 + stride], b = cc[ido - 1 + 3 * stride], c = cc[ido - 1], d = cc[ido - 1 + 2 * stride];
    const auto ti1 = scaled(T(-.7071067811865475), add(a, b)), tr1 = scaled(T(-.7071067811865475), subtract(b, a));
    ch[ido - 1] = add(tr1, c);
    ch[ido - 1 + 2 * ido] = subtract(c, tr1);
    ch[ido] = subtract(ti1, d);
    ch[3 * ido] = add(ti1, d);
}
template <class T>
bool forward_four_interiors(int ido, int stride, const Lane<T> *cc, Lane<T> *ch, const std::array<const T *, 3> &wa) {
    if (ido < 2)
        return false;
    if (ido != 2)
        for (int k = 0; k < stride; k += ido)
            for (int i = 2; i < ido; i += 2)
                forward_four_middle(cc + k + i - 1, ch + 4 * k, wa, i, ido, stride);
    return ido % 2 == 0;
}
template <class T>
void forward_radix4(int ido, int groups, const Lane<T> *cc, Lane<T> *ch, const T *w1, const T *w2, const T *w3) {
    const int stride = groups * ido;
    for (int k = 0; k < stride; k += ido)
        forward_four_first(ido, stride, cc + k, ch + 4 * k);
    if (!forward_four_interiors(ido, stride, cc, ch, {w1, w2, w3}))
        return;
    for (int k = 0; k < stride; k += ido)
        forward_four_edge(ido, stride, cc + k, ch + 4 * k);
}
template <class T> void inverse_four_first(int ido, int stride, const Lane<T> *cc, Lane<T> *ch) {
    const auto a = cc[0], b = cc[4 * ido - 1], c = cc[2 * ido], d = cc[2 * ido - 1];
    const auto tr3 = scaled(T(2), d), tr2 = add(a, b), tr1 = subtract(a, b), tr4 = scaled(T(2), c);
    ch[0] = add(tr2, tr3);
    ch[2 * stride] = subtract(tr2, tr3);
    ch[stride] = subtract(tr1, tr4);
    ch[3 * stride] = add(tr1, tr4);
}
template <class T> std::array<ComplexLane<T>, 4> inverse_four_terms(const Lane<T> *cc, int i, int ido) {
    const auto tr1 = subtract(cc[i - 1], cc[4 * ido - i - 1]), tr2 = add(cc[i - 1], cc[4 * ido - i - 1]);
    const auto ti4 = subtract(cc[2 * ido + i - 1], cc[2 * ido - i - 1]),
               tr3 = add(cc[2 * ido + i - 1], cc[2 * ido - i - 1]);
    const auto ti3 = subtract(cc[2 * ido + i], cc[2 * ido - i]), tr4 = add(cc[2 * ido + i], cc[2 * ido - i]);
    const auto ti1 = add(cc[i], cc[4 * ido - i]), ti2 = subtract(cc[i], cc[4 * ido - i]);
    return {ComplexLane<T>{add(tr2, tr3), add(ti2, ti3)}, ComplexLane<T>{subtract(tr1, tr4), add(ti1, ti4)},
            ComplexLane<T>{subtract(tr2, tr3), subtract(ti2, ti3)}, ComplexLane<T>{add(tr1, tr4), subtract(ti1, ti4)}};
}
template <class T>
void inverse_four_middle(const Lane<T> *cc, Lane<T> *ch, const std::array<const T *, 3> &wa, int i, int ido,
                         int stride) {
    auto x = inverse_four_terms(cc, i, ido);
    ch[0] = x[0].real;
    ch[1] = x[0].imag;
    for (int j = 1; j < 4; ++j) {
        const auto value = product(x[j], ComplexLane<T>{broadcast(wa[j - 1][i - 2]), broadcast(wa[j - 1][i - 1])});
        ch[j * stride] = value.real;
        ch[j * stride + 1] = value.imag;
    }
}
template <class T> void inverse_four_edge(int ido, int stride, const Lane<T> *cc, Lane<T> *ch) {
    const auto c = cc[ido - 1], d = cc[3 * ido - 1], a = cc[ido], b = cc[3 * ido];
    const auto tr1 = subtract(c, d), tr2 = add(c, d), ti1 = add(b, a), ti2 = subtract(b, a);
    ch[ido - 1] = add(tr2, tr2);
    ch[ido - 1 + stride] = scaled(T(-1.414213562373095), subtract(ti1, tr1));
    ch[ido - 1 + 2 * stride] = add(ti2, ti2);
    ch[ido - 1 + 3 * stride] = scaled(T(-1.414213562373095), add(ti1, tr1));
}
template <class T>
bool inverse_four_interiors(int ido, int stride, const Lane<T> *cc, Lane<T> *ch, const std::array<const T *, 3> &wa) {
    if (ido < 2)
        return false;
    if (ido != 2)
        for (int k = 0; k < stride; k += ido)
            for (int i = 2; i < ido; i += 2)
                inverse_four_middle(cc + 4 * k, ch + k + i - 1, wa, i, ido, stride);
    return ido % 2 == 0;
}
template <class T>
void inverse_radix4(int ido, int groups, const Lane<T> *cc, Lane<T> *ch, const T *w1, const T *w2, const T *w3) {
    const int stride = groups * ido;
    for (int k = 0; k < stride; k += ido)
        inverse_four_first(ido, stride, cc + 4 * k, ch + k);
    if (!inverse_four_interiors(ido, stride, cc, ch, {w1, w2, w3}))
        return;
    for (int k = 0; k < stride; k += ido)
        inverse_four_edge(ido, stride, cc + 4 * k, ch + k);
}
} // namespace desktop_fourier::pffft_detail
