// SPDX-License-Identifier: ISC
#pragma once
#include "array.h"
namespace mir_librosa_ports::detail {
struct YinGeometry {
    std::size_t minimum, maximum;
};
YinGeometry yin_geometry(const YinConfig &);
inline constexpr std::size_t pyin_state_capacity = std::size_t(std::numeric_limits<std::uint16_t>::max()) + 1;
std::size_t pyin_transition_width(const PyinConfig &, std::size_t pitch_bins, std::size_t bins_per_semitone);
struct YinSelection {
    std::vector<std::uint8_t> trough, threshold_trough;
    std::size_t global_minimum = 0, selected = 0;
    bool fallback = false;
};
std::size_t select_yin_period(std::span<const double>, double threshold, YinSelection *diagnostic = nullptr);
template <class T> PyinResult pyin_observed(std::span<const T>, const PyinConfig &, std::vector<std::uint16_t> *);
template <class T> Matrix<double> cmnd(const Matrix<T> &, YinGeometry, const FourierService &);
Matrix<double> interpolation(const Matrix<double> &);
double beta_cdf(double x, double a, double b);
Matrix<double> pyin_observations(const Matrix<double> &, const Matrix<double> &, const PyinConfig &, YinGeometry,
                                 std::size_t, std::size_t, std::vector<double> &);
Matrix<double> pyin_transition(const PyinConfig &, std::size_t, std::size_t);
std::vector<std::uint16_t> decode_pyin(const Matrix<double> &, const Matrix<double> &, std::optional<double>);
} // namespace mir_librosa_ports::detail
