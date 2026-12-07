// SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapted_btrack_operations.h"
#include "frame_operation_io.h"
#include "parameter_values.h"
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/kernel_support.h>
#include <cmath>

namespace rhythm_graph_adapters::detail {
using namespace dataflow_runtime;
using namespace rhythm_reference_ports;
using namespace signal_contracts;
namespace {
bool valid_contracts(NumericOperationPorts ports,const FrameLimits& limits) noexcept {
    for(const auto& port:ports)if(validate_contract(port.contract.view(),limits)!=Status::ok)return false;
    return true;
}
dsp_kernels::SpectralAutocorrelationConfig observation_config() noexcept {
    using namespace dsp_kernels;
    SpectralAutocorrelationConfig result;result.fft_size=1024;
    result.normalization=CorrelationNormalization::Unbiased;
    result.inverse_output=AutocorrelationInverseOutput::ComplexMagnitude;
    result.transform=AutocorrelationTransform::Complex;
    return result;
}
bool resampling_storage(AdaptedBTrackPlan& plan,const dsp_kernels::ResamplerBackendFactory* provider) noexcept {
    dsp_kernels::ResamplerResources resources;
    if(!provider || !dsp_kernels::PreparedResampler::window_resource_requirements(adapted_btrack_sinc(plan),provider,resources))return false;
    plan.bytes=resources.owned_bytes;
    return true;
}
void require_adapted_btrack_clocks(NumericOperationPolicy& policy,NumericOperationPorts inputs,const AdaptedBTrackPlan& plan) {
    const auto direction=domain::PortDirection::Input;
    policy.clocks.push_back({direction,0,0,NumericOperationClockKind::SampleRate,double(plan.sample_rate),false});
    for(const auto& input:inputs){
        if(input.id!=1)continue;
        policy.clocks.push_back({direction,1,0,NumericOperationClockKind::MatchInput,0,false});
        if(plan.kind==AdaptedBTrackKind::Onset)policy.axis_matches.push_back({direction,1,0,0,0,true,true});
    }
}
}
dsp_kernels::ResamplingWindowConfig adapted_btrack_sinc(const AdaptedBTrackPlan& p) noexcept {
    return {p.history,512,1,dsp_kernels::ResamplingWindowMode::SincBestQuality,1,dsp_kernels::NumericalPrecision::DesktopReference};
}
bool adapted_btrack_storage(AdaptedBTrackPlan& p,const dsp_kernels::ResamplerBackendFactory* provider) noexcept {
    std::size_t extra=0;
    if(p.kind==AdaptedBTrackKind::Onset)return p.energy || dsp_kernels::PreparedSpectralDescriptor::storage_bytes(p.frame/2+1,p.bytes);
    if(p.kind==AdaptedBTrackKind::History)return ScalarHistory::storage_bytes(p.history,p.bytes);
    if(p.kind==AdaptedBTrackKind::Resample)return resampling_storage(p,provider);
    if(p.kind==AdaptedBTrackKind::Comb)
        return dsp_kernels::PreparedSpectralAutocorrelation::storage_bytes(512,observation_config(),p.bytes);
    if(!PreparedCombTempoTransition::storage_bytes(p.tempo,p.bytes))return false;
    return p.kind!=AdaptedBTrackKind::Decision ||
        (PreparedBeatPrediction::storage_bytes(p.history,p.initial_period,p.tightness,p.alpha,extra) && numeric_operation_add_bytes(p.bytes,extra));
}
NumericOperationPolicy adapted_btrack_policy(const dataflow_runtime::NumericOperationNodeView& n) {
    NumericOperationPolicy p;p.mode=NumericOperationMode::ContinuingStream;p.match=NumericInputMatch::SessionSequence;
    p.session=NumericInputSession::SharedProvenance;p.arithmetic_failure=NumericOperationFailure::ResetState;
    for(const auto& input:n.inputs){
        const bool held=n.kind=="AdaptedBTrackBeatDecision" && input.id;
        p.inputs.push_back({input.id,held?NumericInputUse::HeldValue:NumericInputUse::Frame,!held,ValueDomain::FiniteOnly});
    }
    AdaptedBTrackPlan plan;if(!adapted_btrack_settings(n,plan))return {};
    require_adapted_btrack_clocks(p,n.inputs,plan);
    p.output_values.assign(n.outputs.size(),ValueDomain::FiniteOnly);return p;
}
domain::ProcessingSupport assess_adapted_btrack(const dataflow_runtime::NumericOperationNodeView& n,const NumericOperationProfile& profile,
    const dsp_kernels::ResamplerBackendFactory* provider) noexcept {
    domain::ProcessingSupport s;AdaptedBTrackPlan p;
    if(!valid_contracts(n.inputs,profile.admission.frame) || !valid_contracts(n.outputs,profile.admission.frame))return {};
    if(!adapted_btrack_plan(n,p) || !adapted_btrack_storage(p,provider) ||
        !numeric_operation_descriptor_required_bytes(n,profile.admission,s.resources.plan_bytes) ||
        !numeric_operation_add_bytes(s.resources.plan_bytes,sizeof(AdaptedBTrackOperation)))return {};
    s.resources.scratch_bytes=p.bytes;s.resources.stack_bytes=dsp_kernels::numeric_reference_stack_bytes;s.supported=true;return s;
}
bool AdaptedBTrackOperation::prepare_kernel() {
    if(plan_.kind==AdaptedBTrackKind::Onset){
        PredictiveOnsetParameters c;if(!predictive_onset_parameters(PredictiveOnsetMethod(plan_.method),plan_.frame,c))return false;
        return plan_.energy?energy_.prepare(c.energy):spectral_.prepare(plan_.frame/2+1,c.spectral);
    }
    if(plan_.kind==AdaptedBTrackKind::History)return history_.prepare(plan_.history);
    if(plan_.kind==AdaptedBTrackKind::Comb)return tempo_.prepare(plan_.tempo) &&
        autocorrelation_.prepare(512,observation_config()) && response_kernel_.prepare(plan_.tempo);
    if(plan_.kind==AdaptedBTrackKind::Decision)return tempo_.prepare(plan_.tempo) &&
        prediction_.prepare(plan_.history,plan_.initial_period,plan_.tightness,plan_.alpha);
    resampler_=std::make_unique<dsp_kernels::PreparedResampler>();return resampler_->prepare_window(adapted_btrack_sinc(plan_),provider_.get());
}
bool AdaptedBTrackOperation::prepare(const dataflow_runtime::NumericOperationNode& n,std::shared_ptr<const dsp_kernels::ResamplerBackendFactory> provider) {
    if(!adapted_btrack_plan(definition_view(n),plan_))return false;
    if(plan_.kind==AdaptedBTrackKind::Resample)provider_=std::move(provider);
    if(!adapted_btrack_storage(plan_,provider_.get()) || !prepare_kernel() || workspace_bytes()>plan_.bytes)return false;
    reset();return true;
}
std::unique_ptr<AdapterOperation> prepare_adapted_btrack(const dataflow_runtime::NumericOperationNode& n,
    std::shared_ptr<const dsp_kernels::ResamplerBackendFactory> provider) {
    auto result=std::make_unique<AdaptedBTrackOperation>();if(!result->prepare(n,std::move(provider)))return {};return result;
}
std::size_t AdaptedBTrackOperation::workspace_bytes() const noexcept {
    return spectral_.workspace_bytes()+history_.workspace_bytes()+tempo_.workspace_bytes()+prediction_.workspace_bytes()+autocorrelation_.workspace_bytes()+
        (resampler_?resampler_->resources().owned_bytes:0);
}
std::unique_ptr<PreparedNumericOperation> AdaptedBTrackOperation::clone() const {
    auto next=std::make_unique<AdaptedBTrackOperation>();next->bind(descriptor_,admission_);
    copy_numeric_state(*next);next->provider_=provider_;
    if(resampler_){next->resampler_=std::make_unique<dsp_kernels::PreparedResampler>(*resampler_);if(!next->resampler_->copy_state_from(*resampler_))return {};}
    return next;
}
void AdaptedBTrackOperation::copy_numeric_state(AdaptedBTrackOperation& next) const {
    next.plan_=plan_;next.spectral_=spectral_;next.energy_=energy_;next.history_=history_;next.tempo_=tempo_;
    next.prediction_=prediction_;next.prediction_result_=prediction_result_;next.resampled_=resampled_;
    next.applied_tempo_=applied_tempo_;next.applied_fixed_=applied_fixed_;next.scalar_=scalar_;next.adjusted_=adjusted_;next.observed_=observed_;next.frames_=frames_;next.silent_frames_=silent_frames_;
    next.session_begin_=session_begin_;next.discarded_observation_=discarded_observation_;next.snapshot_phase_=snapshot_phase_;
    next.last_tempo_receipt_=last_tempo_receipt_;
    copy_comb_observation_state(next);
}
void AdaptedBTrackOperation::copy_comb_observation_state(AdaptedBTrackOperation& next) const {
    next.autocorrelation_=autocorrelation_;next.response_kernel_=response_kernel_;
    next.threshold_=threshold_;next.balanced_=balanced_;next.observations_=observations_;
    next.response_=response_;next.filtered_response_=filtered_response_;
}
void AdaptedBTrackOperation::reset() noexcept {
    spectral_.reset();energy_.reset();history_.clear();tempo_.reset();prediction_.reset(plan_.initial_period);
    if(resampler_)resampler_->reset();
    resampled_.fill(0);scalar_=adjusted_=0;observed_=false;frames_=silent_frames_=0;prediction_result_={};applied_tempo_.reset();applied_fixed_.reset();
    session_begin_.reset();discarded_observation_.reset();snapshot_phase_=0;
    last_tempo_receipt_.reset();tempo_updated_=false;
}
Status AdaptedBTrackOperation::copy_state_from(const PreparedNumericOperation&) noexcept {reset();return Status::incompatible_contract;}
}
