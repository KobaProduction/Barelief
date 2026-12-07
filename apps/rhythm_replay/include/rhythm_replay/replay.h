#pragma once
#include <QString>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace examples {class Builder;}
namespace dataflow_runtime {struct NumericRuntimeProfile;}

namespace rhythm_replay {
enum class BeatGraph { Replay, Reference, Compact, MatchedMel, StreamingRhythm };
enum class StreamingTimingMode {DiagnosticUnpaced,CorrectedPaced};
struct StreamingAdaptiveRefinement {
    std::uint32_t maximum_period_frames=0,stable_frames=0;
};
struct Options {
    QString input, output_directory;
    std::size_t packet_samples=256;
    unsigned analysis_rate=60;
    bool reference_trace=false;
    BeatGraph beat_graph=BeatGraph::Replay;
    std::uint64_t drop_sample=0;
    unsigned compute_workers=4;
    bool runtime_stats=false;
    StreamingTimingMode streaming_timing=StreamingTimingMode::DiagnosticUnpaced;
    bool streaming_capacity=false;
    QString streaming_tempo_refinement="refine-when-needed",streaming_policy_id;
    std::uint64_t streaming_budget_ops=30000;
    std::uint32_t streaming_refinement_period_frames=1;
    bool streaming_controlled_c1=false;
    std::optional<QString> streaming_owner_timing;
    std::optional<StreamingAdaptiveRefinement> streaming_adaptive_refinement;
    std::optional<std::uint64_t> streaming_source_prefix_samples;
    bool streaming_postdurational_accents=false;
    QString streaming_note_onsets;
    bool streaming_peak96_spectral_roles=false;
    std::optional<std::uint64_t> streaming_pcm_energy_phase_at_raw;
    bool streaming_pcm_energy_owner=false;
    QString streaming_beat_phase_update;
};
struct Result {
    bool success=false;
    QString error;
    std::uint64_t input_samples=0, analysis_frames=0;
    unsigned source_rate=0;
};
// Bounded file ingress drives the shipped graph, including its declared Speex
// resampler and measured amplitude correction. No playback or capture device.
// Output directory must be new or empty. Labels/known tempo are never inputs.
Result run(const Options&);
enum class StreamingBTrackGridMode {Absent,Off,On};
// All modes run the common owner composition. Only the warm modes add BTrack.
struct StreamingBTrackReplay {
    void (*attach)(examples::Builder&,dataflow_runtime::NumericRuntimeProfile&,StreamingBTrackGridMode,bool select_tempo)=nullptr;
    StreamingBTrackGridMode mode=StreamingBTrackGridMode::Off;
    bool select_tempo=false;
};
Result run_streaming_btrack(const Options&,const StreamingBTrackReplay&);
}
