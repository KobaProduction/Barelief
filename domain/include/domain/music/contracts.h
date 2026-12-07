#pragma once
#include <domain/graph/processing_model.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <span>

namespace domain {
namespace streaming_rhythm_profile=signal_contracts::streaming_rhythm_profile;
struct ProcessingDiagnostic;
bool spectral_descriptor_kind(std::string_view) noexcept;
struct SpectralDescriptorParameters {
    bool half_wave=false,weighted=false,squared=false;
    float magnitude_threshold=0;
};
bool spectral_descriptor_parameters(const ResolvedProcessingNode&,SpectralDescriptorParameters&) noexcept;
signal_contracts::Status spectral_descriptor_output_contract(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,OwnedProcessingContract&) noexcept;
enum class OnsetStrengthAggregation {Mean,Median,Sum,Features};
struct OnsetStrengthParameters {
    std::size_t lag=1,max_size=1,n_fft=2048,hop_length=512;
    bool center=true,detrend=false;
    OnsetStrengthAggregation aggregation=OnsetStrengthAggregation::Mean;
};
bool onset_strength_parameters(const ResolvedProcessingNode&,OnsetStrengthParameters&) noexcept;
signal_contracts::Status onset_strength_output_contract(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,OwnedProcessingContract&) noexcept;
constexpr std::size_t rhythm_scalar_output_count=12;
constexpr std::size_t rhythm_output_count=20;
constexpr bool valid_rhythm_output_count(std::size_t count) noexcept {
    return count==rhythm_scalar_output_count || count==rhythm_output_count;
}
constexpr std::size_t tempo_evidence_inputs=6,tempo_evidence_outputs=4,tempo_candidate_columns=7;
// Input ports: Fourier short/long, linear ACF short/long, filled short/long.
// Output 0: eight Float32 rows [BPM, score, Fshort, Flong, ACFshort, ACFlong,
// origin mask], zero padded; outputs 1/2/3: UInt32 count, Float32 maturity,
// UInt8 harmonic ambiguity. Scores are correlated support, not probability.
struct TempoEvidenceParameters {
    std::uint64_t frame_rate_fps=60;
    std::size_t short_fft=512,long_fft=4096;
    float min_bpm=40,max_bpm=240,min_observation_s=4,mature_observation_s=8;
};
bool tempo_evidence_parameters(const ConfiguredProcessingNode&,TempoEvidenceParameters&) noexcept;
bool tempo_evidence_parameters(const ResolvedProcessingNode&,TempoEvidenceParameters&) noexcept;
bool tempo_evidence_inputs_valid(const ConfiguredProcessingNode&,const TempoEvidenceParameters&) noexcept;
signal_contracts::Status tempo_evidence_output_contracts(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,std::array<OwnedProcessingContract,tempo_evidence_outputs>&) noexcept;
enum class RhythmFeatureRepresentation {Complex,PeakAmplitude};
using TempoRefinementMode=streaming_rhythm_profile::TempoRefinementMode;
inline constexpr std::string_view tempo_refinement_key="tempo_refinement";
std::optional<TempoRefinementMode> tempo_refinement_mode(std::string_view) noexcept;
std::optional<TempoRefinementMode> tempo_refinement_mode(const ResolvedProcessingNode&) noexcept;
enum class BeatPhaseUpdateRequest {Auto,PerBlock,HoldAndRecalculate};
inline constexpr std::string_view beat_phase_update_key="beat_phase_update";
inline constexpr PortId rhythm_pcm_energy_input=1;
bool rhythm_pcm_source_contract(const signal_contracts::NumericContract&) noexcept;
bool rhythm_pcm_source_contract(const OwnedProcessingContract&) noexcept;
bool rhythm_pcm_energy_contract(const signal_contracts::NumericContract&) noexcept;
std::string_view beat_phase_update_name(BeatPhaseUpdateRequest) noexcept;
std::optional<BeatPhaseUpdateRequest> beat_phase_update_request(std::string_view) noexcept;
std::optional<BeatPhaseUpdateRequest> beat_phase_update_request(const ResolvedProcessingNode&) noexcept;
inline constexpr std::string_view rhythm_adaptive_maximum_period_key="adaptive_maximum_period_frames";
inline constexpr std::string_view rhythm_adaptive_stable_frames_key="adaptive_stable_frames";
struct RhythmAdaptiveRefinementParameters {
    std::uint32_t maximum_period_frames=0,stable_frames=0;
    constexpr bool valid() const noexcept {
        return stable_frames && (maximum_period_frames==1 || maximum_period_frames==2 ||
            maximum_period_frames==4 || maximum_period_frames==8);
    }
};
bool rhythm_adaptive_refinement_parameters(const ResolvedProcessingNode&,
    std::optional<RhythmAdaptiveRefinementParameters>&) noexcept;
// Cold explicit source-model parameters. Kind names are stable configuration
// values; the domain does not infer a source role from frequency coordinates.
struct RhythmAccentRouteParameters {
    std::uint32_t first=0,count=1,provenance=0,group=0;
    std::string_view kind="Unknown";
};
struct RhythmAccentSourceParameters {
    bool controlled=false;
    std::uint32_t channel_count=0;
    std::array<RhythmAccentRouteParameters,2> routes{};
};
bool rhythm_accent_source_parameters(const ResolvedProcessingNode&,std::uint32_t feature_count,
                                    RhythmAccentSourceParameters&) noexcept;
bool rhythm_feature_representation(const ResolvedProcessingNode&,RhythmFeatureRepresentation&) noexcept;
signal_contracts::Status rhythm_features_output_contract(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,OwnedProcessingContract&) noexcept;
signal_contracts::Status rhythm_output_contracts(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,std::span<OwnedProcessingContract>) noexcept;
ProcessingDiagnostic frequency_normalizer_diagnostic(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&) noexcept;

signal_contracts::Status validate_frequency_normalizer(const ConfiguredProcessingNode&,const signal_contracts::NumericContract&) noexcept;
signal_contracts::Status frequency_profile_coefficient_coordinates(const ConfiguredProcessingNode&,
    signal_contracts::NumericContract&) noexcept;
// Canonical geometry of the PC music operations. Refusal preserves owner.
// Composite [low][mid][high][notes], full/selected peak agreement, and notes.
signal_contracts::Status musical_spectrogram_output_contracts(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,std::array<OwnedProcessingContract,4>&,
    std::array<std::size_t,4>* section_counts=nullptr) noexcept;
signal_contracts::Status music_output_contract(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&, OwnedProcessingContract&) noexcept;
ProcessingDiagnostic note_salience_calibration_diagnostic(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&) noexcept;
}
