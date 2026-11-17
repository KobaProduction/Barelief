// SPDX-License-Identifier: BSD-3-Clause
// Adapted SciPy1.18.1 signal.windows source formulas; source_manifest.json.
#include <mir_librosa_ports/native.h>
#include "array.h"
#include "window_internal.h"
#include <dsp_kernels/window_math.h>
#include <array>
#include <numbers>
namespace mir_librosa_ports {
namespace {
double parameter(const Window &w, std::size_t index, double fallback) {
    return detail::window_number(w, index, fallback);
}
double named_cosine(std::string_view name, double x) {
    if (name == "hann" || name == "hanning")
        return .5 - .5 * std::cos(x);
    if (name == "hamming")
        return .54 - .46 * std::cos(x);
    if (name == "blackman")
        return dsp_kernels::cosine_sum_at_phase(x, std::array{.42, -.5, .08});
    if (name == "blackmanharris")
        return dsp_kernels::cosine_sum_at_phase(x, std::array{.35875, -.48829, .14128, -.01168});
    if (name == "nuttall")
        return dsp_kernels::cosine_sum_at_phase(x, std::array{.3635819, -.4891775, .1365995, -.0106411});
    if (name == "flattop")
        return dsp_kernels::cosine_sum_at_phase(x,
                                                std::array{.21557895, -.41663158, .277263158, -.083578947, .006947368});
    throw detail::ParameterError("Unknown cosine window");
}
bool is_cosine_sum(std::string_view name) {
    return name == "hann" || name == "hanning" || name == "hamming" || name == "blackman" || name == "blackmanharris" ||
           name == "nuttall" || name == "flattop";
}
double bessel0(double x) {
    if (std::isnan(x))
        return x;
    if (std::isinf(x) || std::abs(x) > 709.782712893384)
        return std::numeric_limits<double>::infinity();
    return std::cyl_bessel_i(0., std::abs(x));
}
double tukey_value(double a, double u, double position, double denominator) {
    if (a <= 0)
        return 1;
    if (a >= 1)
        return .5 - .5 * std::cos(2 * std::numbers::pi * position / denominator);
    if (u <= 1 - a)
        return 1;
    return .5 * (1 + std::cos(std::numbers::pi * (u - 1 + a) / a));
}
double shaped(const Window &w, double centered, double position, double denominator) {
    const double a = w.name == "exponential" ? 1 : parameter(w, 0, w.name == "tukey" ? .5 : 1), u = std::abs(centered);
    if (w.name == "kaiser")
        return bessel0(a * std::sqrt(std::max(0., 1 - centered * centered))) / bessel0(a);
    if (w.name == "gaussian")
        return std::exp(-.5 * std::pow(centered * denominator / (2 * a), 2));
    if (w.name == "general_gaussian")
        return std::exp(-.5 * std::pow(std::abs(centered * denominator / (2 * parameter(w, 1, 1))), 2 * a));
    if (w.name == "exponential")
        return std::exp(-std::abs(position - detail::window_argument(w, 0, {}).value_or(denominator / 2)) /
                        parameter(w, 1, 1));
    if (w.name == "tukey")
        return tukey_value(a, u, position, denominator);
    throw detail::ParameterError("Unknown parameterized window");
}
std::optional<double> geometric_window(std::string_view name, double n, double m, double a) {
    if (name == "ones" || name == "boxcar" || name == "rect" || name == "rectangular")
        return 1;
    if (name == "triang" || name == "triangle")
        return static_cast<std::size_t>(m) % 2 ? 1 - std::abs((n - (m - 1) / 2) / ((m + 1) / 2))
                                               : 1 - std::abs((n - (m - 1) / 2) / (m / 2));
    if (name == "bartlett")
        return 1 - a;
    if (name == "cosine")
        return std::sin(std::numbers::pi * (n + .5) / m);
    if (name == "bohman")
        return (1 - a) * std::cos(std::numbers::pi * a) + std::sin(std::numbers::pi * a) / std::numbers::pi;
    return {};
}
double secondary_window(const Window &w, double n, double den, double x, double u) {
    if (w.name == "barthann" || w.name == "bartlett_hann")
        return .62 - .48 * std::abs(n / den - .5) - .38 * std::cos(x);
    if (w.name == "parzen") {
        const auto position = std::abs((n - den / 2) / ((den + 1) / 2));
        return position <= .5 ? 1 - 6 * position * position + 6 * position * position * position
                              : 2 * std::pow(1 - position, 3);
    }
    if (w.name == "lanczos")
        return u == 0 ? 1 : std::sin(std::numbers::pi * u) / (std::numbers::pi * u);
    if (w.name == "general_cosine")
        return dsp_kernels::cosine_sum_at_phase(x - std::numbers::pi, w.parameters);
    if (w.name == "general_hamming")
        return parameter(w, 0, .54) - (1 - parameter(w, 0, .54)) * std::cos(x);
    return shaped(w, u, n, den);
}
double basic(const Window &w, std::size_t index, std::size_t size) {
    const double n = static_cast<double>(index), m = static_cast<double>(size), den = m - 1;
    const double x = 2 * std::numbers::pi * n / den, u = (n - den / 2) / (den / 2), a = std::abs(u);
    if (is_cosine_sum(w.name))
        return named_cosine(w.name, x);
    if (const auto value = geometric_window(w.name, n, m, a))
        return *value;
    return secondary_window(w, n, den, x, u);
}
} // namespace
namespace {
void window_edge_contract(const Window &w, bool periodic) {
    if (w.name == "exponential" && !periodic && detail::window_argument(w, 0, {}))
        throw WindowError("ValueError", "If sym==True, source center must be None");
}
std::optional<std::vector<double>> special_window(const Window &w, std::size_t length, std::size_t original,
                                                  bool periodic) {
    if (w.name == "kaiser_bessel_derived")
        return detail::kbd_window(w, original, periodic);
    window_edge_contract(w, periodic);
    if (original == 1)
        return std::vector<double>(1, 1);
    if (w.name == "tukey" && std::isnan(detail::window_number(w, 0, .5)))
        throw WindowError("ValueError", "Cannot convert source NaN Tukey width to integer");
    if (w.name == "chebwin")
        return detail::chebyshev_window(w, length);
    if (w.name == "dpss")
        return detail::dpss_window(w, length, original);
    if (w.name == "taylor")
        return detail::taylor_window(w, length);
    return {};
}
std::vector<double> evaluated_window(const detail::WindowSpec &spec, std::size_t size) {
    const auto length = size + static_cast<std::size_t>(spec.periodic);
    if (auto special = special_window(spec.window, length, size, spec.periodic)) {
        special->resize(size);
        return std::move(*special);
    }
    std::vector<double> out(size);
    for (std::size_t k = 0; k < size; ++k)
        out[k] = basic(spec.window, k, length);
    return out;
}
} // namespace
std::vector<double> get_window(const Window &w, std::size_t size, bool periodic) {
    if (w.complex_window || w.complex_generator) {
        (void)get_complex_window(w, size, periodic);
        throw WindowError("TypeError", "Source real FFT requires a real-valued window");
    }
    if (w.generator)
        return w.generator(size);
    if (w.explicit_coefficients || !w.coefficients.empty()) {
        if (w.coefficients.size() != size)
            throw detail::ParameterError("Window size mismatch");
        return w.coefficients;
    }
    const auto spec = detail::window_spec(w, size, periodic);
    if (spec.periodic && size == std::numeric_limits<std::size_t>::max())
        throw std::length_error("Window length overflow");
    return evaluated_window(spec, size);
}
std::vector<std::complex<double>> get_complex_window(const Window &w, std::size_t size, bool periodic) {
    if (w.complex_generator)
        return w.complex_generator(size);
    if (w.complex_window) {
        if (w.complex_values.size() != size)
            throw detail::ParameterError("Window size mismatch");
        return w.complex_values;
    }
    const auto values = get_window(w, size, periodic);
    return {values.begin(), values.end()};
}
} // namespace mir_librosa_ports
