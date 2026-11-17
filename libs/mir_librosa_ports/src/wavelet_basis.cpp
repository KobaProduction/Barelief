// SPDX-License-Identifier: ISC
#include "cqt_internal.h"
#include "numpy_window.h"
#include <numbers>
namespace mir_librosa_ports::detail {
namespace {
std::vector<std::complex<double>> wavelet(double length, double frequency, double sr, const Window &window,
                                          const FourierService &fourier) {
    const double begin = std::floor(-length / 2), end = std::floor(length / 2);
    const auto count = static_cast<std::size_t>(end - begin);
    auto source_window = window;
    source_window.fourier = fourier;
    const auto win = get_window(source_window, count);
    std::vector<std::complex<double>> out(count);
    for (std::size_t k = 0; k < count; ++k) {
        out[k] = std::polar(1., (begin + static_cast<double>(k)) * 2 * std::numbers::pi * frequency / sr) * win[k];
    }
    return out;
}
double norm_accumulate(double total, double magnitude, double norm) {
    if (norm == std::numeric_limits<double>::infinity())
        return std::max(total, magnitude);
    if (norm == -std::numeric_limits<double>::infinity())
        return std::min(total, magnitude);
    return total + (norm == 0 ? static_cast<double>(magnitude > 0) : std::pow(magnitude, norm));
}
void normalize_wavelet(std::vector<std::complex<double>> &values, std::optional<double> norm) {
    if (!norm)
        return;
    double total = *norm == -std::numeric_limits<double>::infinity() ? std::numeric_limits<double>::infinity() : 0;
    for (const auto &value : values)
        total = norm_accumulate(total, std::abs(value), *norm);
    if (*norm > 0 && std::isfinite(*norm))
        total = std::pow(total, 1 / *norm);
    if (total < std::numeric_limits<double>::min())
        total = 1;
    for (auto &value : values)
        value /= total;
}
std::vector<std::complex<float>> padded_basis(double length, double frequency, double sr, std::size_t nfft,
                                              std::size_t padded_length, const CqtConfig &config) {
    auto sig = wavelet(length, frequency, sr, config.window, config.fourier);
    normalize_wavelet(sig, config.norm);
    if (sig.size() > nfft)
        throw ParameterError("Source basis exceeds padded FFT length");
    std::vector<std::complex<float>> result(nfft);
    const auto left = (padded_length - sig.size()) / 2;
    for (std::size_t k = 0; k < sig.size(); ++k)
        result[left + k] = static_cast<std::complex<float>>(sig[k]);
    for (auto &value : result)
        value = static_cast<std::complex<float>>(static_cast<std::complex<double>>(value) *
                                                 (length / static_cast<double>(nfft)));
    return result;
}
float sparsity_threshold(std::vector<float> sorted, float sum, double quantile) {
    std::sort(sorted.begin(), sorted.end());
    float cumulative = 0;
    for (float value : sorted) {
        cumulative += value / sum;
        if (!(cumulative < quantile))
            return value;
    }
    return sorted.front();
}
void sparsify(std::vector<std::complex<float>> &row, double quantile) {
    std::vector<float> magnitudes;
    for (auto value : row)
        magnitudes.push_back(std::abs(value));
    const auto sum = window_pairwise_sum<float>(magnitudes);
    const auto threshold = sparsity_threshold(magnitudes, sum, quantile);
    for (std::size_t k = 0; k < row.size(); ++k)
        if (magnitudes[k] < threshold)
            row[k] = 0;
}
} // namespace
WaveletBasis wavelet_basis(std::span<const double> frequencies, std::span<const double> alpha, double sr,
                           const CqtConfig &config, std::size_t minimum_fft) {
    if (config.sparsity < 0 || config.sparsity >= 1)
        throw ParameterError("Sparsity quantile must lie in[0,1)");
    const auto lengths = wavelet_lengths(frequencies, alpha, sr, config.filter_scale);
    const auto nfft =
        static_cast<std::size_t>(std::pow(2., std::ceil(std::log2(*std::max_element(lengths.begin(), lengths.end())))));
    const auto actual_fft = std::max(nfft, minimum_fft);
    WaveletBasis out{{}, actual_fft};
    out.rows.reserve(frequencies.size());
    for (std::size_t k = 0; k < frequencies.size(); ++k) {
        auto basis = padded_basis(lengths[k], frequencies[k], sr, actual_fft, nfft, config);
        auto transformed = service(config.fourier).fft(std::span<const std::complex<float>>(basis));
        transformed.resize(1 + actual_fft / 2);
        sparsify(transformed, config.sparsity);
        out.rows.push_back(std::move(transformed));
    }
    return out;
}
} // namespace mir_librosa_ports::detail
