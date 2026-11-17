// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "array.h"
#include <dsp_kernels/order_statistics.h>
#include <dsp_kernels/temporal_window.h>
namespace mir_librosa_ports {
namespace {
template <class T> T median_filtered(const std::vector<T> &row, std::size_t index, std::span<T> scratch) {
    const auto origin = static_cast<std::ptrdiff_t>(index) - static_cast<std::ptrdiff_t>(scratch.size() / 2);
    for (std::size_t k = 0; k < scratch.size(); ++k)
        scratch[k] = dsp_kernels::boundary_sample(std::span<const T>(row), origin + static_cast<std::ptrdiff_t>(k),
                                                  dsp_kernels::TemporalPadding::Symmetric);
    // ndimage takes the upper rank for an even footprint. NaN has no defined
    // upstream selection order; the shared selector avoids an invalid comparator.
    return dsp_kernels::median_in_place(scratch, dsp_kernels::EvenMedian::Upper, true);
}
template <class T> Matrix<T> median_axis(const Matrix<T> &x, std::size_t size, bool vertical) {
    if (!size)
        throw detail::ParameterError("Median footprint has zero size");
    auto out = vertical ? detail::transpose(x) : x;
    if (detail::columns(out) == 0)
        throw detail::ParameterError("Cannot filter an empty source axis");
    std::vector<T> scratch(size);
    for (auto &row : out) {
        const auto input = row;
        for (std::size_t n = 0; n < row.size(); ++n)
            row[n] = median_filtered(input, n, std::span<T>(scratch));
    }
    return vertical ? detail::transpose(out) : out;
}
template <class T> T soft_mask(T x, T reference, double power, bool split) {
    if (x < 0 || reference < 0)
        throw detail::ParameterError("X and X_ref must be nonnegative");
    const T z = std::max(x, reference);
    if (z < std::numeric_limits<T>::min())
        return split ? T(.5) : T(0);
    const T a = static_cast<T>(std::pow(x / z, static_cast<T>(power))),
            b = static_cast<T>(std::pow(reference / z, static_cast<T>(power)));
    return a / (a + b);
}
template <class T> void masks(HpssResult<T> &out, const Matrix<T> &h, const Matrix<T> &p, const HpssConfig &config) {
    const bool split = config.harmonic_margin == 1 && config.percussive_margin == 1;
    for (std::size_t k = 0; k < h.size(); ++k)
        for (std::size_t n = 0; n < h[k].size(); ++n) {
            out.harmonic[k][n] = soft_mask(h[k][n], static_cast<T>(p[k][n] * static_cast<T>(config.harmonic_margin)),
                                           config.power, split);
            out.percussive[k][n] = soft_mask(
                p[k][n], static_cast<T>(h[k][n] * static_cast<T>(config.percussive_margin)), config.power, split);
        }
}
template <class T>
void boolean_masks(HpssResult<T> &out, const Matrix<T> &h, const Matrix<T> &p, const HpssConfig &config) {
    out.harmonic_boolean_mask = detail::zeros<std::uint8_t>(h.size(), detail::columns(h));
    out.percussive_boolean_mask = out.harmonic_boolean_mask;
    for (std::size_t k = 0; k < h.size(); ++k)
        for (std::size_t n = 0; n < h[k].size(); ++n) {
            out.harmonic_boolean_mask[k][n] =
                h[k][n] > static_cast<T>(p[k][n] * static_cast<T>(config.harmonic_margin));
            out.percussive_boolean_mask[k][n] =
                p[k][n] > static_cast<T>(h[k][n] * static_cast<T>(config.percussive_margin));
            out.harmonic[k][n] = static_cast<T>(out.harmonic_boolean_mask[k][n]);
            out.percussive[k][n] = static_cast<T>(out.percussive_boolean_mask[k][n]);
        }
}
template <class T> void multiply(Matrix<T> &mask, const Matrix<T> &input) {
    for (std::size_t k = 0; k < input.size(); ++k)
        for (std::size_t n = 0; n < input[k].size(); ++n)
            mask[k][n] *= input[k][n];
}
} // namespace
template <class T> HpssResult<T> hpss(const Matrix<T> &x, const HpssConfig &config) {
    const auto cols = detail::columns(x);
    if (config.harmonic_margin < 1 || config.percussive_margin < 1)
        throw detail::ParameterError("Margins must be >=1");
    if (config.power <= 0)
        throw detail::ParameterError("Power must be strictly positive");
    const auto h = median_axis(x, config.harmonic_kernel, false), p = median_axis(x, config.percussive_kernel, true);
    HpssResult<T> out{detail::zeros<T>(x.size(), cols), detail::zeros<T>(x.size(), cols), {}, {}};
    if (std::isfinite(config.power))
        masks(out, h, p, config);
    else
        boolean_masks(out, h, p, config);
    if (!config.mask) {
        multiply(out.harmonic, x);
        multiply(out.percussive, x);
    }
    return out;
}
namespace {
template <class T>
Matrix<std::complex<T>> restore_phase(const Matrix<T> &values, const Matrix<std::complex<T>> &input, bool mask) {
    auto out = detail::zeros<std::complex<T>>(input.size(), detail::columns(input));
    for (std::size_t k = 0; k < input.size(); ++k)
        for (std::size_t n = 0; n < input[k].size(); ++n) {
            const auto mag = std::abs(input[k][n]);
            const auto phase = mag == 0 ? std::complex<T>(1, 0) : input[k][n] / mag;
            out[k][n] = mask ? std::complex<T>(values[k][n], 0) : values[k][n] * phase;
        }
    return out;
}
} // namespace
template <class T> HpssResult<std::complex<T>> hpss(const Matrix<std::complex<T>> &x, const HpssConfig &config) {
    const auto separated = hpss(detail::magnitude(x), config);
    return {restore_phase(separated.harmonic, x, config.mask), restore_phase(separated.percussive, x, config.mask),
            separated.harmonic_boolean_mask, separated.percussive_boolean_mask};
}
template HpssResult<float> hpss(const Matrix<float> &, const HpssConfig &);
template HpssResult<double> hpss(const Matrix<double> &, const HpssConfig &);
template HpssResult<std::complex<float>> hpss(const Matrix<std::complex<float>> &, const HpssConfig &);
template HpssResult<std::complex<double>> hpss(const Matrix<std::complex<double>> &, const HpssConfig &);
} // namespace mir_librosa_ports
