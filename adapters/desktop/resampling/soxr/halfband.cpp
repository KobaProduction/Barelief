// SPDX-License-Identifier: LGPL-2.1-or-later
// Adapted from libsoxr half-fir.h into a typed, owning C++ decimation stage.
#include "internal.h"
#include <array>
#include <type_traits>
namespace desktop_resampling::soxr_detail {
namespace {
template <class T> T sample(std::span<const T> x, std::int64_t index) {
    return index < 0 || static_cast<std::uint64_t>(index) >= x.size() ? T(0) : x[static_cast<std::size_t>(index)];
}
float half_simd32(std::span<const float> x, std::size_t center, std::span<const double> coefficients) {
    std::array<float, 4> lanes{sample(x, static_cast<std::int64_t>(center)) * .5F, 0, 0, 0};
    for (std::size_t j = 0; j < coefficients.size(); ++j) {
        const auto offset = static_cast<std::int64_t>(2 * j + 1), position = static_cast<std::int64_t>(center);
        lanes[j % 4] +=
            (sample(x, position - offset) + sample(x, position + offset)) * static_cast<float>(coefficients[j]);
    }
    return (lanes[0] + lanes[2]) + (lanes[1] + lanes[3]);
}
template <class T> T half_sample(std::span<const T> x, std::size_t center, std::span<const double> coefficients) {
    if constexpr (std::is_same_v<T, float>)
        return half_simd32(x, center, coefficients);
    T sum = sample(x, static_cast<std::int64_t>(center)) * T(.5);
    for (std::size_t j = 0; j < coefficients.size(); ++j) {
        const auto offset = static_cast<std::int64_t>(2 * j + 1), position = static_cast<std::int64_t>(center);
        sum += (sample(x, position - offset) + sample(x, position + offset)) * static_cast<T>(coefficients[j]);
    }
    return sum;
}
} // namespace
template <class T>
void halfband(std::span<const T> input, std::span<const double> coefficients, std::span<T> result) noexcept {
    // Caller prepares and preserves the source stage's flush tail for the DFT.
    for (std::size_t n = 0; n < result.size(); ++n)
        result[n] = half_sample(input, 2 * n, coefficients);
}
template void halfband(std::span<const float>, std::span<const double>, std::span<float>) noexcept;
template void halfband(std::span<const double>, std::span<const double>, std::span<double>) noexcept;
} // namespace desktop_resampling::soxr_detail
