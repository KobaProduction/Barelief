// SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapted_btrack_operations.h"
#include "frame_operation_io.h"
#include "parameter_values.h"
#include <cmath>
#include <algorithm>

namespace rhythm_graph_adapters::detail {
using namespace signal_contracts;
using namespace rhythm_reference_ports;
bool adapted_btrack_kind(std::string_view k) noexcept {
    return k=="AdaptedBTrackOnset" || k=="AdaptedBTrackHistory" || k=="AdaptedBTrackHistoryResample" ||
        k=="AdaptedBTrackCombObservation" || k=="AdaptedBTrackBeatDecision";
}
namespace {
AdaptedBTrackKind selected_kind(std::string_view k) noexcept {
    if(k=="AdaptedBTrackHistory")return AdaptedBTrackKind::History;
    if(k=="AdaptedBTrackHistoryResample")return AdaptedBTrackKind::Resample;
    if(k=="AdaptedBTrackCombObservation")return AdaptedBTrackKind::Comb;
    return k=="AdaptedBTrackBeatDecision"?AdaptedBTrackKind::Decision:AdaptedBTrackKind::Onset;
}
bool unique_ports(dataflow_runtime::NumericOperationPorts ports) noexcept {
    for(std::size_t i=0;i<ports.size();++i)
        for(std::size_t j=0;j<i;++j)if(ports[i].id==ports[j].id)return false;
    return true;
}
bool settings(const dataflow_runtime::NumericOperationNodeView& n,AdaptedBTrackPlan& p) noexcept {
    return integer_parameter(n,"sample_rate",36000,p.sample_rate) && p.sample_rate>0 && p.sample_rate<=UINT32_MAX &&
        integer_parameter(n,"hop_samples",600,p.hop) && p.hop>0 && p.hop<=p.sample_rate &&
        integer_parameter(n,"frame_samples",4096,p.frame) && p.frame>=2 && p.frame%2==0 && p.frame<=1048576 &&
        integer_parameter(n,"history_size",360,p.history) && p.history>=4 && p.history<=1048576 &&
        integer_parameter(n,"method",6,p.method) && p.method<=9 &&
        integer_parameter(n,"refresh_frames",0,p.refresh) && p.refresh<=UINT32_MAX &&
        scalar_parameter(n,"minimum_bpm",80,p.tempo.minimum_bpm) && scalar_parameter(n,"maximum_bpm",160,p.tempo.maximum_bpm) &&
        scalar_parameter(n,"preferred_bpm",120,p.tempo.preferred_bpm) &&
        scalar_parameter(n,"alpha",.9f,p.alpha) && scalar_parameter(n,"tightness",5,p.tightness);
}
bool vector(const NumericBufferContract& c,std::size_t size) noexcept {
    return c.dtype==DType::Float32 && c.plane_count==1 && c.shape.rank==Rank::Vector &&
        c.shape.extents[0]==ExtentBounds{size,size} && c.shape.extents[1]==ExtentBounds{1,1} &&
        c.representation.encoding==StorageEncoding::Native;
}
bool history_vector(NumericBufferContract c,std::size_t size) noexcept {
    if(c.shape.extents[0].maximum!=size || c.shape.extents[0].minimum>size)return false;
    c.shape.extents[0].minimum=size;return vector(c,size);
}
bool scalar(const NumericBufferContract& c,DType dtype=DType::Float32) noexcept {
    return c.dtype==dtype && c.plane_count==1 && c.shape.rank==Rank::Scalar &&
        c.representation.encoding==StorageEncoding::Native && c.representation.normalization==Normalization::None;
}
bool first_input(const NumericBufferContract& c,const AdaptedBTrackPlan& p) noexcept {
    if(p.kind==AdaptedBTrackKind::Onset)return vector(c,p.energy?p.frame:p.frame/2+1);
    if(p.kind==AdaptedBTrackKind::Resample)return history_vector(c,p.history);
    if(p.kind==AdaptedBTrackKind::Comb)return vector(c,512);
    return scalar(c);
}
bool input(const dataflow_runtime::NumericOperationNodeView& n,const AdaptedBTrackPlan& p,domain::PortId port) noexcept {
    NumericBufferContract c,first;if(!numeric_port(n,true,port,c) || !numeric_port(n,true,0,first))return false;
    if(!port)return first_input(c,p);
    if(port==1 && p.kind==AdaptedBTrackKind::Onset)return !p.energy && vector(c,p.frame/2+1);
    if(port==1 && p.kind==AdaptedBTrackKind::Decision)return vector(c,41);
    return p.kind==AdaptedBTrackKind::Decision && ((port==11 && scalar(c)) || (port==12 && scalar(c,DType::UInt8)));
}
bool inputs(const dataflow_runtime::NumericOperationNodeView& n,const AdaptedBTrackPlan& p) noexcept {
    NumericBufferContract c;if(!numeric_port(n,true,0,c) || !first_input(c,p))return false;
    if(p.kind==AdaptedBTrackKind::Onset && !p.energy && !numeric_port(n,true,1,c))return false;
    if(n.inputs.size()>4)return false;
    for(std::size_t i=0;i<n.inputs.size();++i){
        if(!input(n,p,n.inputs[i].id))return false;
    }
    return unique_ports(n.inputs);
}
bool tempo_receipt_setting(const dataflow_runtime::NumericOperationNodeView& node,AdaptedBTrackPlan& plan) noexcept {
    const auto* value=parameter(node,"tempo_update_receipt");
    if(!value)return true;
    const auto* enabled=std::get_if<bool>(value);
    if(!enabled || plan.kind!=AdaptedBTrackKind::Decision)return false;
    plan.tempo_update_receipt=*enabled;
    return true;
}
}
bool adapted_btrack_settings(const dataflow_runtime::NumericOperationNodeView& n,AdaptedBTrackPlan& p) noexcept {
    p={};if(!adapted_btrack_kind(n.kind) || !settings(n,p))return false;
    p.kind=selected_kind(n.kind);
    p.energy=p.method<2;p.tempo.frame_rate=float(p.sample_rate)/float(p.hop);
    p.tempo.resampled_frame_rate=p.tempo.frame_rate*512.f/float(p.history);
    if(!p.refresh)p.refresh=std::size_t(std::max(1.,std::ceil(.2*double(p.sample_rate)/double(p.hop))));
    p.initial_period=std::round(60.f*p.tempo.frame_rate/p.tempo.preferred_bpm);
    std::size_t bytes=0;
    return tempo_receipt_setting(n,p) && PreparedCombTempoTransition::storage_bytes(p.tempo,bytes) &&
        PreparedBeatPrediction::storage_bytes(p.history,std::round(60.f*p.tempo.frame_rate/p.tempo.minimum_bpm),p.tightness,p.alpha,bytes);
}
bool adapted_btrack_plan(const dataflow_runtime::NumericOperationNodeView& n,AdaptedBTrackPlan& p) noexcept {
    if(!adapted_btrack_settings(n,p) || !inputs(n,p) || n.outputs.size()!=adapted_btrack_outputs(p))return false;
    const std::array<std::uint32_t,1> channels{0};
    for(std::size_t i=0;i<n.outputs.size();++i){
        NumericBufferContract output;
        const auto expected=adapted_btrack_output(p,domain::PortId(i),{},channels);
        if(!numeric_port(n,false,domain::PortId(i),output) || output.dtype!=expected.dtype ||
           output.plane_count!=1 || output.shape.rank!=expected.shape.rank || output.shape.extents!=expected.shape.extents ||
           output.representation!=expected.representation)return false;
    }
    return true;
}
}
