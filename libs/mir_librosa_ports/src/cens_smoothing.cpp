// SPDX-License-Identifier: ISC AND BSD-3-Clause
// SciPy1.18.1 ndimage._complex_via_real_components: each real convolution
// rounds to the input component dtype before complex additions/subtractions.
#include "feature_internal.h"
#include <dsp_kernels/convolution.h>
#include "numpy_window.h"
namespace mir_librosa_ports::detail {
namespace {
template <class T, class V> void normalize_window(std::vector<V> &weights) {
    std::vector<T> typed(weights.begin(), weights.end());
    const auto sum = window_pairwise_sum<T>(typed);
    for (std::size_t k = 0; k < weights.size(); ++k) {
        if constexpr (FeatureScalar<T>::complex)
            weights[k] = window_complex_divide(typed[k], sum);
        else
            weights[k] = typed[k] / sum;
    }
}
template <class V> void window_precision(std::vector<V> &weights, const Window &w) {
    if (w.integer_coefficients)
        throw WindowError("UFuncTypeError", "Cannot divide source integer window in-place");
    if constexpr (FeatureScalar<V>::complex) {
        if (w.coefficients_float32)
            normalize_window<std::complex<float>>(weights);
        else
            normalize_window<std::complex<double>>(weights);
    } else {
        if (w.coefficients_float32)
            normalize_window<float>(weights);
        else
            normalize_window<double>(weights);
    }
}
template <class T> std::vector<double> component(std::span<const T> values, bool imaginary) {
    std::vector<double> result;
    result.reserve(values.size());
    for (auto value : values) {
        if constexpr (FeatureScalar<T>::complex)
            result.push_back(imaginary ? value.imag() : value.real());
        else
            result.push_back(imaginary ? 0 : static_cast<double>(value));
    }
    return result;
}
template <class R, class T>
void convolve_component(std::span<const T> row, std::span<const double> weights, std::span<R> out) {
    const auto origin = weights.size() / 2;
    for (std::size_t n = 0; n < out.size(); ++n)
        out[n] = static_cast<R>(
            dsp_kernels::zero_padded_convolution_sample<double>(row, weights, static_cast<std::ptrdiff_t>(n + origin)));
}
template <class R, class T> std::vector<R> convolve_component(std::span<const T> row, std::span<const double> weights) {
    std::vector<R> out(row.size());
    convolve_component(row, weights, std::span<R>(out));
    return out;
}
template <class T, class W> auto complex_row(const std::vector<T> &row, const std::vector<W> &weights) {
    using R = FeatureReal<T>;
    const auto real = component<T>(row, false), imag = component<T>(row, true);
    const auto wr = component<W>(weights, false), wi = component<W>(weights, true);
    const auto rr = convolve_component<R, double>(real, wr), ii = convolve_component<R, double>(imag, wi);
    const auto ri = convolve_component<R, double>(real, wi), ir = convolve_component<R, double>(imag, wr);
    std::vector<std::complex<R>> out(row.size());
    for (std::size_t n = 0; n < out.size(); ++n)
        out[n] = {static_cast<R>(rr[n] - ii[n]), static_cast<R>(ri[n] + ir[n])};
    return out;
}
template <class T, class W> FeatureMatrix smooth(const Matrix<T> &x, const std::vector<W> &weights) {
    if constexpr (FeatureScalar<T>::complex || FeatureScalar<W>::complex) {
        Matrix<std::complex<FeatureReal<T>>> out;
        out.reserve(x.size());
        for (const auto &row : x)
            out.push_back(complex_row(row, weights));
        return out;
    } else {
        auto out = x;
        for (std::size_t k = 0; k < x.size(); ++k)
            convolve_component(std::span<const T>(x[k]), std::span<const double>(weights), std::span<T>(out[k]));
        return out;
    }
}
template <class W> FeatureMatrix with_window(const FeatureMatrix &x, std::vector<W> weights, const Window &w) {
    window_precision(weights, w);
    return std::visit([&](const auto &values) { return smooth(values, weights); }, x);
}
} // namespace
FeatureMatrix cens_smoothing(const FeatureMatrix &x, const CensConfig &config) {
    if (!config.win_len_smooth)
        return x;
    auto w = config.smoothing_window;
    w.fourier = config.fourier;
    const auto length = *config.win_len_smooth + 2;
    if (w.complex_window || w.complex_generator)
        return with_window(x, get_complex_window(w, length, false), w);
    return with_window(x, get_window(w, length, false), w);
}
} // namespace mir_librosa_ports::detail
