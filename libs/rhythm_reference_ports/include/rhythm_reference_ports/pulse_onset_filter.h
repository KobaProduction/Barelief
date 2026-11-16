// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <span>

namespace rhythm_reference_ports {
inline constexpr float percival_source_frame_rate=44100.f/128.f;
// Resamples the source FIR impulse response in seconds and preserves DC gain.
// Zero requests the original 15 coefficients.
std::size_t pulse_onset_filter_taps(float frame_rate) noexcept;
bool pulse_onset_filter_coefficients(float frame_rate,std::span<float>) noexcept;
}
