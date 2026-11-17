// SPDX-License-Identifier: ISC
// Source adaptation: librosa51a1c911 constantq.py pseudo_cqt/hybrid_cqt.
#include "cqt_internal.h"
namespace mir_librosa_ports {
namespace {
template <class T> CqtConfig tuned(std::span<const T> y, CqtConfig c) {
    if (!c.tuning) {
        StftConfig frontend;
        frontend.fourier = c.fourier;
        c.tuning = estimate_tuning(detail::magnitude(stft(y, frontend)), c.sr, 2048, .01, c.bins_per_octave);
    }
    c.fmin *= std::pow(2., *c.tuning / static_cast<double>(c.bins_per_octave));
    c.tuning = 0;
    return c;
}
std::size_t pseudo_fft(std::size_t hop) {
    if (!hop)
        throw detail::ParameterError("hop_length must be positive");
    return static_cast<std::size_t>(std::pow(2., 1 + std::ceil(std::log2(static_cast<double>(hop)))));
}
StftConfig pseudo_frontend(const detail::WaveletBasis &basis, const CqtConfig &c) {
    StftConfig f;
    f.fourier = c.fourier;
    f.frame_length = basis.n_fft;
    f.hop_length = c.hop_length;
    f.pad_mode = c.pad_mode;
    return f;
}
template <class T>
Matrix<T> pseudo_response(std::span<const T> y, const detail::WaveletBasis &basis, const CqtConfig &c) {
    const auto spectrum = detail::magnitude(stft(y, pseudo_frontend(basis, c)));
    auto result = detail::zeros<T>(basis.rows.size(), detail::columns(spectrum));
    for (std::size_t k = 0; k < result.size(); ++k)
        for (std::size_t f = 0; f < spectrum.size(); ++f) {
            const T weight = std::abs(static_cast<std::complex<T>>(basis.rows[k][f]));
            for (std::size_t t = 0; t < result[k].size(); ++t)
                result[k][t] += weight * spectrum[f][t];
        }
    return result;
}
template <class T>
void scale_pseudo(Matrix<T> &response, const std::vector<double> &lengths, std::size_t nfft, bool scale) {
    for (std::size_t k = 0; k < response.size(); ++k) {
        const auto factor =
            scale ? 1 / std::sqrt(static_cast<double>(nfft)) : std::sqrt(lengths[k] / static_cast<double>(nfft));
        for (auto &value : response[k])
            value = static_cast<T>(value * factor);
    }
}
std::size_t pseudo_bins(const detail::WaveletGeometry &geometry, std::size_t hop) {
    std::size_t result = 0;
    for (double length : geometry.lengths)
        if (std::pow(2., std::ceil(std::log2(length))) < 2 * static_cast<double>(hop))
            ++result;
    return result;
}
template <class T> Matrix<T> stack(const Matrix<T> &lower, const Matrix<T> &upper) {
    const auto frames = lower.empty() ? detail::columns(upper)
                                      : (upper.empty() ? detail::columns(lower)
                                                       : std::min(detail::columns(lower), detail::columns(upper)));
    auto result = detail::zeros<T>(lower.size() + upper.size(), frames);
    for (std::size_t k = 0; k < lower.size(); ++k)
        std::copy_n(lower[k].begin(), frames, result[k].begin());
    for (std::size_t k = 0; k < upper.size(); ++k)
        std::copy_n(upper[k].begin(), frames, result[lower.size() + k].begin());
    return result;
}
} // namespace
bool hybrid_cqt_requires_resampling(const CqtConfig &config) {
    if (!config.tuning)
        throw detail::ParameterError("Source tuning cannot reduce an empty leading axis");
    auto c = config;
    c.fmin *= std::pow(2., *c.tuning / static_cast<double>(c.bins_per_octave));
    c.tuning = 0;
    const auto geometry = detail::wavelet_geometry(c);
    const auto lower_count = geometry.frequencies.size() - pseudo_bins(geometry, c.hop_length);
    if (!lower_count)
        return false;
    c.n_bins = lower_count;
    return cqt_requires_resampling(c);
}
template <class T> Matrix<T> pseudo_cqt(std::span<const T> input, const CqtConfig &config) {
    const auto c = tuned(input, config);
    const auto geometry = detail::wavelet_geometry(c);
    const auto basis = detail::wavelet_basis(geometry.frequencies, geometry.alpha, c.sr, c, pseudo_fft(c.hop_length));
    auto result = pseudo_response(input, basis, c);
    scale_pseudo(result, geometry.lengths, basis.n_fft, c.scale);
    return result;
}
template <class T> Matrix<T> hybrid_cqt(std::span<const T> input, const CqtConfig &config) {
    auto c = tuned(input, config);
    const auto geometry = detail::wavelet_geometry(c);
    const auto upper_count = pseudo_bins(geometry, c.hop_length),
               lower_count = geometry.frequencies.size() - upper_count;
    Matrix<T> lower, upper;
    if (upper_count) {
        auto upper_config = c;
        upper_config.fmin = geometry.frequencies[lower_count];
        upper_config.n_bins = upper_count;
        upper = pseudo_cqt(input, upper_config);
    }
    if (lower_count) {
        c.n_bins = lower_count;
        lower = detail::magnitude(cqt(input, c));
    }
    return stack(lower, upper);
}
template Matrix<float> pseudo_cqt(std::span<const float>, const CqtConfig &);
template Matrix<double> pseudo_cqt(std::span<const double>, const CqtConfig &);
template Matrix<float> hybrid_cqt(std::span<const float>, const CqtConfig &);
template Matrix<double> hybrid_cqt(std::span<const double>, const CqtConfig &);
} // namespace mir_librosa_ports
