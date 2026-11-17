// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "padding.h"
#include "fft.h"
#include <dsp_kernels/frame_sampling.h>
#include <dsp_kernels/overlap_add.h>
#include <dsp_kernels/window_math.h>
#include <limits>
namespace mir_librosa_ports {
namespace {
template <class T> void valid_audio(std::span<const T> y) {
    for (T v : y)
        if (!std::isfinite(v))
            throw detail::ParameterError("Audio buffer is not finite everywhere");
}
dsp_kernels::CompleteFrameLayout frame_layout(std::size_t n, const Framing &config) {
    const auto hop = config.hop_length.value_or(config.frame_length / 4);
    if (!config.frame_length || !hop)
        throw detail::ParameterError("Frame and hop lengths must be positive");
    dsp_kernels::CompleteFrameLayout layout;
    if (!dsp_kernels::complete_frame_layout(n, config.frame_length, hop, config.center, layout))
        throw std::length_error("Frame geometry overflow");
    if (!layout.count)
        throw detail::ParameterError("Input is too short for frame_length");
    return layout;
}
} // namespace
std::size_t frame_columns(std::size_t samples, const Framing &config) {
    return frame_layout(samples, config).count;
}

template <class T> Matrix<T> frame(std::span<const T> y, const Framing &config) {
    valid_audio(y);
    const auto layout = frame_layout(y.size(), config);
    auto result = detail::zeros<T>(layout.length, layout.count);
    for (std::size_t n = 0; n < layout.count; ++n) {
        const auto first = layout.first_sample(n);
        for (std::size_t k = 0; k < layout.length; ++k)
            result[k][n] = detail::padded(y, first + static_cast<std::ptrdiff_t>(k), config.pad_mode, layout.padding);
    }
    return result;
}
namespace {
std::vector<double> fft_window(const StftConfig &config) {
    const auto size = config.win_length.value_or(config.frame_length);
    if (size > config.frame_length)
        throw detail::ParameterError("Target size must be at least input size");
    auto source_window = config.window;
    source_window.fourier = config.fourier;
    auto w = get_window(source_window, size);
    std::vector<double> out(config.frame_length);
    if (!dsp_kernels::place_centered_window(std::span<const double>(w), std::span<double>(out)))
        throw detail::ParameterError("Target size must be at least input size");
    return out;
}
template <class T, class W>
Matrix<std::complex<T>> stft_frames(std::span<const T> y, const StftConfig &config,
                                    const dsp_kernels::CompleteFrameLayout &layout, std::span<const W> window) {
    auto out = detail::zeros<std::complex<T>>(1 + layout.length / 2, layout.count);
    std::vector<W> samples(layout.length);
    const auto &fourier = detail::service(config.fourier);
    for (std::size_t n = 0; n < layout.count; ++n) {
        const auto first = layout.first_sample(n);
        dsp_kernels::render_windowed_frame(std::span<W>(samples), window, [&](std::size_t i) {
            return detail::padded(y, first + static_cast<std::ptrdiff_t>(i), config.pad_mode, layout.padding);
        });
        const auto transformed = fourier.rfft(std::span<const W>(samples));
        for (std::size_t k = 0; k < out.size(); ++k)
            out[k][n] = static_cast<std::complex<T>>(transformed[k]);
    }
    return out;
}
} // namespace
template <class T> Matrix<std::complex<T>> stft(std::span<const T> y, const StftConfig &config) {
    if (config.pad_mode == "wrap" || config.pad_mode == "maximum" || config.pad_mode == "mean" ||
        config.pad_mode == "median" || config.pad_mode == "minimum")
        throw detail::ParameterError("This pad mode is not supported by librosa.stft");
    auto framed_config = static_cast<const Framing &>(config);
    framed_config.hop_length = config.hop_length.value_or(config.win_length.value_or(config.frame_length) / 4);
    valid_audio(y);
    const auto layout = frame_layout(y.size(), framed_config);
    const auto window = fft_window(config);
    if constexpr (std::is_same_v<T, float>)
        if (config.window.coefficients_float32) {
            const std::vector<float> coefficients(window.begin(), window.end());
            return stft_frames(y, config, layout, std::span<const float>(coefficients));
        }
    return stft_frames(y, config, layout, std::span<const double>(window));
}
namespace {
template <class T> void normalize_ola(std::vector<T> &output, const std::vector<T> &norm) {
    for (std::size_t n = 0; n < output.size(); ++n)
        output[n] = dsp_kernels::normalized_overlap_sample(output[n], norm[n],
                                                           dsp_kernels::OverlapNormalization::WindowSquared);
}
template <class T>
void overlap_spectrum(std::span<T> output, std::span<T> norm, const Matrix<std::complex<T>> &spectrum,
                      std::span<const double> window, std::size_t hop, const FourierService &fourier) {
    const auto frames = detail::columns(spectrum);
    for (std::size_t n = 0; n < frames; ++n) {
        const auto frame = detail::service(fourier).irfft(std::span<const std::complex<T>>(detail::column(spectrum, n)),
                                                          window.size());
        dsp_kernels::accumulate_overlap_frame(output.subspan(n * hop, window.size()),
                                              norm.subspan(n * hop, window.size()), std::span<const T>(frame), window);
    }
}
template <class T>
std::vector<T> trim_ola(const std::vector<T> &output, const StftConfig &config, std::optional<std::size_t> length) {
    const auto start = config.center ? config.frame_length / 2 : 0;
    const auto count = length.value_or(output.size() - (config.center ? 2 * start : 0));
    std::vector<T> result(count);
    if (start < output.size())
        std::copy_n(output.begin() + static_cast<std::ptrdiff_t>(start), std::min(count, output.size() - start),
                    result.begin());
    return result;
}
} // namespace
template <class T>
std::vector<T> istft(const Matrix<std::complex<T>> &spectrum, const StftConfig &config,
                     std::optional<std::size_t> length) {
    const auto frames = detail::columns(spectrum);
    if (spectrum.size() != 1 + config.frame_length / 2 || !frames)
        throw detail::ParameterError("Invalid source ISTFT geometry");
    const auto hop = config.hop_length.value_or(config.win_length.value_or(config.frame_length) / 4);
    if (!hop)
        throw detail::ParameterError("Hop length must be positive");
    const auto window = fft_window(config);
    if (frames - 1 > (std::numeric_limits<std::size_t>::max() - config.frame_length) / hop)
        throw std::length_error("ISTFT overlap geometry overflow");
    const auto size = config.frame_length + hop * (frames - 1);
    std::vector<T> output(size), norm(size);
    overlap_spectrum(std::span<T>(output), std::span<T>(norm), spectrum, window, hop, config.fourier);
    normalize_ola(output, norm);
    return trim_ola(output, config, length);
}
#define MIR_INSTANTIATE(T)                                                                                             \
    template Matrix<T> frame(std::span<const T>, const Framing &);                                                     \
    template Matrix<std::complex<T>> stft(std::span<const T>, const StftConfig &);                                     \
    template std::vector<T> istft(const Matrix<std::complex<T>> &, const StftConfig &, std::optional<std::size_t>);
MIR_INSTANTIATE(float)
MIR_INSTANTIATE(double)
#undef MIR_INSTANTIATE
} // namespace mir_librosa_ports
