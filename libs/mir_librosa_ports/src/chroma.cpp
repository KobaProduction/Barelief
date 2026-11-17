// SPDX-License-Identifier: ISC
#include "feature_internal.h"
#include "fft.h"
#include "cqt_internal.h"
namespace mir_librosa_ports {
namespace detail {
CqtConfig chroma_cqt_source_config(const ChromaCqtConfig &config) {
    CqtConfig cq;
    cq.resampler = config.resampler;
    cq.fourier = config.fourier;
    cq.sr = config.sr;
    cq.fmin = config.fmin;
    cq.hop_length = config.hop_length;
    cq.n_bins = config.n_octaves * config.bins_per_octave;
    cq.bins_per_octave = config.bins_per_octave;
    cq.tuning = config.tuning;
    return cq;
}
} // namespace detail
namespace {
template <class T> Matrix<T> thresholded_chroma(Matrix<T> result, const ChromaCqtConfig &config) {
    if (config.threshold)
        for (auto &row : result)
            for (auto &value : row)
                if (detail::below_scalar(value, *config.threshold))
                    value = T{};
    return normalize(result, config.norm, -2);
}
} // namespace
bool chroma_cqt_requires_resampling(const ChromaCqtConfig &config) {
    const auto cq = detail::chroma_cqt_source_config(config);
    if (config.cqt_mode == "hybrid")
        return hybrid_cqt_requires_resampling(cq);
    if (config.cqt_mode != "full")
        throw detail::ParameterError("Unknown CQT mode");
    return cqt_requires_resampling(cq);
}
template <class T>
FeatureMatrix chroma_stft(const Matrix<T> &spectrum, std::size_t nfft, const ChromaStftConfig &config) {
    auto actual = config;
    if (!actual.tuning)
        actual.tuning = estimate_tuning(spectrum, actual.sr, 2048, .01, actual.n_chroma);
    const auto filters = chroma_filter(actual.sr, nfft, actual);
    return std::visit(
        [&](const auto &weights) -> FeatureMatrix {
            return normalize(detail::feature_product(weights, spectrum), actual.norm, -2);
        },
        filters);
}
template <class T>
FeatureMatrix chroma_stft(std::span<const T> y, const StftConfig &frontend, const ChromaStftConfig &config) {
    return chroma_stft(spectrogram(y, frontend, 2), frontend.frame_length, config);
}
template <class T> FeatureMatrix chroma_cqt(const Matrix<T> &c, const ChromaCqtConfig &config) {
    const auto mapping = cq_to_chroma(c.size(), config);
    return std::visit(
        [&](const auto &weights) -> FeatureMatrix {
            return thresholded_chroma(detail::feature_product(weights, c), config);
        },
        mapping);
}
template <class T> FeatureMatrix chroma_cqt(std::span<const T> y, const ChromaCqtConfig &config) {
    const auto cq = detail::chroma_cqt_source_config(config);
    if (config.cqt_mode == "hybrid")
        return chroma_cqt(hybrid_cqt(y, cq), config);
    if (config.cqt_mode != "full")
        throw detail::ParameterError("Unknown CQT mode");
    return chroma_cqt(detail::magnitude(cqt(y, cq)), config);
}
#define MIR_MATRIX_FEATURES(T)                                                                                         \
    template FeatureMatrix chroma_stft(const Matrix<T> &, std::size_t, const ChromaStftConfig &);                      \
    template FeatureMatrix chroma_cqt(const Matrix<T> &, const ChromaCqtConfig &);
MIR_MATRIX_FEATURES(float)
MIR_MATRIX_FEATURES(double)
MIR_MATRIX_FEATURES(std::complex<float>)
MIR_MATRIX_FEATURES(std::complex<double>)
#undef MIR_MATRIX_FEATURES
#define MIR_WAVE_FEATURES(T)                                                                                           \
    template FeatureMatrix chroma_stft(std::span<const T>, const StftConfig &, const ChromaStftConfig &);              \
    template FeatureMatrix chroma_cqt(std::span<const T>, const ChromaCqtConfig &);
MIR_WAVE_FEATURES(float)
MIR_WAVE_FEATURES(double)
#undef MIR_WAVE_FEATURES
} // namespace mir_librosa_ports
