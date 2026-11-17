// SPDX-License-Identifier: ISC
#pragma once
#include "array.h"
#include "fft.h"
namespace mir_librosa_ports::detail {
template <class T> std::vector<T> resample_cqt(std::span<const T>, std::size_t factor, const CqtConfig &, bool scale);

struct WaveletGeometry {
    std::vector<double> frequencies, alpha, lengths;
    double cutoff;
};
WaveletGeometry wavelet_geometry(const CqtConfig &);
std::vector<double> wavelet_lengths(std::span<const double> freqs, std::span<const double> alpha, double sr,
                                    double filter_scale);
double window_bandwidth(const Window &);
std::size_t early_downsample_count(double nyquist, double cutoff, std::size_t hop, std::size_t octaves);
struct WaveletBasis {
    Matrix<std::complex<float>> rows;
    std::size_t n_fft;
};
WaveletBasis wavelet_basis(std::span<const double> freqs, std::span<const double> alpha, double sr, const CqtConfig &,
                           std::size_t minimum_fft = 0);
struct CqtTrace {
    std::size_t n_bins = 0;
    std::int64_t early_factor = 1;
    bool numeric = false;
    std::vector<std::int64_t> selected_bins, fft_lengths;
    std::vector<Matrix<std::uint8_t>> support;
    std::vector<std::int64_t> hops;
    std::vector<double> sample_rates;
    std::vector<FeatureMatrix> audio, basis;
};
CqtConfig chroma_cqt_source_config(const ChromaCqtConfig &);
template <class T> Matrix<std::complex<T>> cqt_observed(std::span<const T>, const CqtConfig &, CqtTrace *);
template <class T>
Matrix<std::complex<T>> cqt_response(std::span<const T>, std::size_t, std::size_t, const Matrix<std::complex<T>> &,
                                     const CqtConfig &);
} // namespace mir_librosa_ports::detail
