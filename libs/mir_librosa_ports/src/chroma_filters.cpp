// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "array.h"
#include "feature_internal.h"
namespace mir_librosa_ports {
namespace {
double octave(double hz, double tuning, std::size_t chroma) {
    return std::log2(hz / (440. * std::pow(2., tuning / static_cast<double>(chroma)) / 16));
}
std::vector<double> frequency_bins(double sr, std::size_t nfft, std::size_t chroma, double tuning) {
    if (nfft < 2)
        throw detail::ParameterError("Source chroma filter requires at least two FFT samples");
    std::vector<double> bins(nfft);
    for (std::size_t k = 1; k < nfft; ++k)
        bins[k] = static_cast<double>(chroma) *
                  octave(static_cast<double>(k) * sr / static_cast<double>(nfft), tuning, chroma);
    bins[0] = bins[1] - 1.5 * static_cast<double>(chroma);
    return bins;
}
std::vector<double> widths(const std::vector<double> &bins) {
    std::vector<double> width(bins.size(), 1);
    for (std::size_t k = 0; k + 1 < bins.size(); ++k)
        width[k] = std::max(bins[k + 1] - bins[k], 1.);
    return width;
}
Matrix<double> gaussian_chroma(const std::vector<double> &bins, std::size_t chroma) {
    auto out = detail::zeros<double>(chroma, bins.size());
    const auto width = widths(bins);
    const auto half = std::nearbyint(static_cast<double>(chroma) / 2);
    for (std::size_t c = 0; c < chroma; ++c)
        for (std::size_t k = 0; k < bins.size(); ++k) {
            const double d = bins[k] - static_cast<double>(c) + half + 10 * static_cast<double>(chroma);
            const double wrapped = d - std::floor(d / static_cast<double>(chroma)) * static_cast<double>(chroma) - half;
            out[c][k] = std::exp(-.5 * std::pow(2 * wrapped / width[k], 2));
        }
    return out;
}
Matrix<double> scaled_filter(const Matrix<double> &weights, const std::vector<double> &bins, std::size_t nfft,
                             const ChromaStftConfig &config) {
    auto out = detail::zeros<double>(config.n_chroma, 1 + nfft / 2);
    const auto shift = config.base_c ? 3 * (config.n_chroma / 12) : 0;
    for (std::size_t c = 0; c < out.size(); ++c)
        for (std::size_t k = 0; k < out[c].size(); ++k) {
            double value = weights[(c + shift) % config.n_chroma][k];
            if (config.octave_width)
                value *=
                    std::exp(-.5 * std::pow((bins[k] / static_cast<double>(config.n_chroma) - config.center_octave) /
                                                *config.octave_width,
                                            2));
            out[c][k] = value;
        }
    return out;
}
std::int64_t roll_chroma(double fmin, std::size_t chroma) {
    double midi = 69 + 12 * std::log2(fmin / 440.);
    midi -= 12 * std::floor(midi / 12);
    return static_cast<std::int64_t>(std::nearbyint(midi * static_cast<double>(chroma) / 12));
}

} // namespace
namespace {
template <class T> Matrix<T> cast_filter(const Matrix<double> &values) {
    auto out = detail::zeros<T>(values.size(), detail::columns(values));
    for (std::size_t r = 0; r < out.size(); ++r)
        for (std::size_t c = 0; c < out[r].size(); ++c)
            out[r][c] = static_cast<T>(values[r][c]);
    return out;
}
} // namespace
FeatureMatrix chroma_filter(double sr, std::size_t nfft, const ChromaStftConfig &config) {
    if (!config.n_chroma)
        throw detail::ParameterError("Chroma count must be positive");
    const auto bins = frequency_bins(sr, nfft, config.n_chroma, config.tuning.value_or(0));
    const auto weights = normalize(gaussian_chroma(bins, config.n_chroma), config.filter_norm, 0);
    const auto values = scaled_filter(weights, bins, nfft, config);
    if (config.filter_dtype == FeatureDtype::Float32)
        return cast_filter<float>(values);
    if (config.filter_dtype == FeatureDtype::Complex64)
        return cast_filter<std::complex<float>>(values);
    if (config.filter_dtype == FeatureDtype::Complex128)
        return cast_filter<std::complex<double>>(values);
    return values;
}
Matrix<float> detail::cq_to_chroma_base(std::size_t inputs, const ChromaCqtConfig &config) {
    if (!config.n_chroma || config.bins_per_octave % config.n_chroma)
        throw detail::ParameterError("Input bins must be an integer multiple of output chroma");
    const auto merge = config.bins_per_octave / config.n_chroma;
    if (!merge)
        throw detail::ParameterError("Incompatible CQ merge");
    const auto roll = roll_chroma(config.fmin, config.n_chroma);
    auto out = detail::zeros<float>(config.n_chroma, inputs);
    for (std::size_t k = 0; k < inputs; ++k) {
        const auto chroma = static_cast<std::int64_t>((k + merge / 2) / merge % config.n_chroma);
        auto row = (chroma + roll) % static_cast<std::int64_t>(config.n_chroma);
        if (row < 0)
            row += static_cast<std::int64_t>(config.n_chroma);
        out[static_cast<std::size_t>(row)][k] = 1;
    }
    return out;
}
} // namespace mir_librosa_ports
