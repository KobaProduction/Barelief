#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace signal_contracts::streaming_rhythm_profile {
enum class TempoRefinementMode { PreliminaryOnly, RefineWhenReady, RefineWhenNeeded };
inline constexpr std::uint32_t source_rate_hz=48000;
inline constexpr std::uint32_t analysis_rate_hz=36000;
inline constexpr std::uint32_t fft_size=4096;
inline constexpr std::uint32_t hop_samples=600;
inline constexpr std::uint32_t feature_rate_fps=analysis_rate_hz/hop_samples;
inline constexpr std::uint32_t feature_bins=96;
inline constexpr std::uint32_t rms_block_samples=source_rate_hz/feature_rate_fps;
inline constexpr std::size_t rms_history_blocks=720;
inline constexpr std::string_view window_function="hann";
inline constexpr bool periodic_window=true;
static_assert(analysis_rate_hz%hop_samples==0 && source_rate_hz%feature_rate_fps==0);
constexpr std::uint64_t complete_analysis_windows(std::uint64_t samples) noexcept {
    return samples<fft_size?0:1+(samples-fft_size)/hop_samples;
}
}
