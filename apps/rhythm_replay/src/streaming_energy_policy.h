#pragma once
#include "streaming_timing_adapter.h"
#include <rhythm_replay/replay.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <string_view>

namespace rhythm_replay::detail {
struct StreamingEnergySelection {
    std::string_view requested;
    std::optional<dsp_kernels::rhythm::BeatPhaseUpdate> effective;
    std::string_view unavailable_reason;
};

inline std::string_view energy_policy_name(dsp_kernels::rhythm::BeatPhaseUpdate policy) noexcept {
    using Policy=dsp_kernels::rhythm::BeatPhaseUpdate;
    switch(policy){
    case Policy::OneShot:return "one_shot";
    case Policy::PerBlock:return "per-block";
    case Policy::HoldAndRecalculate:return "hold-and-recalculate";
    }
    return {};
}

inline std::string_view energy_authority_unavailable(dataflow_runtime::StreamingPcmEnergyUnavailable reason) noexcept {
    using Reason=dataflow_runtime::StreamingPcmEnergyUnavailable;
    switch(reason){
    case Reason::None:return {};
    case Reason::TimingRequired:return "owner_timing_required";
    case Reason::IncompatibleClock:return "invalid_owner_timing";
    case Reason::RankAndPhaseLeasesRequired:return "rank_and_phase_leases_required";
    case Reason::IncompatibleRoute:return "ordinary_streaming_profile_required";
    case Reason::IncompatibleCadence:return "compatible_refinement_cadence_required";
    }
    return "invalid_owner_timing";
}

inline std::string_view automatic_energy_unavailable(const Options& options,std::uint32_t rate) noexcept {
    if(options.beat_graph!=BeatGraph::StreamingRhythm || options.streaming_capacity || options.streaming_controlled_c1 ||
        options.streaming_source_prefix_samples)return "ordinary_streaming_profile_required";
    if(options.streaming_timing!=StreamingTimingMode::CorrectedPaced)return "corrected_paced_clock_required";
    if(rate!=signal_contracts::streaming_rhythm_profile::source_rate_hz)return "raw_48k_clock_required";
    if(options.streaming_tempo_refinement!="refine-when-needed" || !options.streaming_budget_ops || options.streaming_refinement_period_frames!=1 ||
        options.streaming_adaptive_refinement)return "compatible_refinement_cadence_required";
    return {};
}

inline std::optional<dataflow_runtime::BeatPhaseUpdateRequest> energy_policy_request(const QString& policy) {
    using Request=dataflow_runtime::BeatPhaseUpdateRequest;
    return policy.isEmpty()?std::optional{Request::Auto}:domain::beat_phase_update_request(policy.toStdString());
}

inline StreamingEnergySelection select_streaming_energy(const Options& options,std::uint32_t rate,
    const dataflow_runtime::StreamingRhythmTimingPort* authority) {
    using Policy=dsp_kernels::rhythm::BeatPhaseUpdate;
    using Request=dataflow_runtime::BeatPhaseUpdateRequest;
    if(options.streaming_pcm_energy_owner)return {"one_shot",Policy::OneShot,{}};
    if(options.streaming_pcm_energy_phase_at_raw)return {"advisory",{},"diagnostic_only"};
    const auto request=energy_policy_request(options.streaming_beat_phase_update).value();
    const auto requested=domain::beat_phase_update_name(request);
    const auto unavailable=request==Request::Auto?automatic_energy_unavailable(options,rate):std::string_view{};
    if(!unavailable.empty())return {"auto",{},unavailable};
    const auto selected=dataflow_runtime::select_streaming_pcm_energy(request,authority);
    return {requested,selected.effective,energy_authority_unavailable(selected.unavailable)};
}
}
