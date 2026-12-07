// SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapted_btrack_operations.h"
#include "composition_support.h"
#include "frame_operation_io.h"
#include "parameter_values.h"
#include <cmath>

namespace rhythm_graph_adapters::detail {
using namespace signal_contracts;
std::size_t adapted_btrack_outputs(const AdaptedBTrackPlan& plan) noexcept {
    const auto k=plan.kind;
    if(k==AdaptedBTrackKind::Onset)return 3;
    if(k==AdaptedBTrackKind::History)return 2;
    if(k==AdaptedBTrackKind::Comb)return 4;
    return k==AdaptedBTrackKind::Decision?(plan.tempo_update_receipt?10:9):1;
}
namespace {
std::size_t rows(const AdaptedBTrackPlan& p,domain::PortId port) noexcept {
    if(p.kind==AdaptedBTrackKind::History && port==1)return p.history;
    if(p.kind==AdaptedBTrackKind::Resample)return 512;
    if(p.kind==AdaptedBTrackKind::Comb)return port==1?128:port==2?512:41;
    if(p.kind==AdaptedBTrackKind::Decision)return port==4?p.history:port==7?41:1;
    return 1;
}
void coordinates(NumericContract& c,const AdaptedBTrackPlan& p,domain::PortId port) noexcept {
    const auto count=std::int64_t(p.history),hop=std::int64_t(p.hop);const auto fs=std::uint64_t(p.sample_rate);
    if((p.kind==AdaptedBTrackKind::History && port==1) || (p.kind==AdaptedBTrackKind::Decision && port==4)){
        c.shape.axes[0]=Axis::Time;c.coordinates[0]={CoordinateMode::Regular,NumericUnit::Seconds,{-(count-1)*hop,fs},{hop,fs}};
    }
    if(p.kind==AdaptedBTrackKind::Resample){
        c.shape.axes[0]=Axis::Time;c.coordinates[0]={CoordinateMode::Regular,NumericUnit::Seconds,{-(count-1)*hop,fs},{count*hop,512*fs}};
    }
    if(p.kind==AdaptedBTrackKind::Comb && port==2)c.coordinates[0]={CoordinateMode::Regular,NumericUnit::Seconds,{0,1},{count*hop,512*fs}};
    if(p.kind==AdaptedBTrackKind::Comb && port==1)c.coordinates[0]={CoordinateMode::Regular,NumericUnit::Frames,{1,1},{1,1}};
}
Status append_outputs(domain::ConfiguredProcessingNode& n,const AdaptedBTrackPlan& p,const ClockContract& clock,
    const FrameLimits& limits,std::size_t metadata) {
    const std::array<std::uint32_t,1> channels{0};
    for(std::size_t i=0;i<adapted_btrack_outputs(p);++i){
        domain::OwnedProcessingContract owned;const auto c=adapted_btrack_output(p,domain::PortId(i),clock,channels);
        const auto status=domain::own_processing_contract(c,limits,metadata,owned);if(status!=Status::ok)return status;
        n.outputs.push_back({domain::PortId(i),domain::PortDirection::Output,std::move(owned)});
    }
    return Status::ok;
}
}
NumericContract adapted_btrack_output(const AdaptedBTrackPlan& p,domain::PortId port,
    const ClockContract& clock,std::span<const std::uint32_t> channels) {
    NumericContract c;c.dtype=DType::Float32;c.channel_order=channels;c.clock=clock;c.unit=NumericUnit::Values;
    const auto size=rows(p,port);c.shape.rank=size==1?Rank::Scalar:Rank::Vector;
    c.shape.extents={ExtentBounds{size,size},ExtentBounds{1,1}};
    if(p.kind==AdaptedBTrackKind::Decision && (port==5 || port==6))c.dtype=DType::Int64;
    if(p.kind==AdaptedBTrackKind::Decision && port==8)c.dtype=DType::UInt8;
    c.representation.alignment=c.dtype==DType::Int64?alignof(std::int64_t):c.dtype==DType::UInt8?1:alignof(float);
    if(size>1)c.shape.axes[0]=Axis::Declared;
    coordinates(c,p,port);return c;
}
Status make_adapted_btrack_node(domain::NodeId id,std::string_view kind,std::span<const domain::ProcessingPort> inputs,
    domain::TransformProcessingParameters parameters,const FrameLimits& limits,std::size_t metadata,domain::ConfiguredProcessingNode& output) {
    domain::ConfiguredProcessingNode n;n.id=id;n.kind=kind;n.parameters=std::move(parameters);n.inputs.assign(inputs.begin(),inputs.end());
    AdaptedBTrackPlan p;NumericContract source;
    if(!adapted_btrack_settings(composition_view(n),p) || !composition_numeric_port(n,true,0,source))return Status::invalid_argument;
    const auto status=append_outputs(n,p,source.clock,limits,metadata);if(status!=Status::ok)return status;
    if(!adapted_btrack_plan(composition_view(n),p))return Status::incompatible_contract;
    output=std::move(n);return Status::ok;
}
}
