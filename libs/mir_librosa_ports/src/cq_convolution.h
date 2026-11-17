// SPDX-License-Identifier: BSD-3-Clause
// SciPy1.18.1 signal._signaltools same-mode FFT convolution composition.
#pragma once
#include "feature_internal.h"
#include "fft.h"
namespace mir_librosa_ports::detail {
bool cq_fft_faster(std::size_t, std::size_t, std::size_t, std::size_t);
struct CqConvolution {
    std::size_t height, width;
    bool rows;
    FourierService fourier;
};
template <class T> Matrix<T> transpose_mapping(const Matrix<T> &input) {
    auto out = zeros<T>(columns(input), input.size());
    for (std::size_t r = 0; r < input.size(); ++r)
        for (std::size_t c = 0; c < input[r].size(); ++c)
            out[c][r] = input[r][c];
    return out;
}
template <class R>
void transform_mapping_columns(Matrix<std::complex<R>> &values, bool inverse, const FourierService &fourier) {
    for (std::size_t c = 0; c < columns(values); ++c) {
        const auto samples = column(values, c);
        const auto transformed = service(fourier).fft(std::span<const std::complex<R>>(samples), inverse);
        for (std::size_t r = 0; r < values.size(); ++r)
            values[r][c] = transformed[r];
    }
}
template <bool Complex, class T>
auto mapping_forward_row(const std::vector<T> &values, std::size_t width, const FourierService &fourier) {
    using R = FeatureReal<T>;
    if constexpr (Complex) {
        std::vector<std::complex<R>> padded(values.begin(), values.end());
        padded.resize(width);
        return service(fourier).fft(std::span<const std::complex<R>>(padded));
    } else {
        auto padded = values;
        padded.resize(width);
        return service(fourier).rfft(std::span<const R>(padded));
    }
}
template <bool Complex, class T> auto mapping_forward(const Matrix<T> &input, const CqConvolution &cfg) {
    using R = FeatureReal<T>;
    auto out = zeros<std::complex<R>>(cfg.rows ? cfg.height : input.size(), Complex ? cfg.width : 1 + cfg.width / 2);
    for (std::size_t r = 0; r < input.size(); ++r)
        out[r] = mapping_forward_row<Complex>(input[r], cfg.width, cfg.fourier);
    if (cfg.rows)
        transform_mapping_columns(out, false, cfg.fourier);
    return out;
}
template <class A, class B> auto multiply_mapping_spectra(const Matrix<A> &a, const Matrix<B> &b) {
    using R = FeatureProduct<A, B>;
    auto out = zeros<R>(std::max(a.size(), b.size()), columns(a));
    for (std::size_t r = 0; r < out.size(); ++r)
        for (std::size_t c = 0; c < out[r].size(); ++c)
            out[r][c] = static_cast<R>(a[a.size() == 1 ? 0 : r][c]) * static_cast<R>(b[b.size() == 1 ? 0 : r][c]);
    return out;
}
template <bool Complex, class R> auto mapping_inverse(Matrix<std::complex<R>> values, const CqConvolution &cfg) {
    using Out = std::conditional_t<Complex, std::complex<R>, R>;
    if (cfg.rows)
        transform_mapping_columns(values, true, cfg.fourier);
    Matrix<Out> out;
    out.reserve(values.size());
    for (const auto &row : values) {
        if constexpr (Complex)
            out.push_back(service(cfg.fourier).fft(std::span<const std::complex<R>>(row), true));
        else
            out.push_back(service(cfg.fourier).irfft(std::span<const std::complex<R>>(row), cfg.width));
    }
    return out;
}
template <class T>
Matrix<T> crop_mapping(const Matrix<T> &values, std::size_t rows, std::size_t cols, std::size_t top, std::size_t left) {
    auto out = zeros<T>(rows, cols);
    for (std::size_t r = 0; r < rows; ++r)
        std::copy_n(values[top + r].begin() + static_cast<std::ptrdiff_t>(left), cols, out[r].begin());
    return out;
}
template <class W>
FeatureMatrix fft_mapping(const Matrix<float> &input, const Matrix<W> &window, const FourierService &fourier) {
    constexpr bool complex = FeatureScalar<W>::complex;
    const bool row_axis = input.size() > 1 && window.size() > 1;
    const bool column_axis = columns(input) > 1 && columns(window) > 1;
    if (row_axis && !column_axis) {
        const auto output = fft_mapping(transpose_mapping(input), transpose_mapping(window), fourier);
        return std::visit([](const auto &x) -> FeatureMatrix { return transpose_mapping(x); }, output);
    }
    const auto rows = row_axis ? input.size() + window.size() - 1 : std::max(input.size(), window.size());
    const auto cols = columns(input) + columns(window) - 1;
    const CqConvolution cfg{row_axis ? next_fast_len(rows, !complex) : rows, next_fast_len(cols, !complex), row_axis,
                            fourier};
    const auto a = mapping_forward<complex>(input, cfg);
    const auto b = mapping_forward<complex>(window, cfg);
    const auto result = mapping_inverse<complex>(multiply_mapping_spectra(a, b), cfg);
    return crop_mapping(result, input.size(), columns(input), (rows - input.size()) / 2, (cols - columns(input)) / 2);
}
} // namespace mir_librosa_ports::detail
