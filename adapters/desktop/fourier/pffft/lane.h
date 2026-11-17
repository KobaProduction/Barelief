// SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later
// Typed arithmetic/permutation adaptation of pinned PFFFT SSE32/AVX64 macros.
// Four independent IEEE lanes preserve source operation order without ISA flags.
#pragma once
#include <array>
#include <cstddef>
namespace desktop_fourier::pffft_detail {
template <class T> struct Lane {
    std::array<T, 4> f{};
};
template <class T> Lane<T> add(Lane<T> a, Lane<T> b) {
    Lane<T> out;
    for (std::size_t k = 0; k < 4; ++k)
        out.f[k] = a.f[k] + b.f[k];
    return out;
}
template <class T> Lane<T> subtract(Lane<T> a, Lane<T> b) {
    Lane<T> out;
    for (std::size_t k = 0; k < 4; ++k)
        out.f[k] = a.f[k] - b.f[k];
    return out;
}
template <class T> Lane<T> multiply(Lane<T> a, Lane<T> b) {
    Lane<T> out;
    for (std::size_t k = 0; k < 4; ++k)
        out.f[k] = a.f[k] * b.f[k];
    return out;
}
template <class T> Lane<T> broadcast(T value) {
    return {{value, value, value, value}};
}
template <class T> Lane<T> scaled(T value, Lane<T> lanes) {
    return multiply(broadcast(value), lanes);
}
template <class T> struct ComplexLane {
    Lane<T> real, imag;
};
template <class T> ComplexLane<T> product(ComplexLane<T> a, ComplexLane<T> b, bool conjugate = false) {
    const auto temporary = multiply(a.real, b.imag);
    a.real = multiply(a.real, b.real);
    a.real = conjugate ? add(a.real, multiply(a.imag, b.imag)) : subtract(a.real, multiply(a.imag, b.imag));
    a.imag = multiply(a.imag, b.real);
    a.imag = conjugate ? subtract(a.imag, temporary) : add(a.imag, temporary);
    return a;
}
template <class T> ComplexLane<T> rotated(const Lane<T> *input, const T *twiddle, bool conjugate) {
    return product(ComplexLane<T>{input[0], input[1]}, ComplexLane<T>{broadcast(twiddle[0]), broadcast(twiddle[1])},
                   conjugate);
}
template <class T> void interleave(Lane<T> a, Lane<T> b, Lane<T> &low, Lane<T> &high) {
    low = {{a.f[0], b.f[0], a.f[1], b.f[1]}};
    high = {{a.f[2], b.f[2], a.f[3], b.f[3]}};
}
template <class T> void uninterleave(Lane<T> a, Lane<T> b, Lane<T> &real, Lane<T> &imag) {
    real = {{a.f[0], a.f[2], b.f[0], b.f[2]}};
    imag = {{a.f[1], a.f[3], b.f[1], b.f[3]}};
}
template <class T> Lane<T> swap_halves(Lane<T> a, Lane<T> b) {
    return {{b.f[0], b.f[1], a.f[2], a.f[3]}};
}
template <class T> void transpose(Lane<T> &a, Lane<T> &b, Lane<T> &c, Lane<T> &d) {
    const std::array<Lane<T>, 4> in{a, b, c, d};
    std::array<Lane<T>, 4> out;
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t k = 0; k < 4; ++k)
            out[r].f[k] = in[k].f[r];
    a = out[0];
    b = out[1];
    c = out[2];
    d = out[3];
}
template <class T> T scalar(const Lane<T> *input, std::size_t index) {
    return input[index / 4].f[index % 4];
}
} // namespace desktop_fourier::pffft_detail
