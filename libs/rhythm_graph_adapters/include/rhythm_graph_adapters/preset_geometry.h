// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace rhythm_graph_adapters::preset {
std::optional<std::vector<float>> essentia_window(std::size_t size);
std::optional<std::vector<float>> essentia_mel_weights(std::size_t bins,std::size_t bands,float low,float high);
std::optional<std::vector<float>> essentia_rayleigh(std::size_t count,float scale,bool normalized);
std::optional<std::vector<float>> aubio_window(std::size_t size);
std::optional<std::vector<float>> aubio_context_weights(std::size_t window,float rate,float preferred_bpm);
std::optional<std::vector<float>> aubio_default_context_weights();

enum class AubioDescriptor {Energy,FrequencyContent,Complex,Phase,WeightedPhase,
    ModifiedKullbackLeibler,KullbackLeibler,SpectralFlux,SpectralDifference,OldDefault};
enum class BTrackDescriptor {EnergyEnvelope,EnergyDifference,SpectralDifference,PositiveSpectralDifference,
    PhaseDeviation,ComplexDifference,PositiveComplexDifference,FrequencyContent,FrequencyDifference,PositiveFrequencyDifference};
struct AubioWhitening {
    float frame_period_s=512.f/44100.f;
    float relax_time_s=250;
    float floor=1e-4f;
};
struct AubioRecipe {
    float threshold=.3f,compression=0,delay_hops=4.3f,minimum_interval_s=.05f,silence_db=-70;
    bool whitening=false;
    AubioWhitening whitening_config;
};
struct AubioOnsetTiming {std::uint64_t delay_samples,minimum_interval_samples;};
struct AubioSmoothing {std::array<float,3> numerator,denominator;};

AubioRecipe aubio_descriptor_recipe(AubioDescriptor) noexcept;
std::optional<AubioOnsetTiming> aubio_onset_timing(AubioRecipe,std::uint32_t hop,float rate) noexcept;
AubioSmoothing aubio_smoothing() noexcept;
std::uint64_t descriptor_parameter(AubioDescriptor) noexcept;
std::uint64_t descriptor_parameter(BTrackDescriptor) noexcept;
}
