// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once
#include <dsp_kernels/fourier_backend.h>
#include <dsp_kernels/resampling_window.h>
#include <cmath>
#include <vector>

namespace desktop_resampling::soxr_detail {
struct Quality {
    double bits, passband, attenuation;
    bool double_core, quick;
};
Quality quality(dsp_kernels::SoxrQuality) noexcept;
double bessel_i0(double);
double kaiser_beta(double attenuation, double transition);
struct LowpassDesign {
    std::size_t taps;
    double cutoff, beta;
};
LowpassDesign lowpass_design(const Quality &, std::size_t stage_count) noexcept;
std::vector<double> design_lowpass(LowpassDesign);
std::span<const double> half_coefficients(double attenuation);
std::size_t dft_length(std::size_t taps);
template <class T> void halfband(std::span<const T>, std::span<const double>, std::span<T>) noexcept;

struct DftStorage {
    std::size_t state_bytes, coefficient_bytes;
};

template <class T> class DftDecimator {
    dsp_kernels::PreparedFourierBackend forward_, inverse_;
    std::vector<T> input_, filter_, transformed_, output_;
    std::size_t fft_size_ = 0, advance_ = 0, preload_ = 0;

    void load(std::span<const T>, std::size_t) noexcept;
    void multiply() noexcept;
    bool block(std::span<const T>, std::size_t) noexcept;

  public:
    bool prepare(std::span<const double>, const dsp_kernels::FourierBackendFactory &);
    static bool query(std::size_t taps, const dsp_kernels::FourierBackendFactory &, DftStorage &) noexcept;
    DftStorage resources() const noexcept;
    bool process(std::span<const T>, std::span<T>) noexcept;
};
} // namespace desktop_resampling::soxr_detail
