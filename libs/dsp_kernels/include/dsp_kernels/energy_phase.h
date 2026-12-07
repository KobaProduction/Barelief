#pragma once
#include <dsp_kernels/rhythm_timing.h>
#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace dsp_kernels::rhythm {
enum class BeatPhaseUpdate : std::uint8_t {OneShot,PerBlock,HoldAndRecalculate};
struct EnergyPhaseStatistics {
    std::uint64_t observations=0,eligible=0,fits=0,holds=0,rejected=0,no_new_block=0,unavailable=0;
    std::uint64_t offered_periods=0,measured_periods=0,fit_blocks=0,materialized_blocks=0;
};
// Borrowed for one synchronous analysis on the bound 48 kHz source clock.
struct EnergyPhaseInput {
    std::span<const double> energies;
    std::uint64_t raw_begin=0,raw_end=0,source_epoch=0,producer_invocation=0;
    DependencyTiming dependency;
    StageReceipt rms_ready;
    BeatPhaseUpdate policy=BeatPhaseUpdate::OneShot;
    std::uint64_t materialized_blocks=0;
};
// Borrowed committed RMS blocks on a single accepted 48 kHz PCM segment.
// The owner supplies sample coordinates and continuity, without wall-clock receipts.
struct SampleRelativeEnergyPhaseInput {
    std::span<const double> energies;
    std::uint64_t raw_begin=0,raw_end=0,accepted_source_end=0,source_epoch=0;
    std::uint64_t segment_begin=0,continuity_id=0,producer_invocation=0;
    BeatPhaseUpdate policy=BeatPhaseUpdate::PerBlock;
    std::uint64_t materialized_blocks=0;
};
struct EnergyPhase {
    double phase_s=0;
    std::array<double,3> coherence{}; // P/2, P, 2P
    std::size_t positive_changes=0,last_change_index=0;
};
// Conditional phase at a proposed period using positive changes in evenly
// spaced block energies. The first energy supplies only a predecessor.
// The returned phase is nominal source content, with no readiness or lease.
std::optional<EnergyPhase> energy_phase(std::span<const double> energies,double first_center_s,
    double hop_s,double period_s,double minimum_coherence) noexcept;

struct EnergyPhaseSelection {
    std::size_t proposal_index=0;
    EnergyPhase phase;
};
// Compare all admitted period proposals on the same complete energy window.
// In addition to its half/double test, the winner must beat every distinct
// actual proposal, even when that proposal fails its own half/double test.
std::optional<EnergyPhaseSelection> select_energy_phase(std::span<const double> energies,
    std::span<const double> periods,double first_center_s,unsigned frame_rate_fps,double minimum_coherence) noexcept;
std::optional<EnergyPhaseSelection> select_energy_phase(std::span<const double> energies,
    std::span<const double> periods,double first_center_s,unsigned frame_rate_fps,double minimum_coherence,
    std::uint64_t* measured_periods) noexcept;
}
