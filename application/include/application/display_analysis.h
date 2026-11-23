#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace application::display_analysis {
enum class SpectrumProjection {
    Real, Imaginary, Phase, Magnitude, PeakAmplitude, Power, Psd, RmsAmplitude, BinPower,
    WindowScaledMagnitude
};

double note_frequency_hz(double midi, double a4_hz) noexcept;
std::optional<double> normalized_weight_fraction(std::span<const double> weights, std::size_t index) noexcept;
std::vector<SpectrumProjection> amplitude_spectrum_projections();
std::string_view spectrum_projection_name(SpectrumProjection value) noexcept;
}
