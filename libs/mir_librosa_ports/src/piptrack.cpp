// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "array.h"
#include <numeric>
namespace mir_librosa_ports {
namespace {
std::size_t inferred_fft(std::size_t bins, std::optional<std::size_t> nfft) {
    if (nfft && bins == *nfft / 2 + 1)
        return *nfft;
    if (!bins)
        throw detail::ParameterError("Spectrum has no frequency axis");
    return 2 * (bins - 1);
}
template <class T> double reference(const std::vector<T> &x, const PiptrackConfig &c) {
    if (c.reference)
        return std::abs(*c.reference);
    if (std::any_of(x.begin(), x.end(), [](T value) { return std::isnan(value); }))
        return std::numeric_limits<T>::quiet_NaN();
    if (c.reference_reduction == "max")
        return static_cast<T>(c.threshold) * (*std::max_element(x.begin(), x.end()));
    if (c.reference_reduction == "min")
        return static_cast<T>(c.threshold) * (*std::min_element(x.begin(), x.end()));
    if (c.reference_reduction == "median")
        return static_cast<T>(c.threshold) * detail::median(x);
    if (c.reference_reduction == "mean")
        return static_cast<T>(c.threshold) * (std::accumulate(x.begin(), x.end(), T(0)) / static_cast<T>(x.size()));
    throw detail::ParameterError("Unknown native reference reduction");
}
template <class T> T interpolation(const std::vector<T> &x, std::size_t k) {
    if (k == 0 || k + 1 == x.size())
        return 0;
    return detail::shift(x[k - 1], x[k], x[k + 1]);
}
template <class T> bool maximum(const std::vector<T> &x, std::size_t k, double ref) {
    if (k == 0)
        return false;
    const auto v = x[k] * static_cast<T>(x[k] > ref), previous = x[k - 1] * static_cast<T>(x[k - 1] > ref);
    const auto next = k + 1 == x.size() ? v : x[k + 1] * static_cast<T>(x[k + 1] > ref);
    return v > previous && v >= next;
}
template <class T>
void pitch_column(PiptrackResult<T> &out, const std::vector<T> &x, std::size_t n, const PiptrackConfig &config,
                  std::size_t nfft) {
    const auto ref = reference(x, config);
    const double step = config.sr / static_cast<double>(nfft);
    for (std::size_t k = 0; k < x.size(); ++k) {
        const double frequency = static_cast<double>(k) * step;
        if (!(frequency >= std::max(config.fmin, 0.) && frequency < std::min(config.fmax, config.sr / 2)) ||
            !maximum(x, k, ref))
            continue;
        const auto shift = interpolation(x, k);
        const auto gradient = k + 1 == x.size() ? x[k] - x[k - 1] : (x[k + 1] - x[k - 1]) / 2;
        out.pitches[k][n] = static_cast<T>((static_cast<double>(k) + shift) * step);
        out.magnitudes[k][n] = x[k] + T(.5) * gradient * shift;
    }
}
} // namespace
template <class T> PiptrackResult<T> piptrack(const Matrix<T> &spectrum, const PiptrackConfig &config) {
    const auto frames = detail::columns(spectrum), nfft = inferred_fft(spectrum.size(), config.n_fft);
    if (spectrum.size() < 2)
        throw detail::ParameterError("Source gradient requires at least two frequency bins");
    auto s = spectrum;
    for (auto &row : s)
        for (auto &value : row)
            value = std::abs(value);
    PiptrackResult<T> result{detail::zeros<T>(s.size(), frames), detail::zeros<T>(s.size(), frames)};
    for (std::size_t n = 0; n < frames; ++n)
        pitch_column(result, detail::column(s, n), n, config, nfft);
    return result;
}
template <class T>
PiptrackResult<T> piptrack(std::span<const T> y, const StftConfig &frontend, const PiptrackConfig &config) {
    auto actual = config;
    actual.n_fft = frontend.frame_length;
    return piptrack(detail::magnitude(stft(y, frontend)), actual);
}
namespace {
std::size_t tuning_bin_count(double resolution) {
    if (!std::isfinite(resolution) || resolution <= 0)
        throw detail::ParameterError("Invalid tuning histogram resolution");
    const auto size = std::ceil(1 / resolution);
    if (!std::isfinite(size) || size >= static_cast<double>(SIZE_MAX))
        throw std::length_error("Source tuning histogram exceeds native address space");
    return static_cast<std::size_t>(size);
}
std::size_t tuning_bin(double frequency, std::size_t bins, std::size_t bpo) {
    double r = static_cast<double>(bpo) * std::log2(frequency / (440. / 16));
    r -= std::floor(r);
    if (r >= .5)
        r -= 1;
    return std::min(bins - 1, static_cast<std::size_t>(std::floor((r + .5) * static_cast<double>(bins))));
}
} // namespace
double pitch_tuning(std::span<const double> frequencies, double resolution, std::size_t bpo) {
    const auto bins = tuning_bin_count(resolution);
    std::vector<double> counts(bins);
    bool any = false;
    for (double f : frequencies)
        if (f > 0) {
            any = true;
            if (std::isfinite(f))
                ++counts[tuning_bin(f, bins, bpo)];
        }
    return any ? -.5 + static_cast<double>(detail::argmax(std::span<const double>(counts))) / static_cast<double>(bins)
               : 0.;
}
template <class T>
double estimate_tuning(const Matrix<T> &spectrum, double sr, std::optional<std::size_t> nfft, double resolution,
                       std::size_t bins_per_octave) {
    return estimate_tuning(std::span<const Matrix<T>>(&spectrum, 1), sr, nfft, resolution, bins_per_octave);
}
#define MIR_INSTANTIATE(T)                                                                                             \
    template PiptrackResult<T> piptrack(const Matrix<T> &, const PiptrackConfig &);                                    \
    template PiptrackResult<T> piptrack(std::span<const T>, const StftConfig &, const PiptrackConfig &);               \
    template double estimate_tuning(const Matrix<T> &, double, std::optional<std::size_t>, double, std::size_t);
MIR_INSTANTIATE(float)
MIR_INSTANTIATE(double)
#undef MIR_INSTANTIATE
} // namespace mir_librosa_ports
