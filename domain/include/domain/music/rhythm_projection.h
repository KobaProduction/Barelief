#pragma once
#include <signal_contracts/data_contract.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace domain::rhythm_projection {
// Ports12..19 only; the twelve legacy Float32 scalars require another48 bytes.
inline constexpr std::size_t first_port=12, output_count=8, maximum_payload_bytes=23624;
inline constexpr std::uint64_t schema_version=2;
enum class Port : std::uint32_t { Estimates=12, Alternatives=13, Events=14, EventSequence=15, State=16, Changes=17, Diagnostics=18, Octave=19 };
enum class EstimateRow : std::size_t { AccentEvents=0, Tempo=1, RhythmGrid=2, TempoDynamics=3, Evidence=4, Diagnostics=5 };
enum class Status : std::uint32_t { Unknown=0, Ambiguous=1, Determined=2 };
enum class Kind : std::uint32_t { Bass=0, Snare=1, Clap=2, Hat=3, Unknown=4 };
enum class Schedule : std::uint64_t { PreliminaryOnly=0, RefineWhenReady=1, RefineWhenNeeded=2, History=3, Gap=4, Unambiguous=5, Budget=6 };
enum class Reset : std::uint64_t { None=0, Epoch=1, Profile=2, Gap=3, Saturated=4 };
enum class Reason : std::uint32_t {
    None=0, NoEvents=1, InsufficientEvidence=2, Stale=3, Octave=4, Weak=5,
    PrimaryConflict=6, SubdivisionConflict=7, NoAnchor=8, NoIndependentAccents=9,
    NoComparableOctave=10, AccentContrast=11, UnrelatedOctave=12, TypedPhase=13, Relocked=14,
    TimingUncertified=15, TimingUnavailable=16, EnergyPhase=17, EnergyPhaseHeld=18, BTrackPhase=19
};
enum class TimingKind : std::uint64_t { Unknown=0, SourceStampProjection=1, CorrectedBoundedClock=2 };
enum class TemporalStatus : std::uint32_t { Unavailable=0, CertifiedFresh=1, ProvedStale=2, Uncertified=3, NoFreshnessRequirement=4 };
enum class TemporalReason : std::uint32_t {
    None=0, NoSupport=1, ClockUnavailable=2, MappingInvalid=3, MappingExpired=4, ProvenanceUnknown=5,
    DependencyUnavailable=6, CompletionUnavailable=7, FreshnessBoundUncertain=8, KnownComponentExpired=9,
    IncompatibleClockEpoch=10, InvalidBounds=11, DiagnosticProjection=12, HoldBoundUncertain=13
};
enum class ExpiryScope : std::uint32_t { Unknown=0, AllRequired=1, KnownWitnessesOnly=2, NoneRequired=3 };
enum class PublicationBoundary : std::uint32_t {
    Unknown=0, OwnerCohortLinearization=1, FirstCohortOutputCallbackEntry=2, LastCohortOutputCallbackEntry=3
};
enum class ForecastVisibilityBoundary : std::uint32_t {
    Unknown=0, OwnerCohortLinearization=1, FirstCohortOutputCallbackEntry=2, LastCohortOutputCallbackEntry=3
};
enum class SourceDataBoundary : std::uint32_t { Unknown=0, SourceOfferEntryReceipt=1, AcceptedSourceIngressReceipt=2 };
enum class InputMaterializedBoundary : std::uint32_t { Unknown=0, StreamingInputMaterializedReceipt=1 };
enum class ResultCompletionBoundary : std::uint32_t { Unknown=0, PostStageCompletionReceipt=1 };
enum class ForecastDisposition : std::uint32_t { Unavailable=0, Timely=1, Late=2, Uncertified=3 };
enum class ForecastReason : std::uint32_t {
    None=0, GridUnavailable=1, StaleSupport=2, InvalidTarget=3, InsufficientLeadBound=4, ClockUnavailable=5,
    MappingInvalid=6, VisibilityUnbounded=7, HorizonUncertain=8, FreshnessBoundUncertain=9, ProvedLeadViolation=10,
    MappingExpired=11, IncompatibleClockEpoch=12, InvalidBounds=13, ProvenanceUnknown=14
};
enum class ForecastHorizonKind : std::uint32_t { Unknown=0, NominalStrictFuture=1 };
enum class ForecastHorizonCertificate : std::uint32_t { Unavailable=0, CertifiedPredictedGrid=1, Uncertified=2 };
enum class Unit {
    Values=0, Seconds=1, BeatsPerMinute=2, BeatsPerMinutePerSecond=3, Count=4,
    Mask=5, Category=6, Flag=7, Sequence=8, Nanoseconds=9, Identity=10
};
struct Column { std::string_view id; Unit unit; };
inline constexpr std::array estimates{
    Column{"mask",Unit::Mask},Column{"status",Unit::Category},Column{"reason",Unit::Category},Column{"score",Unit::Values},
    Column{"t_obs",Unit::Seconds},Column{"t_ready",Unit::Seconds},Column{"age_s",Unit::Seconds},Column{"t_pub",Unit::Seconds},
    Column{"support_lower_s",Unit::Seconds},Column{"support_upper_s",Unit::Seconds},
    Column{"source_data_ready_s",Unit::Seconds},Column{"input_materialized_s",Unit::Seconds},
    Column{"ready_lower_s",Unit::Seconds},Column{"ready_upper_s",Unit::Seconds},
    Column{"age_lower_s",Unit::Seconds},Column{"age_upper_s",Unit::Seconds},
    Column{"expiry_lower_s",Unit::Seconds},Column{"expiry_upper_s",Unit::Seconds},
    Column{"timing_status",Unit::Category},Column{"timing_reason",Unit::Category},Column{"expiry_scope",Unit::Category}};
