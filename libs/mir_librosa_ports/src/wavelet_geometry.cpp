// SPDX-License-Identifier: ISC
#include "cqt_internal.h"
#include <numeric>
namespace mir_librosa_ports::detail {
namespace {
std::vector<double> relative_bandwidth(const std::vector<double> &frequencies, std::size_t bpo) {
    std::vector<double> alpha(frequencies.size());
    if (frequencies.size() == 1) {
        const double r = std::pow(2., 2. / static_cast<double>(bpo));
        alpha[0] = (r - 1) / (r + 1);
        return alpha;
    }
    std::vector<double> logf;
    for (double f : frequencies)
        logf.push_back(std::log2(f));
    for (std::size_t k = 0; k < frequencies.size(); ++k) {
        const auto previous = k == 0 ? 0 : k - 1, next = k + 1 == frequencies.size() ? k : k + 1;
        const double denominator = static_cast<double>(next - previous),
                     b = denominator / (logf[next] - logf[previous]);
        const double r = std::pow(2., 2 / b);
        alpha[k] = (r - 1) / (r + 1);
    }
    return alpha;
}
} // namespace
namespace {
std::optional<double> cached_bandwidth(const Window &window) {
    if (window.generator || window.explicit_coefficients || !window.coefficients.empty() ||
        !window.parameters.empty() || !window.arguments.empty())
        return {};
    if (window.name == "hann")
        return 1.50018310546875;
    if (window.name == "hamming")
        return 1.3629455320350348;
    if (window.name == "blackman")
        return 1.7269681554262326;
    if (window.name == "boxcar" || window.name == "ones")
        return 1;
    return {};
}
} // namespace
double window_bandwidth(const Window &window) {
    if (window.explicit_coefficients || !window.coefficients.empty())
        throw WindowError("TypeError", "Source explicit window vector is unhashable for CQT bandwidth");
    if (const auto cached = cached_bandwidth(window))
        return *cached;
    const auto values = get_window(window, 1000);
    double sum = 0, squares = 0;
    for (double value : values) {
        sum += value;
        squares += value * value;
    }
    return 1000 * squares / (sum * sum);
}
std::vector<double> wavelet_lengths(std::span<const double> frequencies, std::span<const double> alpha, double sr,
                                    double filter_scale) {
    std::vector<double> lengths(frequencies.size());
    for (std::size_t k = 0; k < frequencies.size(); ++k)
        lengths[k] = filter_scale / alpha[k] * sr / frequencies[k];
    return lengths;
}
namespace {
std::vector<double> wavelet_frequencies(const CqtConfig &c) {
    const auto count = c.n_bins.value_or(static_cast<std::size_t>(
        std::ceil(static_cast<double>(c.bins_per_octave) * (std::log2(c.sr) - std::log2(c.fmin)))));
    if (!count)
        throw ParameterError("Empty source wavelet bank");
    std::vector<double> out(count);
    for (std::size_t k = 0; k < count; ++k)
        out[k] = c.fmin * std::pow(2., static_cast<double>(k) / static_cast<double>(c.bins_per_octave));
    return out;
}
double filter_cutoff(const WaveletGeometry &g, double bandwidth, double scale) {
    double cutoff = 0;
    for (std::size_t k = 0; k < g.frequencies.size(); ++k)
        cutoff = std::max(cutoff, g.frequencies[k] * (1 + .5 * bandwidth * g.alpha[k] / scale));
    return cutoff;
}
std::size_t clipped_wavelet_count(const std::vector<double> &frequencies, const CqtConfig &c, double bandwidth) {
    double maximum = 0;
    for (std::size_t k = 0; k < frequencies.size(); ++k) {
        const auto previous = k ? k - 1 : 0, next = k ? k : 1;
        const double difference = std::log2(frequencies[next]) - std::log2(frequencies[previous]);
        const double ratio = std::pow(2., 2 * difference), alpha = (ratio - 1) / (ratio + 1);
        maximum = std::max(maximum, frequencies[k] * (1 + .5 * bandwidth * alpha / c.filter_scale));
        if (maximum >= c.sr / 2)
            return k;
    }
    return frequencies.size();
}
void clip_wavelets(WaveletGeometry &g, const CqtConfig &c, double bandwidth) {
    if (c.n_bins) {
        if (g.cutoff > c.sr / 2)
            throw ParameterError("Wavelet basis exceeds Nyquist frequency");
        return;
    }
    g.frequencies.resize(clipped_wavelet_count(g.frequencies, c, bandwidth));
    if (g.frequencies.empty())
        throw ParameterError("Empty source wavelet bank after Nyquist clipping");
    g.alpha = relative_bandwidth(g.frequencies, c.bins_per_octave);
    g.cutoff = filter_cutoff(g, bandwidth, c.filter_scale);
}
} // namespace
WaveletGeometry wavelet_geometry(const CqtConfig &c) {
    if (c.filter_scale <= 0 || c.fmin >= c.sr / 2 || c.fmin <= 0 || !c.bins_per_octave)
        throw ParameterError("Invalid wavelet source parameters");
    WaveletGeometry out;
    out.frequencies = wavelet_frequencies(c);
    out.alpha = relative_bandwidth(out.frequencies, c.bins_per_octave);
    auto source_window = c.window;
    source_window.fourier = c.fourier;
    const auto bandwidth = window_bandwidth(source_window);
    out.cutoff = filter_cutoff(out, bandwidth, c.filter_scale);
    clip_wavelets(out, c, bandwidth);
    out.lengths = wavelet_lengths(out.frequencies, out.alpha, c.sr, c.filter_scale);
    return out;
}
std::size_t early_downsample_count(double nyquist, double cutoff, std::size_t hop, std::size_t octaves) {
    const auto count1 = std::max(0., std::ceil(std::log2(nyquist / cutoff)) - 2);
    std::size_t twos = 0;
    while (hop && hop % 2 == 0) {
        ++twos;
        hop /= 2;
    }
    const auto count2 = twos + 1 > octaves ? twos + 1 - octaves : 0;
    return std::min(static_cast<std::size_t>(count1), count2);
}
} // namespace mir_librosa_ports::detail
