// SPDX-License-Identifier: ISC AND BSD-3-Clause
// Source filters.cq_to_chroma and scipy.signal.convolve direct same-mode closure.
#include "cq_convolution.h"
namespace mir_librosa_ports {
namespace {
std::optional<FeatureMatrix> mapping_window(const ChromaCqtConfig &c) {
    if (c.mapping_window)
        return c.mapping_window;
    if (!c.window.empty())
        return Matrix<double>{c.window};
    return {};
}
bool complex_dtype(FeatureDtype kind) {
    return kind == FeatureDtype::Complex64 || kind == FeatureDtype::Complex128;
}
bool wide_dtype(FeatureDtype kind) {
    return kind == FeatureDtype::Float64 || kind == FeatureDtype::Complex128;
}
FeatureDtype promote(FeatureDtype a, FeatureDtype b) {
    const bool wide = wide_dtype(a) || wide_dtype(b), complex = complex_dtype(a) || complex_dtype(b);
    if (complex)
        return wide ? FeatureDtype::Complex128 : FeatureDtype::Complex64;
    return wide ? FeatureDtype::Float64 : FeatureDtype::Float32;
}
FeatureDtype mapping_dtype(const ChromaCqtConfig &c) {
    if (c.mapping_window)
        return std::visit(
            [](const auto &x) {
                return detail::feature_dtype<typename std::decay_t<decltype(x)>::value_type::value_type>();
            },
            *c.mapping_window);
    return c.window.empty() ? FeatureDtype::Float32 : FeatureDtype::Float64;
}
template <class W>
auto mapping_at(const Matrix<float> &input, const Matrix<W> &weights, std::size_t row, std::size_t column) {
    using R = detail::FeatureProduct<float, W>;
    R sum{};
    const auto rows = input.size(), columns = detail::columns(input), height = weights.size(),
               width = detail::columns(weights);
    for (std::size_t r = height; r-- > 0;)
        for (std::size_t c = width; c-- > 0;) {
            const auto y = static_cast<std::int64_t>(row) + static_cast<std::int64_t>((height - 1) / 2) -
                           static_cast<std::int64_t>(r);
            const auto x = static_cast<std::int64_t>(column) + static_cast<std::int64_t>((width - 1) / 2) -
                           static_cast<std::int64_t>(c);
            if (y >= 0 && x >= 0 && static_cast<std::uint64_t>(y) < rows && static_cast<std::uint64_t>(x) < columns)
                sum += static_cast<R>(input[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)]) *
                       static_cast<R>(weights[r][c]);
        }
    return sum;
}
template <class W>
FeatureMatrix convolved_mapping(const Matrix<float> &input, const Matrix<W> &weights, const FourierService &fourier) {
    if (weights.empty() || !detail::columns(weights) || input.empty() || !detail::columns(input))
        throw WindowError("ValueError", "Source convolution requires nonempty inputs");
    if (detail::cq_fft_faster(input.size(), detail::columns(input), weights.size(), detail::columns(weights)))
        return detail::fft_mapping(input, weights, fourier);
    using R = detail::FeatureProduct<float, W>;
    auto out = detail::zeros<R>(input.size(), detail::columns(input));
    for (std::size_t r = 0; r < out.size(); ++r)
        for (std::size_t c = 0; c < out[r].size(); ++c)
            out[r][c] = mapping_at(input, weights, r, c);
    return out;
}
} // namespace
FeatureDtype stft_feature_dtype(FeatureDtype input, const ChromaStftConfig &c) {
    return promote(input, c.filter_dtype);
}
FeatureDtype cq_feature_dtype(FeatureDtype input, const ChromaCqtConfig &c) {
    return promote(input, mapping_dtype(c));
}
FeatureDtype cens_feature_dtype(FeatureDtype input, const CensConfig &c) {
    auto kind = cq_feature_dtype(input, c);
    if (c.win_len_smooth && (c.smoothing_window.complex_window || c.smoothing_window.complex_generator))
        return wide_dtype(kind) ? FeatureDtype::Complex128 : FeatureDtype::Complex64;
    return kind;
}
FeatureDtype tonal_feature_dtype(FeatureDtype input) {
    return complex_dtype(input) ? FeatureDtype::Complex128 : FeatureDtype::Float64;
}
FeatureMatrix cq_to_chroma(std::size_t inputs, const ChromaCqtConfig &c) {
    const auto base = detail::cq_to_chroma_base(inputs, c);
    const auto window = mapping_window(c);
    if (!window)
        return base;
    return std::visit([&](const auto &values) { return convolved_mapping(base, values, c.fourier); }, *window);
}
} // namespace mir_librosa_ports