inline constexpr std::array alternatives{
    Column{"mask",Unit::Mask},Column{"bpm",Unit::BeatsPerMinute},Column{"period_s",Unit::Seconds},Column{"raw_score",Unit::Values},
    Column{"ioi_support",Unit::Values},Column{"acf_support",Unit::Values},Column{"phase_support",Unit::Values},
    Column{"phase_penalty",Unit::Values},Column{"t_obs",Unit::Seconds}};
inline constexpr std::array events{
    Column{"t_obs",Unit::Seconds},Column{"strength",Unit::Values},Column{"kind",Unit::Category},Column{"provenance",Unit::Category},
    Column{"group",Unit::Category},Column{"evidence_omitted",Unit::Flag},Column{"t_ready",Unit::Seconds},Column{"source_channels",Unit::Mask}};
inline constexpr std::array event_sequence{Column{"sequence",Unit::Sequence}};
inline constexpr std::array state{
    Column{"mask",Unit::Mask},Column{"bpm",Unit::BeatsPerMinute},Column{"period_s",Unit::Seconds},Column{"grid_period_s",Unit::Seconds},
    Column{"grid_phase_s",Unit::Seconds},Column{"next_beat_s",Unit::Seconds},Column{"bpm_per_s",Unit::BeatsPerMinutePerSecond},
    Column{"raw_support",Unit::Values},Column{"periodicity",Unit::Values},Column{"last_acf_t_obs",Unit::Seconds},
    Column{"activity",Unit::Values},Column{"onset_contrast",Unit::Values},
    Column{"forecast_target_nominal_s",Unit::Seconds},Column{"forecast_previous_tick_nominal_s",Unit::Seconds},
    Column{"publication_lower_s",Unit::Seconds},Column{"publication_upper_s",Unit::Seconds},
    Column{"forecast_target_lower_s",Unit::Seconds},Column{"forecast_target_upper_s",Unit::Seconds},
    Column{"forecast_previous_tick_lower_s",Unit::Seconds},Column{"forecast_previous_tick_upper_s",Unit::Seconds},
    Column{"forecast_required_lead_s",Unit::Seconds},Column{"forecast_lead_lower_s",Unit::Seconds},
    Column{"forecast_lead_upper_s",Unit::Seconds},Column{"forecast_nominal_lead_s",Unit::Seconds},
    Column{"visibility_lag_bound_s",Unit::Seconds},Column{"publication_mapping_error_s",Unit::Seconds}};
inline constexpr std::array changes{
    Column{"present",Unit::Flag},Column{"acoustic_only",Unit::Flag},Column{"from_bpm",Unit::BeatsPerMinute},Column{"to_bpm",Unit::BeatsPerMinute},
    Column{"point_s",Unit::Seconds},Column{"confirm_s",Unit::Seconds},Column{"spread",Unit::Values},Column{"group",Unit::Category},Column{"intervals",Unit::Count}};
