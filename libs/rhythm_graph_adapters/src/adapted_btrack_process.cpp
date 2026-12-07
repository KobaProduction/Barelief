// SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapted_btrack_operations.h"
#include "frame_operation_io.h"
#include "parameter_values.h"
#include <algorithm>
#include <cmath>

namespace rhythm_graph_adapters::detail {
using namespace dataflow_runtime;
using namespace signal_contracts;
namespace {
Status validate_scalar(const NumericOperationInput& input,const NumericOperationNodeView& n,const FrameLimits& limits) noexcept {
    NumericBufferContract c;if(!numeric_port(n,true,input.port,c) || !input.value.contract ||
        !same_contract(*input.value.contract,c))return Status::incompatible_contract;
    return validate_view(input.value,limits);
}
bool unique_ports(std::span<const NumericOperationInput> inputs) noexcept {
    for(std::size_t i=0;i<inputs.size();++i)
        for(std::size_t j=0;j<i;++j)if(inputs[i].port==inputs[j].port)return false;
    return true;
}
Status validate_input(const NumericOperationInput& v,const NumericOperationInput& first,const dataflow_runtime::NumericOperationNodeView& n,
    const AdaptedBTrackPlan& p,const FrameLimits& limits) noexcept {
    NumericBufferContract c;if(!numeric_port(n,true,v.port,c))return Status::incompatible_contract;
    const bool held=p.kind==AdaptedBTrackKind::Decision && v.port;
    if(v.status!=Status::ok)return held?Status::ok:Status::unavailable;
    if(!held && !equal_frame_identity(v,first))return Status::incompatible_contract;
    if(p.kind==AdaptedBTrackKind::Resample){
        const auto status=validate_vector(v,p.history,c,limits);if(status!=Status::ok)return status;
        return v.value.actual[0]==p.history?Status::ok:Status::unavailable;
    }
    return c.shape.rank==Rank::Scalar?validate_scalar(v,n,limits):
        validate_frame_vector(v,n,std::size_t(c.shape.extents[0].maximum),limits,v.port==0 && p.kind==AdaptedBTrackKind::Onset && !p.energy);
}
bool read_controls(std::span<const NumericOperationInput> inputs,float& tempo,std::uint8_t& mode) noexcept {
    const auto* bpm=input_at(inputs,11);const auto* fixed=input_at(inputs,12);
    if(bpm && bpm->status==Status::ok && load_element(bpm->value,{},tempo)!=Status::ok)return false;
    return !fixed || fixed->status!=Status::ok || load_element(fixed->value,{},mode)==Status::ok;
}
bool tempo_requested(std::span<const NumericOperationInput> inputs) noexcept {
    const auto* input=input_at(inputs,11);return input && input->status==Status::ok;
}
Status output_views(std::span<NumericOperationOutput> outputs,const FrameLimits& limits) noexcept {
    for(const auto& output:outputs){const auto status=validate_mutable(output.value,limits);if(status!=Status::ok)return status;}
    return Status::ok;
}
}
Status AdaptedBTrackOperation::validate_bound_input(const NumericOperationInput& input,const NumericOperationInput& first,
    const dataflow_runtime::NumericOperationNodeView& node,bool restart) const noexcept {
    const auto status=validate_input(input,first,node,plan_,limits_);
    if(status!=Status::ok)return status;
    if(plan_.kind==AdaptedBTrackKind::Decision && input.port==1 && input.status==Status::ok &&
        future_evidence(input,first,restart))return Status::incompatible_contract;
    return Status::ok;
}
Status AdaptedBTrackOperation::validate(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,bool restart) const noexcept {
    const auto n=definition_view(descriptor_->node);const auto* first=input_at(inputs,0);
    if(!first || first->status!=Status::ok)return Status::unavailable;
    if(plan_.kind==AdaptedBTrackKind::Onset && !plan_.energy && !input_at(inputs,1))return Status::unavailable;
    if(!unique_ports(inputs))return Status::invalid_argument;
    for(const auto& v:inputs){
        const auto status=validate_bound_input(v,*first,n,restart);if(status!=Status::ok)return status;
    }
    return output_views(outputs,limits_);
}bool AdaptedBTrackOperation::controls(std::span<const NumericOperationInput> inputs) noexcept {
    float tempo=applied_tempo_.value_or(plan_.tempo.preferred_bpm);std::uint8_t mode=applied_fixed_.value_or(false)?1:0;
    if(!read_controls(inputs,tempo,mode))return false;
    if(!std::isfinite(tempo) || tempo<plan_.tempo.minimum_bpm || tempo>plan_.tempo.maximum_bpm || mode>1)return false;
    return apply_tempo_controls(tempo,mode,tempo_requested(inputs));
}
bool AdaptedBTrackOperation::apply_tempo_controls(float tempo,std::uint8_t mode,bool requested) noexcept {
    const bool changed=requested && (!applied_tempo_ || tempo!=*applied_tempo_);
    if(changed && (!tempo_.set_tempo(tempo) || !prediction_.indicate_tempo(std::round(60.f*plan_.tempo.frame_rate/tempo))))return false;
    if(!apply_fixed_tempo(mode!=0,tempo,changed))return false;
    if(requested)applied_tempo_=tempo;
    applied_fixed_=mode!=0;return true;
}
bool AdaptedBTrackOperation::apply_fixed_tempo(bool fixed,float tempo,bool changed) noexcept {
    if(fixed && (changed || !applied_fixed_.value_or(false)))return tempo_.fix_tempo(tempo);
    if(!fixed && applied_fixed_.value_or(false))tempo_.release_tempo();
    return true;
}
bool AdaptedBTrackOperation::decision(std::span<const NumericOperationInput> inputs) noexcept {
    float onset=0;if(load_element(input_at(inputs,0)->value,{},onset)!=Status::ok || !std::isfinite(onset) || onset<0 || !controls(inputs))return false;
    observe_onset(onset);
    if(!prediction_.process(onset,prediction_result_))return false;
    const auto* evidence=input_at(inputs,1);
    if(!prediction_result_.beat_due || !evidence || evidence->status!=Status::ok)return true;
    if(obsolete_evidence(*evidence,*input_at(inputs,0)))return true;
    return update_period(*evidence);
}
void AdaptedBTrackOperation::prepare_session(std::span<const NumericOperationInput> inputs,bool restart) noexcept {
    if(restart)reset();
    const auto* first=input_at(inputs,0);if(session_begin_ || !first || first->status!=Status::ok)return;
    session_begin_=first->origin;
    const auto* evidence=input_at(inputs,1);
    if(restart && evidence && evidence->status==Status::ok && !equal_frame_identity(*evidence,*first))
        discarded_observation_=evidence->origin;
}
bool AdaptedBTrackOperation::obsolete_evidence(const NumericOperationInput& evidence,const NumericOperationInput& first) const noexcept {
    return !numeric_operation_same_session(evidence.origin,first.origin) ||
        (session_begin_ && numeric_operation_precedes(evidence.origin,*session_begin_)) ||
        (discarded_observation_ && numeric_operation_same_observation(*discarded_observation_,evidence.origin));
}
bool AdaptedBTrackOperation::future_evidence(const NumericOperationInput& evidence,const NumericOperationInput& first,bool restart) const noexcept {
    if(restart && !equal_frame_identity(evidence,first))return false;
    return !obsolete_evidence(evidence,first) && numeric_operation_precedes(first.origin,evidence.origin);
}
void AdaptedBTrackOperation::observe_onset(float onset) noexcept {
    if(frames_<plan_.history)++frames_;
    if(onset>.0001f){observed_=true;silent_frames_=0;return;}
    if(silent_frames_<plan_.history)++silent_frames_;
    if(silent_frames_==plan_.history)observed_=false;
}
bool AdaptedBTrackOperation::update_period(const NumericOperationInput& observation) noexcept {
    const auto evidence=observation.contiguous_float32;
    // An available zero comb supplies no likelihood for a tempo update.
    if(evidence.size()==tempo_.state_probabilities().size() &&
        std::ranges::all_of(evidence,[](float value){return value==0.f;}))return true;
    float period=0;
    if(!tempo_.advance_observations(evidence,period) || !prediction_.set_period(period))return false;
    prediction_result_.period_frames=period;
    remember_tempo_update(observation.origin);
    return true;
}
void AdaptedBTrackOperation::remember_tempo_update(const NumericOperationOrigin& origin) noexcept {
    if(!plan_.tempo_update_receipt || applied_fixed_.value_or(false) ||
        (last_tempo_receipt_ && !numeric_operation_precedes(*last_tempo_receipt_,origin)))return;
    last_tempo_receipt_=origin;
    tempo_updated_=true;
}
bool AdaptedBTrackOperation::calculate_onset(std::span<const NumericOperationInput> inputs) noexcept {
    const auto& first=*input_at(inputs,0);
    if(plan_.energy)return energy_.process(first.contiguous_float32,scalar_);
    const auto* phase=input_at(inputs,1);return phase && phase->status==Status::ok &&
        spectral_.process_polar(first.contiguous_float32,phase->contiguous_float32,scalar_);
}
bool AdaptedBTrackOperation::push_history(const NumericOperationInput& first) noexcept {
    float value=0;if(load_element(first.value,{},value)!=Status::ok)return false;
    scalar_=adjusted_btrack_onset(value);if(!std::isfinite(scalar_))return false;
    history_.push(scalar_);return true;
}
bool AdaptedBTrackOperation::analyze_observations(std::span<const float> samples) noexcept {
    using namespace rhythm_reference_ports;
    return btrack_adaptive_threshold(samples,threshold_) && autocorrelation_.process(threshold_,balanced_) &&
        response_kernel_.process(balanced_,response_) && btrack_adaptive_threshold(response_,filtered_response_) &&
        btrack_comb_observations(filtered_response_,observations_,plan_.tempo);
}
bool AdaptedBTrackOperation::calculate(std::span<const NumericOperationInput> inputs) noexcept {
    const auto& first=*input_at(inputs,0);
    if(plan_.kind==AdaptedBTrackKind::Onset){
        if(!calculate_onset(inputs))return false;adjusted_=adjusted_btrack_onset(scalar_);return std::isfinite(adjusted_);
    }
    if(plan_.kind==AdaptedBTrackKind::History)return push_history(first);
    if(plan_.kind==AdaptedBTrackKind::Comb)return analyze_observations(first.contiguous_float32);
    if(plan_.kind==AdaptedBTrackKind::Decision)return decision(inputs);
    std::size_t written=0;return resampler_->process_window(first.contiguous_float32,plan_.history,resampled_,512,written) && written==512;
}
Status AdaptedBTrackOperation::process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
    NumericOperationControl control) noexcept {
    invalidate_outputs(outputs);
    if(unsigned(control.event)>unsigned(NumericOperationEvent::EndOfStream) || !output_contracts_match(outputs) ||
        !disjoint_operation_buffers(inputs,outputs) || !proof_buffers_disjoint(inputs,outputs))return Status::invalid_argument;
    if(control.event==NumericOperationEvent::EndOfStream && inputs.empty())return Status::ok;
    if(!control.enabled){
        if(!input_at(inputs,0))return Status::unavailable;
        return publish_disabled(outputs,operation_frame_stamp(input_at(inputs,0),false));
    }
    return process_validated(inputs,outputs,control.reset);
}
Status AdaptedBTrackOperation::publish_disabled(std::span<NumericOperationOutput> outputs,const NumericOperationOrigin& stamp) const noexcept {
    for(auto& o:outputs){
        if(plan_.tempo_update_receipt && o.port==9)continue;
        o.value.actual={std::size_t(o.value.contract->shape.extents[0].maximum),std::size_t(o.value.contract->shape.extents[1].maximum)};
        const auto status=fill_silence(o.value,limits_);if(status!=Status::ok){invalidate_outputs(outputs);return status;}
        o.origin=stamp;o.status=Status::ok;
    }
    return Status::ok;
}
Status AdaptedBTrackOperation::process_validated(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,bool restart) noexcept {
    const auto status=validate(inputs,outputs,restart);if(status!=Status::ok)return status;
    prepare_session(inputs,restart);
    tempo_updated_=false;
    if(!calculate(inputs)){reset();return Status::invalid_argument;}
    const auto result=publish(outputs,operation_frame_stamp(input_at(inputs,0),true));
    if(result!=Status::ok){invalidate_outputs(outputs);reset();}return result;
}
}
