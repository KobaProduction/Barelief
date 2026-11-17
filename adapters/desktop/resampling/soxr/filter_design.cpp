// SPDX-License-Identifier: LGPL-2.1-or-later
// Source adaptation: libsoxr filter.c, Rob Sykes Copyright(c)2007-16.
#include "internal.h"
#include "half_coefficients.h"
#include <algorithm>
#include <array>
#include <numbers>
namespace desktop_resampling::soxr_detail {
namespace {
constexpr std::array<std::array<double, 4>, 10> beta_coefficients{
    {{-6.784957e-10, 1.02856e-5, .1087556, -.8988365 + .001},
     {-6.897885e-10, 1.027433e-5, .10876, -.8994658 + .002},
     {-1.000683e-9, 1.030092e-5, .1087677, -.9007898 + .003},
     {-3.654474e-10, 1.040631e-5, .1087085, -.8977766 + .006},
     {8.106988e-9, 6.983091e-6, .1091387, -.9172048 + .015},
     {9.519571e-9, 7.272678e-6, .1090068, -.9140768 + .025},
     {-5.626821e-9, 1.342186e-5, .1083999, -.9065452 + .05},
     {-9.965946e-8, 5.073548e-5, .1040967, -.7672778 + .085},
     {1.604808e-7, -5.856462e-5, .1185998, -1.34824 + .1},
     {-1.511964e-7, 6.363034e-5, .1064627, -.9876665 + .18}}};
double beta_polynomial(std::size_t index, double attenuation) {
    const auto &c = beta_coefficients[index];
    return ((c[0] * attenuation + c[1]) * attenuation + c[2]) * attenuation + c[3];
}
std::size_t tap_count(double attenuation, double transition, double beta) {
    const double estimate = attenuation < 60
                                ? (attenuation - 7.95) / (2.285 * std::numbers::pi * 2)
                                : ((.0007528358 - 1.577737e-5 * beta) * beta + .6248022) * beta + .06186902;
    const auto count = static_cast<std::size_t>(std::ceil(estimate / transition + 1));
    return (count + 2) / 4 * 4 + 1;
}
std::vector<double> lowpass(std::size_t taps, double cutoff, double beta) {
    std::vector<double> coefficients(taps);
    const double m = static_cast<double>(taps - 1), mult = 1 / bessel_i0(beta), mult1 = 1 / (.5 * m + .5);
    for (std::size_t i = 0; i <= (taps - 1) / 2; ++i) {
        const double z = static_cast<double>(i) - .5 * m, x = z * std::numbers::pi, y = z * mult1;
        const double sinc = x != 0 ? std::sin(cutoff * x) / x : cutoff;
        coefficients[i] = sinc * bessel_i0(beta * std::sqrt(1 - y * y)) * mult;
        coefficients[taps - 1 - i] = coefficients[i];
    }
    return coefficients;
}
} // namespace
double kaiser_beta(double attenuation, double transition) {
    if (attenuation >= 60) {
        const double realm = std::log(transition / .0005) / std::log(2.);
        const int index = static_cast<int>(realm);
        const double b0 = beta_polynomial(static_cast<std::size_t>(std::clamp(index, 0, 9)), attenuation);
        const double b1 = beta_polynomial(static_cast<std::size_t>(std::clamp(index + 1, 0, 9)), attenuation);
        return b0 + (b1 - b0) * (realm - index);
    }
    if (attenuation > 50)
        return .1102 * (attenuation - 8.7);
    if (attenuation > 20.96)
        return .58417 * std::pow(attenuation - 20.96, .4) + .07886 * (attenuation - 20.96);
    return 0;
}
LowpassDesign lowpass_design(const Quality &quality, std::size_t stages) noexcept {
    const double attenuation = quality.attenuation + 20 * std::log10(static_cast<double>(stages));
    const double passband = quality.passband / 2, stopband = .5, transition = .5 * (stopband - passband),
                 cutoff = stopband - transition;
    const double beta = kaiser_beta(attenuation, transition * .5 / cutoff);
    return {tap_count(attenuation, transition, beta), cutoff, beta};
}
std::vector<double> design_lowpass(LowpassDesign design) {
    return lowpass(design.taps, design.cutoff, design.beta);
}
std::span<const double> half_coefficients(double attenuation) {
    if (attenuation <= 136.51)
        return half_8;
    if (attenuation <= 152.32)
        return half_9;
    if (attenuation <= 168.08)
        return half_10;
    if (attenuation <= 183.79)
        return half_11;
    if (attenuation <= 199.46)
        return half_12;
    return half_13;
}
} // namespace desktop_resampling::soxr_detail
