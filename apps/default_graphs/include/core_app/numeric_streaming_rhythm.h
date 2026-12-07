#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <cstdint>
#include <optional>
#include <string_view>

namespace streaming_rhythm {
inline constexpr std::string_view profile_id="streaming-r4.shared-peak96.36k4096h600.v1";
struct Ports {rhythm_frontend::Port features,analyzer;};
struct Options {
    std::string_view tempo_refinement="refine-when-needed";
    std::uint64_t budget_ops=30000;
    std::uint32_t refinement_period_frames=1;
    bool note_onset_lane=false;
};
struct SharedGraph {
    examples::Builder builder;
    rhythm_frontend::Ports frontend;
    Ports streaming;
};
SharedGraph make_shared(std::uint32_t source_rate=domain::streaming_rhythm_profile::source_rate_hz,
                        std::uint32_t packet_samples=domain::streaming_rhythm_profile::fft_size,const Options& = {});
// Reuses the referenced shared frontend; adds no FFT, History or executor.
// The fixed profile and actual frontend are validated before adding nodes.
Ports append(examples::Builder&,const rhythm_frontend::Ports&,
             const rhythm_frontend::Profile&,domain::NodeId first_id,
             std::string_view tempo_refinement="refine-when-needed",std::uint64_t budget_ops=30000,
             std::uint32_t refinement_period_frames=1,bool note_onset_lane=false);
// Explicit source 48 kHz lane. Each RMS is one full disjoint 800-sample
// interval of the original PCM, upstream of the shared resampler/window.
inline constexpr auto pcm_energy_block_samples=domain::streaming_rhythm_profile::rms_block_samples;
rhythm_frontend::Port append_pcm_energy(examples::Builder&,rhythm_frontend::Port raw,domain::NodeId first_id,
                                       std::optional<domain::NodeId> analyzer=std::nullopt);
}