inline constexpr std::array diagnostics{
    Column{"history_frames",Unit::Count},Column{"positive_changes",Unit::Count},Column{"acf_pair_units",Unit::Count},Column{"possible_acf_pair_units",Unit::Count},
    Column{"evidence_group_overflow",Unit::Count},Column{"subdivision_recovery_count",Unit::Count},Column{"heavy_executed",Unit::Flag},
    Column{"schedule",Unit::Category},Column{"reset",Unit::Category},Column{"onset_channel_count",Unit::Count},Column{"onset_fusion_dropped",Unit::Count},
    Column{"candidate_count",Unit::Count},Column{"event_count",Unit::Count},Column{"timing_kind",Unit::Category},
    // Shared fields14..34; exact identities remain UInt64 metadata.
    Column{"projection_schema_version",Unit::Category},Column{"prepared_context_generation",Unit::Sequence},
    Column{"producer_invocation",Unit::Sequence},Column{"analysis_version",Unit::Sequence},Column{"kernel_profile",Unit::Identity},
    Column{"publication_provenance_mask",Unit::Mask},Column{"provider_id",Unit::Identity},Column{"provider_epoch",Unit::Identity},
    Column{"source_domain_id",Unit::Identity},Column{"source_epoch",Unit::Identity},
    Column{"publication_monotonic_ns",Unit::Nanoseconds},Column{"publication_mapping_ref",Unit::Identity},
    Column{"publication_boundary",Unit::Category},Column{"forecast_visibility_boundary",Unit::Category},
    Column{"source_data_boundary",Unit::Category},Column{"input_materialized_boundary",Unit::Category},
    Column{"result_completion_boundary",Unit::Category},Column{"forecast_disposition",Unit::Category},
    Column{"forecast_reason",Unit::Category},Column{"forecast_horizon_kind",Unit::Category},Column{"forecast_horizon_certificate",Unit::Category},
    // Six role blocks, ten columns each, beginning at35+10*r.
    Column{"accent_events.role_version",Unit::Sequence},Column{"accent_events.source_data_ready_ns",Unit::Nanoseconds},
    Column{"accent_events.input_materialized_ns",Unit::Nanoseconds},Column{"accent_events.result_ready_ns",Unit::Nanoseconds},
    Column{"accent_events.source_data_mapping_ref",Unit::Identity},Column{"accent_events.input_mapping_ref",Unit::Identity},
    Column{"accent_events.result_mapping_ref",Unit::Identity},Column{"accent_events.receipt_flags",Unit::Mask},
    Column{"accent_events.expiry_witness_id",Unit::Identity},Column{"accent_events.expiry_witness_version",Unit::Sequence},
    Column{"tempo.role_version",Unit::Sequence},Column{"tempo.source_data_ready_ns",Unit::Nanoseconds},
    Column{"tempo.input_materialized_ns",Unit::Nanoseconds},Column{"tempo.result_ready_ns",Unit::Nanoseconds},
    Column{"tempo.source_data_mapping_ref",Unit::Identity},Column{"tempo.input_mapping_ref",Unit::Identity},
    Column{"tempo.result_mapping_ref",Unit::Identity},Column{"tempo.receipt_flags",Unit::Mask},
    Column{"tempo.expiry_witness_id",Unit::Identity},Column{"tempo.expiry_witness_version",Unit::Sequence},
    Column{"rhythm_grid.role_version",Unit::Sequence},Column{"rhythm_grid.source_data_ready_ns",Unit::Nanoseconds},
    Column{"rhythm_grid.input_materialized_ns",Unit::Nanoseconds},Column{"rhythm_grid.result_ready_ns",Unit::Nanoseconds},
    Column{"rhythm_grid.source_data_mapping_ref",Unit::Identity},Column{"rhythm_grid.input_mapping_ref",Unit::Identity},
    Column{"rhythm_grid.result_mapping_ref",Unit::Identity},Column{"rhythm_grid.receipt_flags",Unit::Mask},
    Column{"rhythm_grid.expiry_witness_id",Unit::Identity},Column{"rhythm_grid.expiry_witness_version",Unit::Sequence},
    Column{"tempo_dynamics.role_version",Unit::Sequence},Column{"tempo_dynamics.source_data_ready_ns",Unit::Nanoseconds},
    Column{"tempo_dynamics.input_materialized_ns",Unit::Nanoseconds},Column{"tempo_dynamics.result_ready_ns",Unit::Nanoseconds},
    Column{"tempo_dynamics.source_data_mapping_ref",Unit::Identity},Column{"tempo_dynamics.input_mapping_ref",Unit::Identity},
    Column{"tempo_dynamics.result_mapping_ref",Unit::Identity},Column{"tempo_dynamics.receipt_flags",Unit::Mask},
    Column{"tempo_dynamics.expiry_witness_id",Unit::Identity},Column{"tempo_dynamics.expiry_witness_version",Unit::Sequence},
    Column{"evidence.role_version",Unit::Sequence},Column{"evidence.source_data_ready_ns",Unit::Nanoseconds},
    Column{"evidence.input_materialized_ns",Unit::Nanoseconds},Column{"evidence.result_ready_ns",Unit::Nanoseconds},
    Column{"evidence.source_data_mapping_ref",Unit::Identity},Column{"evidence.input_mapping_ref",Unit::Identity},
    Column{"evidence.result_mapping_ref",Unit::Identity},Column{"evidence.receipt_flags",Unit::Mask},
    Column{"evidence.expiry_witness_id",Unit::Identity},Column{"evidence.expiry_witness_version",Unit::Sequence},
    Column{"diagnostics.role_version",Unit::Sequence},Column{"diagnostics.source_data_ready_ns",Unit::Nanoseconds},
    Column{"diagnostics.input_materialized_ns",Unit::Nanoseconds},Column{"diagnostics.result_ready_ns",Unit::Nanoseconds},
    Column{"diagnostics.source_data_mapping_ref",Unit::Identity},Column{"diagnostics.input_mapping_ref",Unit::Identity},
    Column{"diagnostics.result_mapping_ref",Unit::Identity},Column{"diagnostics.receipt_flags",Unit::Mask},
    Column{"diagnostics.expiry_witness_id",Unit::Identity},Column{"diagnostics.expiry_witness_version",Unit::Sequence}};
