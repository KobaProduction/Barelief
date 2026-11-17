// SPDX-License-Identifier: ISC
#include "feature_internal.h"
#include <array>
namespace mir_librosa_ports {
namespace detail {
FeatureMatrix cens_smoothing(const FeatureMatrix &, const CensConfig &);
}
namespace {
template <class T> Matrix<T> quantize(const Matrix<T> &chroma) {
    auto out = detail::zeros<T>(chroma.size(), detail::columns(chroma));
    for (std::size_t k = 0; k < chroma.size(); ++k)
        for (std::size_t n = 0; n < chroma[k].size(); ++n)
            for (double threshold : std::array{.4, .2, .1, .05})
                if (detail::above_scalar(chroma[k][n], threshold))
                    out[k][n] += T(.25);
    return out;
}
FeatureMatrix finish(const FeatureMatrix &chroma, const CensConfig &config) {
    auto quantized =
        std::visit([](const auto &values) -> FeatureMatrix { return quantize(normalize(values, 1, -2)); }, chroma);
    auto smoothed = detail::cens_smoothing(quantized, config);
    return std::visit([&](const auto &values) -> FeatureMatrix { return normalize(values, config.norm, -2); },
                      smoothed);
}
ChromaCqtConfig cq_config(const CensConfig &c) {
    if (c.win_len_smooth && !*c.win_len_smooth)
        throw detail::ParameterError("win_len_smooth must be a positive integer or None");
    ChromaCqtConfig cq = c;
    cq.norm.reset();
    cq.threshold = 0;
    return cq;
}
} // namespace
template <class T> FeatureMatrix chroma_cens(const Matrix<T> &c, const CensConfig &config) {
    return finish(chroma_cqt(c, cq_config(config)), config);
}
template <class T> FeatureMatrix chroma_cens(std::span<const T> y, const CensConfig &config) {
    return finish(chroma_cqt(y, cq_config(config)), config);
}
template FeatureMatrix chroma_cens(const Matrix<float> &, const CensConfig &);
template FeatureMatrix chroma_cens(const Matrix<double> &, const CensConfig &);
template FeatureMatrix chroma_cens(const Matrix<std::complex<float>> &, const CensConfig &);
template FeatureMatrix chroma_cens(const Matrix<std::complex<double>> &, const CensConfig &);
template FeatureMatrix chroma_cens(std::span<const float>, const CensConfig &);
template FeatureMatrix chroma_cens(std::span<const double>, const CensConfig &);
} // namespace mir_librosa_ports
