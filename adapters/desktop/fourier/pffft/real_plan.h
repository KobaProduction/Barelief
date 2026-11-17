// SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later
// Prepared PFFFT real ordered power-of-two source profile.
#pragma once
#include "passes.h"
#include "order.h"
#include "split.h"
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace desktop_fourier::pffft_detail {
inline bool supported_size(std::size_t n) noexcept {
    return n >= 32 && !(n & (n - 1)) && n <= static_cast<std::size_t>(std::numeric_limits<int>::max());
}

inline int checked_size(std::size_t n) {
    if (!supported_size(n))
        throw std::invalid_argument("PFFFT requires a power-of-two real transform with N >= 32");
    return static_cast<int>(n);
}

template <class T> class RealPlan {
    int n_;
    std::vector<int> factors_;
    std::vector<T> twiddle_;
    std::vector<Lane<T>> edges_, input_, a_, b_;

    void load_forward(std::span<const T> input) noexcept {
        for (std::size_t k = 0; k < input.size(); ++k)
            input_[k / 4].f[k % 4] = input[k];
    }
    void load_inverse(std::span<const T> input) noexcept {
        input_[0].f[0] = input.front();
        input_[0].f[1] = input[input.size() - 2];
        for (std::size_t k = 2; k < input.size() - 2; ++k)
            input_[k / 4].f[k % 4] = input[k];
    }
    void unpack_forward(const Lane<T> *ordered, std::span<T> output) const noexcept {
        output[0] = scalar(ordered, 0);
        output[1] = T(0);
        output[n_] = scalar(ordered, 1);
        output[n_ + 1] = T(0);
        for (int k = 2; k < n_; ++k)
            output[k] = scalar(ordered, k);
    }

  public:
    explicit RealPlan(std::size_t n)
        : n_(checked_size(n)), factors_(real_factors(n_ / 4)), twiddle_(real_twiddles<T>(n_ / 4, factors_)),
          edges_(edge_twiddles<T>(n_)), input_(n / 4), a_(n / 4), b_(n / 4) {}

    static constexpr std::size_t factor_capacity = 32;

    static std::size_t payload_bytes(std::size_t n) noexcept {
        return (4 * n) * sizeof(T) + factor_capacity * sizeof(int);
    }

    std::size_t owned_bytes() const noexcept {
        return factors_.capacity() * sizeof(int) + twiddle_.capacity() * sizeof(T) +
               (edges_.capacity() + input_.capacity() + a_.capacity() + b_.capacity()) * sizeof(Lane<T>);
    }

    void forward(std::span<const T> input, std::span<T> output) noexcept {
        load_forward(input);
        const auto *stage = forward_passes<T>(n_ / 4, input_.data(), a_.data(), b_.data(), twiddle_, factors_);
        auto *split = stage == a_.data() ? b_.data() : a_.data();
        real_finalize(n_ / 8, stage, split, edges_.data());
        auto *ordered = split == a_.data() ? b_.data() : a_.data();
        forward_order(n_, split, ordered);
        unpack_forward(ordered, output);
    }

    void inverse(std::span<const T> input, std::span<T> output) noexcept {
        load_inverse(input);
        backward_order(n_, input_.data(), a_.data());
        real_preprocess(n_ / 8, a_.data(), b_.data(), edges_.data());
        const auto *stage = inverse_passes<T>(n_ / 4, b_.data(), a_.data(), b_.data(), twiddle_, factors_);
        const T factor = T(1) / T(n_);
        for (int k = 0; k < n_; ++k)
            output[k] = scalar(stage, k) * factor;
    }
};
} // namespace desktop_fourier::pffft_detail
