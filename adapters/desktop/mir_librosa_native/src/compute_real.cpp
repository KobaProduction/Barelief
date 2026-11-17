// SPDX-License-Identifier: ISC
#include "bridge.h"
namespace mir_librosa_native::detail {
template <class T> std::vector<rt::Output> real_hpss(const rt::Settings &, const rt::DenseTensor<T> &);
namespace {
template <class T>
std::vector<rt::Output> pitch_audio(std::string_view method, const rt::Settings &s,
                                    const source::FourierService &fourier, std::span<const T> y) {
    if (method == "yin")
        return {vector_output("f0", source::yin(y, yin_config(s, fourier)))};
    if (method == "pyin") {
        auto result = source::pyin(y, pyin_config(s, fourier));
        return {vector_output("f0", std::move(result.f0)), vector_output("voiced_flag", std::move(result.voiced)),
                vector_output("voiced_probability", std::move(result.voiced_probability))};
    }
    const auto result = source::piptrack(y, frontend(s, fourier), piptrack_config(s));
    return {matrix_output("pitches", result.pitches), matrix_output("magnitudes", result.magnitudes)};
}
template <class T>
std::vector<rt::Output> feature_audio(std::string_view method, const rt::Settings &s,
                                      const source::FourierService &fourier,
                                      const dsp_kernels::ResamplerBackendFactory *resampler, std::span<const T> y) {
    if (method == "chroma_stft")
        return {matrix_output("chroma", source::chroma_stft(y, frontend(s, fourier), stft_chroma_config(s)))};
    if (method == "chroma_cens")
        return {matrix_output("chroma", source::chroma_cens(y, cens_config(s, fourier, resampler)))};
    if (method == "tonnetz")
        return {matrix_output("tonnetz", source::tonnetz(y, cq_chroma_config(s, fourier, resampler)))};
    return {matrix_output("chroma", source::chroma_cqt(y, cq_chroma_config(s, fourier, resampler)))};
}
std::size_t nfft(std::size_t rows, const rt::Settings &s) {
    const auto configured = optional_size(s, "n_fft", 2048);
    if (configured && *configured / 2 + 1 == rows)
        return *configured;
    if (!rows)
        throw rt::SourceError("ValueError", "Invalid source FFT geometry for empty spectrum");
    return 2 * (rows - 1);
}
template <class T>
std::vector<rt::Output>
feature_matrix(std::string_view method, const rt::Settings &s, const source::FourierService &fourier,
               const dsp_kernels::ResamplerBackendFactory *resampler, const source::Matrix<T> &input) {
    if (method == "tonnetz")
        return {matrix_output("tonnetz", source::tonnetz(input))};
    if (method == "chroma_stft")
        return {matrix_output("chroma", source::chroma_stft(input, nfft(input.size(), s), stft_chroma_config(s)))};
    if (method == "chroma_cens")
        return {matrix_output("chroma", source::chroma_cens(input, cens_config(s, fourier, resampler)))};
    if (method == "piptrack") {
        const auto result = source::piptrack(input, piptrack_config(s));
        return {matrix_output("pitches", result.pitches), matrix_output("magnitudes", result.magnitudes)};
    }
    return {matrix_output("chroma", source::chroma_cqt(input, cq_chroma_config(s, fourier, resampler)))};
}
template <class T>
std::vector<source::Matrix<T>> tuning_spectra(const rt::DenseTensor<T> &input, const Slices &layout,
                                              std::string_view source_name, std::string_view method,
                                              const rt::Settings &s, const source::FourierService &fourier) {
    std::vector<source::Matrix<T>> result;
    result.reserve(layout.count);
    auto stft = method == "chroma_stft" ? frontend(s, fourier) : source::StftConfig{};
    stft.fourier = fourier;
    for (std::size_t index = 0; index < layout.count; ++index) {
        if constexpr (complex_value<T>)
            result.push_back(matrix_slice(input, layout, index));
        else {
            if (source_name == "y")
                result.push_back(
                    source::spectrogram(audio_slice(input, layout, index), stft, method == "chroma_stft" ? 2 : 1));
            else
                result.push_back(matrix_slice(input, layout, index));
        }
    }
    return result;
}
template <class T>
rt::Settings tuned_settings(std::string_view method, const rt::Settings &s, const source::FourierService &fourier,
                            const dsp_kernels::ResamplerBackendFactory *resampler,
                            const std::vector<source::Matrix<T>> &spectra) {
    auto result = s;
    const auto chroma =
        method == "chroma_stft" ? size(s, "n_chroma", 12) : cq_chroma_config(s, fourier, resampler).bins_per_octave;
    const std::optional<std::size_t> fft = 2048;
    result["tuning"] =
        source::estimate_tuning(std::span<const source::Matrix<T>>(spectra), number(s, "sr", 22050), fft, .01, chroma);
    return result;
}
bool automatic_tuning(std::string_view method, std::string_view input, const rt::Settings &s) {
    if (method == "yin" || method == "pyin" || method == "piptrack" || input == "C" || input == "chroma")
        return false;
    return !optional_number(s, "tuning", {});
}
std::vector<rt::Output> empty_chroma(std::string_view method, const rt::Settings &s, const Slices &layout,
                                     std::size_t rows, std::size_t columns) {
    const auto port = description("mir.librosa." + std::string(method), s).outputs.front();
    const auto shape = output_shape(layout, {method == "tonnetz" ? 6 : rows, columns});
    if (port.type == rt::ValueType::Float32Tensor)
        return {shaped_output<float>(port.name, shape)};
    if (port.type == rt::ValueType::Float64Tensor)
        return {shaped_output<double>(port.name, shape)};
    if (port.type == rt::ValueType::Complex32Tensor)
        return {shaped_output<std::complex<float>>(port.name, shape)};
    return {shaped_output<std::complex<double>>(port.name, shape)};
}
template <class T>
std::vector<rt::Output> zero_cqt(std::string_view method, const rt::Settings &s, const source::FourierService &fourier,
                                 const dsp_kernels::ResamplerBackendFactory *resampler, const Slices &layout) {
    const auto c = cq_chroma_config(s, fourier, resampler);
    if (source::chroma_cqt_requires_resampling(c))
        throw rt::SourceError("ValueError", "Source resampling cannot iterate an empty leading axis");
    if (!c.hop_length)
        throw rt::SourceError("ParameterError", "Source hop length must be positive");
    return empty_chroma(method, s, layout, c.n_chroma, 1 + layout.columns / c.hop_length);
}
template <class T>
std::vector<rt::Output>
empty_matrix_features(std::string_view method, const rt::Settings &s, const source::FourierService &fourier,
                      const dsp_kernels::ResamplerBackendFactory *resampler, const Slices &layout) {
    auto result = feature_matrix(method, s, fourier, resampler, source::Matrix<T>(layout.rows));
    for (auto &output : result) {
        std::visit(
            [&](auto &tensor) {
                if constexpr (requires {
                                  tensor.shape;
                                  tensor.data;
                              }) {
                    tensor.shape.back() = layout.columns;
                    tensor.shape.insert(tensor.shape.begin(), layout.leading.begin(), layout.leading.end());
                }
            },
            output.value);
    }
    return result;
}
template <class T>
std::vector<rt::Output>
zero_leading(std::string_view method, const rt::Settings &s, const source::FourierService &fourier,
             const dsp_kernels::ResamplerBackendFactory *resampler, const Slices &layout, std::string_view input) {
    if (method == "yin")
        return {shaped_output<double>(
            "f0", output_shape(layout, {source::yin_frame_columns(layout.columns, yin_config(s, fourier))}))};
    if (method == "pyin" || method == "piptrack" || automatic_tuning(method, input, s))
        throw rt::SourceError("ValueError", "Original vectorized source operation cannot reduce an empty leading axis");
    if (input != "y")
        return empty_matrix_features<T>(method, s, fourier, resampler, layout);
    if (input == "y" && method != "chroma_stft")
        return zero_cqt<T>(method, s, fourier, resampler, layout);
    const auto columns = input == "y" ? source::frame_columns(layout.columns, frontend(s, fourier)) : layout.columns;
    return empty_chroma(method, s, layout, size(s, "n_chroma", 12), columns);
}
template <class T>
std::vector<rt::Output> empty_features(std::string_view method, const rt::Settings &s,
                                       const source::FourierService &fourier,
                                       const dsp_kernels::ResamplerBackendFactory *resampler, const Slices &layout) {
    auto result = feature_matrix(method, s, fourier, resampler, source::Matrix<T>{});
    for (auto &output : result)
        std::visit(
            [&](auto &value) {
                if constexpr (requires {
                                  value.shape;
                                  value.data;
                              }) {
                    value.shape.back() = layout.columns;
                    value.shape.insert(value.shape.begin(), layout.leading.begin(), layout.leading.end());
                    std::size_t count = 1;
                    for (auto extent : value.shape)
                        count *= extent;
                    value.data.resize(count);
                }
            },
            output.value);
    return result;
}
template <class T>
std::vector<rt::Output>
mapped_input(std::string_view method, const rt::Settings &settings, const source::FourierService &fourier,
             const dsp_kernels::ResamplerBackendFactory *resampler, const rt::DenseTensor<T> &input,
             const Slices &layout, std::string_view name, std::size_t index) {
    if constexpr (complex_value<T>)
        return feature_matrix(method, settings, fourier, resampler, matrix_slice(input, layout, index));
    else {
        if (name != "y")
            return feature_matrix(method, settings, fourier, resampler, matrix_slice(input, layout, index));
        const auto audio = audio_slice(input, layout, index);
        if (method == "yin" || method == "pyin" || method == "piptrack")
            return pitch_audio(method, settings, fourier, audio);
        return feature_audio(method, settings, fourier, resampler, audio);
    }
}
template <class T>
std::vector<rt::Output> mapped_real(std::string_view method, const rt::Settings &settings,
                                    const source::FourierService &fourier,
                                    const dsp_kernels::ResamplerBackendFactory *resampler,
                                    const rt::DenseTensor<T> &input, const Slices &layout, std::string_view name) {
    auto actual = settings;
    if (automatic_tuning(method, name, settings)) {
        const auto spectra = tuning_spectra(input, layout, name, method, settings, fourier);
        actual = tuned_settings(method, settings, fourier, resampler, spectra);
        if (method == "chroma_stft")
            return map_slices(layout, [&](std::size_t index) {
                return feature_matrix(method, actual, fourier, resampler, spectra[index]);
            });
    }
    return map_slices(layout, [&](std::size_t index) {
        return mapped_input(method, actual, fourier, resampler, input, layout, name, index);
    });
}
} // namespace
template <class T>
std::vector<rt::Output> real(std::string_view method, const rt::Settings &settings,
                             const source::FourierService &fourier,
                             const dsp_kernels::ResamplerBackendFactory *resampler, const rt::DenseTensor<T> &input) {
    if (method == "hpss") {
        if constexpr (complex_value<T>)
            return complex_hpss(settings, input);
        else
            return real_hpss(settings, input);
    }
    const auto name = input_name(method, settings);
    const auto layout = slices(input.shape, name == "y" ? 1 : 2);
    if (!layout.count) {
        if constexpr (complex_value<T>)
            return empty_matrix_features<T>(method, settings, fourier, resampler, layout);
        else
            return zero_leading<T>(method, settings, fourier, resampler, layout, name);
    }
    if (name != "y" && !layout.rows)
        return empty_features<T>(method, settings, fourier, resampler, layout);
    return mapped_real(method, settings, fourier, resampler, input, layout, name);
}
template std::vector<rt::Output> real(std::string_view, const rt::Settings &, const source::FourierService &,
                                      const dsp_kernels::ResamplerBackendFactory *, const rt::DenseTensor<float> &);
template std::vector<rt::Output> real(std::string_view, const rt::Settings &, const source::FourierService &,
                                      const dsp_kernels::ResamplerBackendFactory *, const rt::DenseTensor<double> &);
template std::vector<rt::Output> real(std::string_view, const rt::Settings &, const source::FourierService &,
                                      const dsp_kernels::ResamplerBackendFactory *,
                                      const rt::DenseTensor<std::complex<float>> &);
template std::vector<rt::Output> real(std::string_view, const rt::Settings &, const source::FourierService &,
                                      const dsp_kernels::ResamplerBackendFactory *,
                                      const rt::DenseTensor<std::complex<double>> &);
} // namespace mir_librosa_native::detail
