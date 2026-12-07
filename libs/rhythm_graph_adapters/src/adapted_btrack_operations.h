// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "adapter_operation.h"
#include <dsp_kernels/energy_novelty.h>
#include <dsp_kernels/spectral_autocorrelation.h>
#include <dsp_kernels/prepared_resampler.h>
#include <rhythm_reference_ports/onset_recipes.h>
#include <rhythm_reference_ports/predictive_beat_tracker.h>
#include <optional>
#include <cmath>

namespace rhythm_graph_adapters::detail {
enum class AdaptedBTrackKind {Onset,History,Resample,Comb,Decision};
struct AdaptedBTrackPlan {
    AdaptedBTrackKind kind=AdaptedBTrackKind::Onset;
    std::size_t sample_rate=36000,hop=600,frame=4096,history=360,method=6,bytes=0,refresh=0;
    float alpha=.9f,tightness=5,initial_period=30;
    rhythm_reference_ports::PredictiveTempoConfig tempo{60,512.f/6.f,80,160,120};
    bool energy=false,tempo_update_receipt=false;
};
inline float adjusted_btrack_onset(float value) noexcept {return std::abs(value)+.0001f;}

bool adapted_btrack_kind(std::string_view) noexcept;
bool adapted_btrack_settings(const dataflow_runtime::NumericOperationNodeView&,AdaptedBTrackPlan&) noexcept;
bool adapted_btrack_plan(const dataflow_runtime::NumericOperationNodeView&,AdaptedBTrackPlan&) noexcept;
std::size_t adapted_btrack_outputs(const AdaptedBTrackPlan&) noexcept;
signal_contracts::NumericContract adapted_btrack_output(const AdaptedBTrackPlan&,domain::PortId,
    const signal_contracts::ClockContract&,std::span<const std::uint32_t>);
dsp_kernels::ResamplingWindowConfig adapted_btrack_sinc(const AdaptedBTrackPlan&) noexcept;
bool adapted_btrack_storage(AdaptedBTrackPlan&,const dsp_kernels::ResamplerBackendFactory*) noexcept;
dataflow_runtime::NumericOperationPolicy adapted_btrack_policy(const dataflow_runtime::NumericOperationNodeView&);
domain::ProcessingSupport assess_adapted_btrack(const dataflow_runtime::NumericOperationNodeView&,
    const dataflow_runtime::NumericOperationProfile&,const dsp_kernels::ResamplerBackendFactory*) noexcept;
std::unique_ptr<AdapterOperation> prepare_adapted_btrack(const dataflow_runtime::NumericOperationNode&,
    std::shared_ptr<const dsp_kernels::ResamplerBackendFactory>);
signal_contracts::Status make_adapted_btrack_node(domain::NodeId,std::string_view,
    std::span<const domain::ProcessingPort>,domain::TransformProcessingParameters,
    const signal_contracts::FrameLimits&,std::size_t,domain::ConfiguredProcessingNode&);

class AdaptedBTrackOperation final:public AdapterOperation {
public:
    bool prepare(const dataflow_runtime::NumericOperationNode&,std::shared_ptr<const dsp_kernels::ResamplerBackendFactory>);
    std::unique_ptr<dataflow_runtime::PreparedNumericOperation> clone() const override;
    signal_contracts::Status copy_state_from(const dataflow_runtime::PreparedNumericOperation&) noexcept override;
    void reset() noexcept override;
    signal_contracts::Status process(std::span<const dataflow_runtime::NumericOperationInput>,
        std::span<dataflow_runtime::NumericOperationOutput>,dataflow_runtime::NumericOperationControl) noexcept override;
    std::size_t workspace_bytes() const noexcept override;
    std::size_t object_bytes() const noexcept override {return sizeof(*this);}
private:
    bool prepare_kernel();
    void copy_numeric_state(AdaptedBTrackOperation&) const;
    void copy_comb_observation_state(AdaptedBTrackOperation&) const;
    bool calculate_onset(std::span<const dataflow_runtime::NumericOperationInput>) noexcept;
    bool push_history(const dataflow_runtime::NumericOperationInput&) noexcept;
    bool analyze_observations(std::span<const float>) noexcept;
    bool update_period(const dataflow_runtime::NumericOperationInput&) noexcept;
    void remember_tempo_update(const dataflow_runtime::NumericOperationOrigin&) noexcept;
    void observe_onset(float) noexcept;
    void prepare_session(std::span<const dataflow_runtime::NumericOperationInput>,bool) noexcept;
    bool obsolete_evidence(const dataflow_runtime::NumericOperationInput&,const dataflow_runtime::NumericOperationInput&) const noexcept;
    bool future_evidence(const dataflow_runtime::NumericOperationInput&,const dataflow_runtime::NumericOperationInput&,bool) const noexcept;
    signal_contracts::Status process_validated(std::span<const dataflow_runtime::NumericOperationInput>,std::span<dataflow_runtime::NumericOperationOutput>,bool reset) noexcept;
    signal_contracts::Status publish_disabled(std::span<dataflow_runtime::NumericOperationOutput>,const dataflow_runtime::NumericOperationOrigin&) const noexcept;
    signal_contracts::Status publish_comb(dataflow_runtime::NumericOperationOutput&,const dataflow_runtime::NumericOperationOrigin&) noexcept;
    signal_contracts::Status publish_decision(dataflow_runtime::NumericOperationOutput&,const dataflow_runtime::NumericOperationOrigin&) noexcept;
    signal_contracts::Status publish_tempo_update(dataflow_runtime::NumericOperationOutput&) noexcept;
    bool calculate(std::span<const dataflow_runtime::NumericOperationInput>) noexcept;
    bool decision(std::span<const dataflow_runtime::NumericOperationInput>) noexcept;
    bool controls(std::span<const dataflow_runtime::NumericOperationInput>) noexcept;
    bool apply_fixed_tempo(bool,float,bool) noexcept;
    bool apply_tempo_controls(float,std::uint8_t,bool) noexcept;
    signal_contracts::Status validate_bound_input(const dataflow_runtime::NumericOperationInput&,const dataflow_runtime::NumericOperationInput&,
        const dataflow_runtime::NumericOperationNodeView&,bool) const noexcept;
    signal_contracts::Status validate(std::span<const dataflow_runtime::NumericOperationInput>,
        std::span<dataflow_runtime::NumericOperationOutput>,bool restart) const noexcept;
    signal_contracts::Status publish(std::span<dataflow_runtime::NumericOperationOutput>,const dataflow_runtime::NumericOperationOrigin&) noexcept;
    signal_contracts::Status publish_one(dataflow_runtime::NumericOperationOutput&,const dataflow_runtime::NumericOperationOrigin&) noexcept;
    AdaptedBTrackPlan plan_;
    dsp_kernels::PreparedSpectralDescriptor spectral_;
    dsp_kernels::PreparedEnergyNovelty energy_;
    rhythm_reference_ports::ScalarHistory history_;
    rhythm_reference_ports::PreparedCombTempoTransition tempo_;
    rhythm_reference_ports::PreparedBeatPrediction prediction_;
    rhythm_reference_ports::BeatPredictionObservation prediction_result_;
    std::unique_ptr<dsp_kernels::PreparedResampler> resampler_;
    std::shared_ptr<const dsp_kernels::ResamplerBackendFactory> provider_;
    std::array<float,512> resampled_{};
    std::optional<float> applied_tempo_;
    std::optional<bool> applied_fixed_;
    std::optional<dataflow_runtime::NumericOperationOrigin> session_begin_,discarded_observation_;
    std::optional<dataflow_runtime::NumericOperationOrigin> last_tempo_receipt_;
    dsp_kernels::PreparedSpectralAutocorrelation autocorrelation_;
    rhythm_reference_ports::PreparedBTrackCombResponse response_kernel_;
    std::array<float,512> threshold_{},balanced_{};
    std::array<float,128> response_{},filtered_response_{};
    std::array<float,41> observations_{};
    float scalar_=0,adjusted_=0;
    bool observed_=false,tempo_updated_=false;
    std::size_t frames_=0,silent_frames_=0,snapshot_phase_=0;
};
}
