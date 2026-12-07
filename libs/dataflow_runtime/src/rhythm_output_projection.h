#pragma once
#include <dsp_kernels/rhythm.h>
#include <signal_contracts/data_frame.h>
#include <span>

namespace dataflow_runtime::detail {
// Conservative dispatch stack reservation for the eight borrowed views and
// bounded row encoding/preflight temporaries; this is not measured peak RAM.
inline constexpr std::size_t rhythm_projection_stack_reservation=4096;
// Caller-owned failure diagnostics for the same validation call. No views are
// retained and no predicate is re-evaluated. This is a private test seam.
enum class RhythmProjectionFailure {
    None,PatchUnavailable,RawOutput,PatchFinite,EstimateMask,EstimateCategories,
    ReceiptPresence,ExpiryPresence,TemporalCombination,RoleClockLinks,
    GlobalPresence,StatePresence,StateGating,LegacyGating,Changes,Octave,
    CommonPublication,TimelyPrerequisites,RawPatchCoherence,EventReadiness,Targets
};
struct RhythmProjectionValidation {
    RhythmProjectionFailure failure=RhythmProjectionFailure::None;
    unsigned role=6;
};
signal_contracts::Status project_rhythm_output(
    const dsp_kernels::rhythm::Output&,std::span<signal_contracts::MutableNumericView>,
    const dsp_kernels::rhythm::PublicationPatch*,RhythmProjectionValidation*) noexcept;
signal_contracts::Status validate_rhythm_projection(const dsp_kernels::rhythm::Output&,
    const dsp_kernels::rhythm::PublicationPatch*,RhythmProjectionValidation*) noexcept;
// Ports 12..19 in order. All storage is prepared by the caller. A refusal
// preserves every payload and actual shape; stamps belong to runtime delivery.
signal_contracts::Status project_rhythm_output(
    const dsp_kernels::rhythm::Output& output,
    std::span<signal_contracts::MutableNumericView> projection_outputs,
    const dsp_kernels::rhythm::PublicationPatch* patch=nullptr) noexcept;
signal_contracts::Status validate_rhythm_projection(const dsp_kernels::rhythm::Output&,
    const dsp_kernels::rhythm::PublicationPatch* patch=nullptr) noexcept;
signal_contracts::Status preflight_rhythm_projection(std::span<signal_contracts::MutableNumericView>) noexcept;
// Requires successful validation/preflight for these exact immutable inputs
// and views under the publication owner's claim. Performs only checked-address writes.
void apply_rhythm_projection(const dsp_kernels::rhythm::Output&,
    const dsp_kernels::rhythm::PublicationPatch*,std::span<signal_contracts::MutableNumericView>) noexcept;
std::array<std::optional<double>,12> rhythm_scalar_values(const dsp_kernels::rhythm::Output&,
    const dsp_kernels::rhythm::PublicationPatch* patch=nullptr) noexcept;
}
