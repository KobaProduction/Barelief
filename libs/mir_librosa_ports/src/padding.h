// SPDX-License-Identifier: ISC
#pragma once
#include "array.h"
#include <dsp_kernels/temporal_window.h>
#include <numeric>
namespace mir_librosa_ports::detail {
template <class T> T stat_pad(std::span<const T> x, std::string_view mode) {
    if (mode == "maximum")
        return *std::max_element(x.begin(), x.end());
    if (mode == "minimum")
        return *std::min_element(x.begin(), x.end());
    if (mode == "median")
        return median(std::vector<T>(x.begin(), x.end()));
    T sum = 0;
    for (T v : x)
        sum += v;
    return sum / static_cast<T>(x.size());
}
inline std::size_t wrapped_index(std::int64_t index, std::int64_t size) {
    auto k = index % size;
    if (k < 0)
        k += size;
    return static_cast<std::size_t>(k);
}
template <class T> T ramp_pad(std::span<const T> x, std::int64_t index, std::size_t width) {
    const auto n = static_cast<std::int64_t>(x.size());
    const auto distance = index < 0 ? -index : index - n + 1;
    return (index < 0 ? x.front() : x.back()) *
           static_cast<T>(1. - static_cast<double>(distance) / static_cast<double>(width));
}
template <class T> T extended_pad(std::span<const T> x, std::int64_t index, std::string_view mode, std::size_t width) {
    const auto n = static_cast<std::int64_t>(x.size());
    if (mode == "wrap")
        return x[wrapped_index(index, n)];
    if (mode == "reflect" || mode == "symmetric")
        return dsp_kernels::boundary_sample(x, index,
                                            mode == "symmetric" ? dsp_kernels::TemporalPadding::Symmetric
                                                                : dsp_kernels::TemporalPadding::Reflect);
    if (mode == "linear_ramp")
        return ramp_pad(x, index, width);
    if (mode == "mean" || mode == "median" || mode == "maximum" || mode == "minimum")
        return stat_pad(x, mode);
    throw ParameterError("Unsupported numpy padding mode");
}
template <class T> T padded(std::span<const T> x, std::int64_t index, std::string_view mode, std::size_t width) {
    if (mode == "constant" || (index >= 0 && static_cast<std::size_t>(index) < x.size()))
        return dsp_kernels::boundary_sample(x, index, dsp_kernels::TemporalPadding::Constant);
    if (x.empty())
        throw ParameterError("Cannot extend an empty source axis with this pad mode");
    if (mode == "edge")
        return dsp_kernels::boundary_sample(x, index, dsp_kernels::TemporalPadding::Edge);
    return extended_pad(x, index, mode, width);
}
} // namespace mir_librosa_ports::detail
