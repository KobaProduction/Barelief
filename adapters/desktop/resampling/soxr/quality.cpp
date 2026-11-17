// SPDX-License-Identifier: LGPL-2.1-or-later
// Source math: libsoxr soxr_quality_spec and filter.c response approximations.
#include "internal.h"
#include <algorithm>
namespace desktop_resampling::soxr_detail {
namespace {
double sine_phi(double a) {
    return ((2.0517e-7 * a - 1.1303e-4) * a + .023154) * a + .55924;
}
double inverse_response(double attenuation) {
    const double phi = sine_phi(attenuation), power = std::log(.5) / std::log(std::sin(phi * .5));
    const double drop = std::exp(-3 * (std::log(10.) * .05)), s = drop > .5 ? 1 - drop : drop;
    const double x = std::asin(std::pow(s, 1 / power)) / phi;
    return drop > .5 ? x : 1 - x;
}
} // namespace
namespace {
double precision_bits(dsp_kernels::SoxrQuality kind) noexcept {
    using Profile = dsp_kernels::SoxrQuality;
    switch (kind) {
    case Profile::QQ:
        return 0;
    case Profile::LQ:
    case Profile::MQ:
        return 16;
    case Profile::HQ:
        return 20;
    case Profile::VHQ:
        return 28;
    }
    return 0;
}
} // namespace
Quality quality(dsp_kernels::SoxrQuality kind) noexcept {
    const double bits = precision_bits(kind);
    const bool low = kind == dsp_kernels::SoxrQuality::LQ;
    const double rejection = bits * 20 * std::log10(2.);
    const double passband = low ? 1385. / 2048 : 1 - .05 / (1 - inverse_response(rejection));
    return {bits, passband, (bits + 1) * 20 * std::log10(2.), bits > 20, bits == 0};
}
std::size_t dft_length(std::size_t taps) {
    const double d = std::log(static_cast<double>(taps)) / std::log(2.);
    const auto exponent = std::clamp(static_cast<int>(d + 2.77), 10, std::max(static_cast<int>(d + 1.77), 17));
    return std::size_t(1) << static_cast<unsigned>(exponent);
}
} // namespace desktop_resampling::soxr_detail