inline constexpr std::array octave{
    Column{"mask",Unit::Mask},Column{"status",Unit::Category},Column{"reason",Unit::Category},Column{"chosen_bpm",Unit::BeatsPerMinute},
    Column{"gap",Unit::Values},Column{"groups",Unit::Mask}};
// Optional bits follow the optional columns' order, excluding their mask column.
inline constexpr std::uint32_t estimate_score=1, estimate_t_obs=2, estimate_t_ready=4, estimate_age_s=8;
inline constexpr std::uint32_t estimate_t_pub=1u<<4, estimate_support_lower_s=1u<<5, estimate_support_upper_s=1u<<6;
inline constexpr std::uint32_t estimate_source_data_ready_s=1u<<7, estimate_input_materialized_s=1u<<8;
inline constexpr std::uint32_t estimate_ready_lower_s=1u<<9, estimate_ready_upper_s=1u<<10;
inline constexpr std::uint32_t estimate_age_lower_s=1u<<11, estimate_age_upper_s=1u<<12;
inline constexpr std::uint32_t estimate_expiry_lower_s=1u<<13, estimate_expiry_upper_s=1u<<14;
inline constexpr std::uint32_t state_forecast_target_nominal_s=1u<<9, state_forecast_previous_tick_nominal_s=1u<<10;
inline constexpr std::uint32_t state_publication_lower_s=1u<<11, state_publication_upper_s=1u<<12;
inline constexpr std::uint32_t state_forecast_target_lower_s=1u<<13, state_forecast_target_upper_s=1u<<14;
inline constexpr std::uint32_t state_forecast_previous_tick_lower_s=1u<<15, state_forecast_previous_tick_upper_s=1u<<16;
inline constexpr std::uint32_t state_forecast_required_lead_s=1u<<17, state_forecast_lead_lower_s=1u<<18, state_forecast_lead_upper_s=1u<<19;
inline constexpr std::uint32_t state_forecast_nominal_lead_s=1u<<20, state_visibility_lag_bound_s=1u<<21, state_publication_mapping_error_s=1u<<22;
inline constexpr std::uint32_t alternative_t_obs=1, octave_chosen_bpm=1, octave_gap=2;
struct Layout {
    signal_contracts::DType dtype;
    signal_contracts::Rank rank;
    std::uint64_t minimum_rows,maximum_rows,columns;
};
inline constexpr std::array layouts{
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Matrix,6,6,21},
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Matrix,0,42,9},
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Matrix,0,256,8},
    Layout{signal_contracts::DType::UInt64,signal_contracts::Rank::Vector,0,256,1},
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Vector,26,26,1},
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Matrix,2,2,9},
    Layout{signal_contracts::DType::UInt64,signal_contracts::Rank::Vector,95,95,1},
    Layout{signal_contracts::DType::Float64,signal_contracts::Rank::Vector,6,6,1}};
}
