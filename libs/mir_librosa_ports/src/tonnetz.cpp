// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "feature_internal.h"
#include <array>
#include <numbers>
namespace mir_librosa_ports {
template <class T> Matrix<TonalValue<T>> tonnetz(const Matrix<T> &input) {
    const auto chroma = normalize(input, 1, -2);
    auto out = detail::zeros<TonalValue<T>>(6, detail::columns(input));
    constexpr std::array scale{7. / 6, 7. / 6, 3. / 2, 3. / 2, 2. / 3, 2. / 3};
    constexpr std::array radius{1., 1., 1., 1., .5, .5};
    for (std::size_t p = 0; p < 6; ++p)
        for (std::size_t c = 0; c < chroma.size(); ++c) {
            const double v =
                scale[p] * 12 * static_cast<double>(c) / static_cast<double>(chroma.size()) - (p % 2 ? 0 : .5);
            const double phi = radius[p] * std::cos(std::numbers::pi * v);
            for (std::size_t t = 0; t < out[p].size(); ++t)
                out[p][t] += phi * static_cast<TonalValue<T>>(chroma[c][t]);
        }
    return out;
}
template <class T> FeatureMatrix tonnetz(std::span<const T> y, const ChromaCqtConfig &config) {
    return std::visit([](const auto &values) -> FeatureMatrix { return tonnetz(values); }, chroma_cqt(y, config));
}
template Matrix<double> tonnetz(const Matrix<float> &);
template Matrix<double> tonnetz(const Matrix<double> &);
template FeatureMatrix tonnetz(std::span<const float>, const ChromaCqtConfig &);
template FeatureMatrix tonnetz(std::span<const double>, const ChromaCqtConfig &);
template Matrix<std::complex<double>> tonnetz(const Matrix<std::complex<float>> &);
template Matrix<std::complex<double>> tonnetz(const Matrix<std::complex<double>> &);
} // namespace mir_librosa_ports
