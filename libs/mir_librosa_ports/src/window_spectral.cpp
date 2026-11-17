// SPDX-License-Identifier: BSD-3-Clause
// Source adaptation: SciPy1.18.1 signal.windows Chebyshev/Taylor/KBD closure.
#include "window_internal.h"
#include "fft.h"
#include <numbers>
#include <numeric>
namespace mir_librosa_ports::detail {
namespace {
double chebyshev_coefficient(double x, double order, std::size_t length) {
    if (x > 1)
        return std::cosh(order * std::acosh(x));
    if (x < -1)
        return (length % 2 ? 1. : -1.) * std::cosh(order * std::acosh(-x));
    if (std::abs(x) <= 1)
        return std::cos(order * std::acos(x));
    return 0;
}
std::vector<std::complex<double>> chebyshev_spectrum(const Window &w, std::size_t length) {
    const auto attenuation = window_number(w, 0, 0), order = static_cast<double>(length) - 1;
    const auto amplitude = std::pow(10., std::abs(attenuation) / 20);
    if (std::isinf(amplitude) && std::isfinite(attenuation))
        throw WindowError("OverflowError", "Source Chebyshev attenuation exponent overflow");
    const auto beta = std::cosh(std::acosh(amplitude) / order);
    std::vector<std::complex<double>> result(length);
    for (std::size_t k = 0; k < length; ++k) {
        const auto phase = std::numbers::pi * static_cast<double>(k) / static_cast<double>(length);
        const auto value = chebyshev_coefficient(beta * std::cos(phase), order, length);
        result[k] = length % 2 ? std::complex<double>(value, 0) : value * std::exp(std::complex<double>(0, phase));
    }
    return result;
}
std::vector<double> chebyshev_order(const std::vector<std::complex<double>> &transformed) {
    const auto length = transformed.size(), half = length / 2;
    std::vector<double> out;
    out.reserve(length);
    for (std::size_t k = half; k > 0; --k)
        out.push_back(transformed[k].real());
    const auto begin = length % 2 ? 0 : 1;
    for (std::size_t k = begin; k <= half; ++k)
        out.push_back(transformed[k].real());
    return out;
}
std::vector<double> taylor_coefficients(std::size_t nbar, double sll) {
    const auto a = std::acosh(std::pow(10., sll / 20)) / std::numbers::pi;
    const double nb = static_cast<double>(nbar), s2 = nb * nb / (a * a + (nb - .5) * (nb - .5));
    std::vector<double> coefficients(nbar - 1);
    for (std::size_t i = 0; i < coefficients.size(); ++i) {
        const auto m = static_cast<double>(i + 1);
        double numerator = i % 2 ? -1. : 1., denominator = 2;
        for (std::size_t j = 0; j < coefficients.size(); ++j) {
            const auto k = static_cast<double>(j + 1);
            numerator *= 1 - m * m / s2 / (a * a + (k - .5) * (k - .5));
            if (i != j)
                denominator *= 1 - m * m / (k * k);
        }
        coefficients[i] = numerator / denominator;
    }
    return coefficients;
}
double taylor_at(std::span<const double> coefficients, double n, double length) {
    double sum = 0;
    for (std::size_t k = 0; k < coefficients.size(); ++k)
        sum += coefficients[k] *
               std::cos(2 * std::numbers::pi * static_cast<double>(k + 1) * (n - length / 2 + .5) / length);
    return 1 + 2 * sum;
}
} // namespace
std::vector<double> chebyshev_window(const Window &w, std::size_t length) {
    const auto spectrum = chebyshev_spectrum(w, length);
    auto out = chebyshev_order(service(w.fourier).fft(std::span<const std::complex<double>>(spectrum)));
    const auto maximum = *std::max_element(out.begin(), out.end());
    for (auto &value : out)
        value /= maximum;
    return out;
}
std::vector<double> taylor_window(const Window &w, std::size_t length) {
    const auto nbar = window_integer(w, 0, 4);
    if (nbar < 1)
        throw WindowError("ValueError", "Source Taylor window requires positive nbar");
    const auto coefficients = taylor_coefficients(static_cast<std::size_t>(nbar), window_number(w, 1, 30));
    const auto size = static_cast<double>(length),
               scale = window_number(w, 2, 1) != 0 ? 1 / taylor_at(coefficients, (size - 1) / 2, size) : 1.;
    std::vector<double> out(length);
    for (std::size_t k = 0; k < length; ++k)
        out[k] = taylor_at(coefficients, static_cast<double>(k), size) * scale;
    return out;
}
std::vector<double> kbd_window(const Window &w, std::size_t length, bool periodic) {
    if (periodic)
        throw WindowError("ValueError", "Kaiser-Bessel Derived source windows require symmetric shapes");
    if (length % 2)
        throw WindowError("ValueError", "Kaiser-Bessel Derived source windows require even length");
    Window kaiser;
    kaiser.name = "kaiser";
    kaiser.parameters = {window_number(w, 0, 0)};
    auto cumulative = get_window(kaiser, length / 2 + 1, false);
    std::partial_sum(cumulative.begin(), cumulative.end(), cumulative.begin());
    std::vector<double> out(length);
    for (std::size_t k = 0; k < length / 2; ++k)
        out[k] = out[length - 1 - k] = std::sqrt(cumulative[k] / cumulative.back());
    return out;
}
} // namespace mir_librosa_ports::detail
