// SPDX-License-Identifier: AGPL-3.0-or-later
#include "pcm_stage_operations.h"
#include "pcm_stage_buffers.h"
#include "frame_operation_io.h"
#include <dsp_kernels/correlation.h>
#include <algorithm>

namespace rhythm_graph_adapters::detail {
using namespace rhythm_reference_ports;
using namespace dataflow_runtime;
using namespace signal_contracts;
namespace {
void begin_progression(ContextAcfProgress* progression,NumericOperationControl control) noexcept {
    if(!progression)return;
    progression->work=ContextAcfWork::None;
    if(!control.enabled || control.reset || control.event!=NumericOperationEvent::Continue)progression->abandon();
}
void finish_frame_publication(Status status,std::span<NumericOperationOutput> outputs,ContextAcfProgress* progression,
    const NumericOperationInput* raw) noexcept {
    if(status!=Status::ok)invalidate_outputs(outputs);
    else if(progression)progression->commit(raw->origin);
}
}
ContextAcfResult context_autocorrelation(std::span<const float> raw,bool due,std::span<float> output) noexcept {
    // In a 480-value window, each product is bounded by 2^100. Every
    // partial bound k * 2^100 is representable, so Float32 cannot overflow.
    if(!due && std::ranges::all_of(raw,[](float value){return value>=-0x1p50f && value<=0x1p50f;}))
        return ContextAcfResult::Skipped;
    return dsp_kernels::linear_crosscorrelation(raw,raw,0,output,dsp_kernels::CorrelationNormalization::Unbiased)?
        ContextAcfResult::Computed:ContextAcfResult::Refused;
}
bool PcmStageOperation::calculate(std::span<const NumericOperationInput> inputs,const PcmStageControls& controls) noexcept {
    offsets_count_=0;tatum_=0;
    if(plan_.kind==PcmStageKind::Tracker)return std::get<PreparedContextBeatTracker>(kernel_).process(
        input_at(inputs,context_tracker_ports::reversed_weighted_history)->contiguous_float32,
        input_at(inputs,context_tracker_ports::autocorrelation_input)->contiguous_float32,scratch_,offsets_count_);
    return calculate_sequence(inputs,controls);
}
bool PcmStageOperation::calculate_sequence(std::span<const NumericOperationInput> inputs,const PcmStageControls& controls) noexcept {
    std::uint8_t silent=0;
    if(load_element(input_at(inputs,context_sequence_ports::silence)->value,{0,0,0},silent)!=Status::ok)return false;
    if(!advance_sequence(inputs,silent!=0))return false;
    if(controls.poll_tatum)tatum_=std::get<PreparedContextBeatSequence>(kernel_).poll_tatum();return true;
}
bool PcmStageOperation::advance_sequence(std::span<const NumericOperationInput> inputs,bool silent) noexcept {
    auto& source=std::get<PreparedContextBeatSequence>(kernel_);
    const auto weighted=input_at(inputs,context_sequence_ports::reversed_weighted_history)->contiguous_float32;
    if(!plan_.private_autocorrelation())return source.process(weighted,
        input_at(inputs,context_sequence_ports::autocorrelation_input)->contiguous_float32,silent,beat_);
    if(!source.update_due())return source.process_between_updates(weighted,silent,beat_);
    return source.process(weighted,scratch_,silent,beat_);
}
bool PcmStageOperation::prepare_autocorrelation(const NumericOperationInput& raw) noexcept {
    const auto& sequence=std::get<PreparedContextBeatSequence>(kernel_);
    if(progression_ && progression_->accumulate(raw,sequence.next_update_slot(),scratch_)){
        progression_->work=ContextAcfWork::Slice;
        return true;
    }
    const auto full=context_autocorrelation(raw.contiguous_float32,sequence.update_due(),scratch_);
    if(progression_ && full!=ContextAcfResult::Skipped)
        progression_->work=full==ContextAcfResult::Computed?ContextAcfWork::Full:ContextAcfWork::RefusedFull;
    return full!=ContextAcfResult::Refused;
}
Status PcmStageOperation::process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
    NumericOperationControl control) noexcept {
    invalidate_outputs(outputs);
    begin_progression(progression_.get(),control);
    if(unsigned(control.event)>unsigned(NumericOperationEvent::EndOfStream))return Status::invalid_argument;
    const auto stamp=operation_frame_stamp(input_at(inputs,0),control.enabled && plan_.preserve_source_extent);
    if(!control.enabled){
        if(!output_contracts_match(outputs) || !pcm_stage_buffers_disjoint(inputs,outputs))return Status::invalid_argument;
        return publish_disabled(outputs,stamp);
    }
    const auto status=process_enabled(inputs,outputs,control,stamp);
    if(progression_ && status!=Status::ok)progression_->abandon();
    return status;
}
Status PcmStageOperation::process_enabled(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
    NumericOperationControl control,const NumericOperationOrigin& stamp) noexcept {
    PcmStageControls controls;bool has_frame=false;
    const auto validation=validate_call(inputs,outputs,controls,has_frame,control.event);
    if(validation!=Status::ok || !has_frame)return validation;
    const auto* raw=input_at(inputs,context_sequence_ports::history_input);
    if(plan_.private_autocorrelation() && !prepare_autocorrelation(*raw))return Status::unavailable;
    if(!apply_controls(controls) || !calculate(inputs,controls))return Status::invalid_argument;
    // Outputs represent a window/frame stage, not the incoming hop's interval.
    const auto status=publish(inputs,outputs,stamp);
    finish_frame_publication(status,outputs,progression_.get(),raw);
    return status;
}
Status PcmStageOperation::publish_disabled(std::span<NumericOperationOutput> outputs,const dataflow_runtime::NumericOperationOrigin& stamp) const noexcept {
    auto status=prepare_output_views(outputs);if(status!=Status::ok)return status;
    for(auto& output:outputs){
        status=fill_silence(output.value,limits_);if(status!=Status::ok){invalidate_outputs(outputs);return status;}
        output.origin=stamp;output.status=Status::ok;
    }
    return Status::ok;
}
}
