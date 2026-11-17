// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "pitch_internal.h"
#include "fft.h"
namespace mir_librosa_ports::detail {
YinGeometry yin_geometry(const YinConfig &c) {
    if (c.fmax > c.sr / 2 || c.fmin >= c.fmax || c.fmin <= 0)
        throw ParameterError("Require 0<fmin<fmax<=sr/2");
    if (c.frame_length <= 1 || c.sr / c.fmin >= static_cast<double>(c.frame_length - 1))
        throw ParameterError("fmin is too small for frame_length");
    const double low = std::floor(c.sr / c.fmax), high = std::ceil(c.sr / c.fmin);
    const auto bound = std::ldexp(1., std::numeric_limits<std::size_t>::digits);
    if (!std::isfinite(low) || !std::isfinite(high) || low < 0 || high < low || high >= bound)
        throw ParameterError("Cannot convert period bounds to source integer");
    return {static_cast<std::size_t>(low), std::min(static_cast<std::size_t>(high), c.frame_length - 1)};
}
namespace {
template <class T> std::vector<T> autocorrelation(const std::vector<T> &x, const FourierService &fourier) {
    std::vector<T> padded(next_fast_len(2 * x.size() - 1));
    std::copy(x.begin(), x.end(), padded.begin());
    auto power = service(fourier).rfft(std::span<const T>(padded));
    for (auto &v : power)
        v = std::complex<T>(v.real() * v.real() + v.imag() * v.imag(), 0);
    return service(fourier).irfft(std::span<const std::complex<T>>(power), padded.size());
}
template <class T> std::vector<T> differences(const std::vector<T> &x, const std::vector<T> &acf, YinGeometry g) {
    std::vector<T> values(g.maximum + 1);
    T energy = 0;
    for (std::size_t lag = 1; lag <= g.maximum; ++lag) {
        energy += x[lag - 1] * x[lag - 1];
        values[lag] = 2 * (acf[0] - acf[lag]) - energy;
    }
    return values;
}
template <class T>
std::vector<double> normalized_difference(const std::vector<T> &x, YinGeometry g, const FourierService &fourier) {
    const auto diff = differences(x, autocorrelation(x, fourier), g);
    std::vector<double> out(g.maximum - g.minimum + 1);
    T cumulative = 0;
    for (std::size_t lag = 1; lag <= g.maximum; ++lag) {
        cumulative += diff[lag];
        if (lag >= g.minimum)
            out[lag - g.minimum] = diff[lag] / (static_cast<double>(cumulative) / static_cast<double>(lag) +
                                                std::numeric_limits<double>::min());
    }
    return out;
}
} // namespace
template <class T> Matrix<double> cmnd(const Matrix<T> &frames, YinGeometry g, const FourierService &fourier) {
    if (g.minimum == 0 || g.maximum < g.minimum)
        throw ParameterError("Empty or zero source YIN period axis");
    auto result = zeros<double>(g.maximum - g.minimum + 1, columns(frames));
    for (std::size_t n = 0; n < columns(frames); ++n) {
        const auto values = normalized_difference(column(frames, n), g, fourier);
        for (std::size_t k = 0; k < values.size(); ++k)
            result[k][n] = values[k];
    }
    return result;
}
Matrix<double> interpolation(const Matrix<double> &x) {
    auto result = zeros<double>(x.size(), columns(x));
    for (std::size_t k = 1; k + 1 < x.size(); ++k)
        for (std::size_t n = 0; n < x[k].size(); ++n)
            result[k][n] = shift(x[k - 1][n], x[k][n], x[k + 1][n]);
    return result;
}
template Matrix<double> cmnd(const Matrix<float> &, YinGeometry, const FourierService &);
template Matrix<double> cmnd(const Matrix<double> &, YinGeometry, const FourierService &);
} // namespace mir_librosa_ports::detail
namespace mir_librosa_ports {
namespace detail {
namespace {
std::size_t threshold_period(std::span<const double> values, double threshold, YinSelection *diagnostic) {
    std::size_t selected = values.size();
    if (diagnostic) {
        diagnostic->trough.resize(values.size());
        diagnostic->threshold_trough.resize(values.size());
    }
    for (std::size_t k = 0; k < values.size(); ++k) {
        const bool trough = localmin(values, k), qualified = trough && values[k] < threshold;
        if (qualified && selected == values.size())
            selected = k;
        if (diagnostic) {
            diagnostic->trough[k] = trough;
            diagnostic->threshold_trough[k] = qualified;
        }
    }
    return selected;
}
} // namespace
std::size_t select_yin_period(std::span<const double> values, double threshold, YinSelection *diagnostic) {
    if (values.size() < 2)
        throw ParameterError("Source YIN needs two period bins for trough endpoint");
    auto selected = threshold_period(values, threshold, diagnostic);
    const bool fallback = selected == values.size();
    const auto minimum = (fallback || diagnostic) ? argmin(values) : 0;
    if (fallback)
        selected = minimum;
    if (diagnostic) {
        diagnostic->global_minimum = minimum;
        diagnostic->selected = selected;
        diagnostic->fallback = fallback;
    }
    return selected;
}
} // namespace detail
std::size_t yin_frame_columns(std::size_t samples, const YinConfig &config) {
    detail::yin_geometry(config);
    return frame_columns(samples, config);
}

template <class T> std::vector<double> yin(std::span<const T> y, const YinConfig &config) {
    const auto geometry = detail::yin_geometry(config);
    const auto difference = detail::cmnd(frame(y, config), geometry, config.fourier),
               shifts = detail::interpolation(difference);
    std::vector<double> result(detail::columns(difference));
    for (std::size_t n = 0; n < result.size(); ++n) {
        const auto period = detail::select_yin_period(detail::column(difference, n), config.trough_threshold);
        result[n] = config.sr / (static_cast<double>(geometry.minimum + period) + shifts[period][n]);
    }
    return result;
}
template std::vector<double> yin(std::span<const float>, const YinConfig &);
template std::vector<double> yin(std::span<const double>, const YinConfig &);
} // namespace mir_librosa_ports
