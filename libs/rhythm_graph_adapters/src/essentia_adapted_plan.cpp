// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_operations.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <type_traits>
#include <utility>
namespace rhythm_graph_adapters::detail {
using namespace signal_contracts;
namespace {
constexpr std::array<std::string_view,7> names{"EssentiaSharedFeatures","EssentiaSharedOnsetRate","EssentiaSharedPulseTempo","EssentiaSharedLegacy","EssentiaSharedLoopDecision","EssentiaSharedTrajectory","EssentiaSharedDanceability"};
BatchShape scalar(DType type=DType::Float32) noexcept {return {Rank::Scalar,1,1,type};}
BatchShape vector(std::size_t n,bool variable=false,DType type=DType::Float32) noexcept {return {Rank::Vector,n,1,type,variable};}
bool input(const dataflow_runtime::NumericOperationNodeView& n,std::size_t id,Rank rank,NumericBufferContract& c) noexcept {
    return numeric_port(n,true,domain::PortId(id),c) && c.dtype==DType::Float32 && c.shape.rank==rank &&
        c.plane_count==1 && c.representation.encoding==StorageEncoding::Native &&
        c.representation.layout==ChannelLayout::Planar && !c.representation.valid_bits &&
        (c.representation.normalization==Normalization::None || c.representation.normalization==Normalization::FloatUnit);
}
bool settings(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    auto& c=p.adapted;
    if(!scalar_parameter(n,"sample_rate",36000,c.sample_rate) || !integer_parameter(n,"fft_size",4096,c.fft_size) ||
       !integer_parameter(n,"hop_samples",600,c.hop_samples) || !c.hop_samples)return false;
    p.frame_rate=c.frame_rate();c.erb.sample_rate=c.sample_rate;
    if(!scalar_parameter(n,"frame_rate",p.frame_rate,p.frame_rate) || p.frame_rate!=c.frame_rate() ||
       !scalar_parameter(n,"information_low_hz",40,c.information_low_hz) || !scalar_parameter(n,"information_high_hz",5000,c.information_high_hz) ||
       !scalar_parameter(n,"erb_low_hz",80,c.erb.low_hz) || !scalar_parameter(n,"erb_high_hz",c.sample_rate/2,c.erb.high_hz) ||
       !scalar_parameter(n,"erb_width",1,c.erb.width) || !integer_parameter(n,"erb_bands",40,c.erb.bands))return false;
    return scalar_parameter(n,"mel_low_hz",0,c.mel_low_hz) && scalar_parameter(n,"mel_high_hz",4000,c.mel_high_hz) &&
        integer_parameter(n,"mel_bands",40,c.mel_bands) && rhythm_reference_ports::valid_adapted_essentia(c);
}
void feature_shapes(EssentiaPlan& p) noexcept {
    p.inputs=3;p.outputs=14;
    for(std::size_t i=0;i<14;++i)p.shapes[i]=scalar();
    p.shapes[4]=vector(p.adapted.erb.bands);p.shapes[5]=vector(2);
    p.shapes[8]=vector(11);p.shapes[9]=vector(8);
    p.shapes[10]=scalar(DType::UInt64);p.shapes[11]=vector(2,false,DType::Float64);
    p.shapes[13]=vector(p.window,true);
}
bool features(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    NumericBufferContract m,a,pcm;
    if(!input(n,0,Rank::Vector,m) || !input(n,1,Rank::Vector,a) || m.shape!=a.shape ||
       m.shape.extents[0]!=ExtentBounds{p.bins,p.bins})return false;
    if(!input(n,2,Rank::Vector,pcm) || pcm.shape.extents[0]!=ExtentBounds{p.adapted.fft_size,p.adapted.fft_size})return false;
    if(!integer_parameter(n,"maximum_frames",480,p.rows) || !p.rows || p.rows>65536 ||
       !integer_parameter(n,"hop",12,p.hop) || !p.hop || p.hop>65536)return false;
    p.window=p.adapted.fft_size+(p.rows-1)*p.adapted.hop_samples;
    feature_shapes(p);return true;
}
bool duration(const dataflow_runtime::NumericOperationNodeView& n,std::string_view key,float fallback,float rate,std::size_t& frames) noexcept {
    float seconds=0;
    if(!scalar_parameter(n,key,fallback,seconds) || !std::isfinite(seconds) || seconds<=0 || seconds*rate>65536)return false;
    frames=std::max(std::size_t{1},std::size_t(std::ceil(seconds*rate)));return true;
}
bool rate_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    NumericBufferContract pcm;
    if(p.columns!=2 || !input(n,1,Rank::Vector,pcm) ||
       !batch_bool(n,"streaming",false,p.streaming))return false;
    p.inputs=2;p.outputs=4;p.shapes[0]=vector(p.rows,true);
    p.shapes[1]=p.shapes[2]=scalar();p.shapes[3]=scalar(DType::Float64);return true;
}
bool rate_normalization_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    NumericBufferContract events,rows,origin;
    if(!input(n,0,Rank::Vector,events) || !input(n,1,Rank::Matrix,rows) || rows.shape.extents[1]!=ExtentBounds{2,2} ||
       !numeric_port(n,true,2,origin) || origin.dtype!=DType::Float64 || origin.shape.rank!=Rank::Scalar ||
       origin.plane_count!=1 || origin.representation.encoding!=StorageEncoding::Native ||
       origin.representation.layout!=ChannelLayout::Planar || origin.representation.normalization!=Normalization::None || origin.representation.valid_bits ||
       !batch_bool(n,"streaming",false,p.streaming) || !p.streaming)return false;
    p.rows=std::size_t(rows.shape.extents[0].maximum);
    if(!p.rows || p.rows>65536 || events.shape.extents[0].maximum!=p.rows)return false;
    p.inputs=3;p.outputs=4;p.shapes[0]=vector(p.rows,true);p.shapes[1]=p.shapes[2]=scalar();p.shapes[3]=scalar(DType::Float64);return true;
}
bool pulse_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    if(!duration(n,"window_seconds",6,p.frame_rate,p.window) || !duration(n,"update_seconds",.2f,p.frame_rate,p.hop) ||
       p.hop>p.window || !scalar_parameter(n,"minimum_bpm",50,p.minimum_bpm) || !scalar_parameter(n,"maximum_bpm",210,p.maximum_bpm))return false;
    p.outputs=n.outputs.size()==3?3:4;p.shapes[0]=scalar();p.shapes[1]=vector(414);
    p.shapes[2]=scalar(DType::Float64);p.shapes[3]=vector(6);return true;
}
bool legacy_literal_bound(const NumericLiteral& literal,int& value) noexcept {
    if(literal.valueless_by_exception())return false;
    return std::visit([&](auto number){
        using T=decltype(number);
        if constexpr(std::is_integral_v<T>){
            if(!std::in_range<int>(number) || std::cmp_less(number,0))return false;
        }else if(!std::isfinite(number) || number<0 || double(number)>double(INT_MAX) || std::trunc(number)!=number)return false;
        value=int(number);return true;
    },literal);
}

bool legacy_bound(const dataflow_runtime::NumericOperationNodeView& n,std::string_view key,int fallback,int& value) noexcept {
    const auto* found=parameter(n,key);
    if(!found){value=fallback;return true;}
    const auto* literal=std::get_if<NumericLiteral>(found);
    return literal && legacy_literal_bound(*literal,value);
}

bool legacy_bounds(const dataflow_runtime::NumericOperationNodeView& n,rhythm_reference_ports::AdaptedLegacyConfig& c) noexcept {
    int low=0,high=0;
    if(!legacy_bound(n,"minimum_bpm",40,low) || !legacy_bound(n,"maximum_bpm",208,high))return false;
    c.minimum_bpm=low;c.maximum_bpm=high;return true;
}

bool legacy_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p,const NumericBufferContract& c) noexcept {
    auto& legacy=p.legacy;NumericBufferContract energy;
    if(!input(n,1,Rank::Vector,energy) || energy.shape.extents[0]!=c.shape.extents[0])return false;
    legacy.sample_rate=p.adapted.sample_rate;legacy.hop_samples=p.adapted.hop_samples;legacy.features=p.columns;
    if(!legacy_bounds(n,legacy) || !duration(n,"period_seconds",8,p.frame_rate,legacy.period_window) || !duration(n,"update_seconds",.2f,p.frame_rate,legacy.evaluation_hop) ||
       legacy.evaluation_hop>legacy.period_window || !integer_parameter(n,"maximum_ticks",4096,legacy.maximum_ticks) ||
       !integer_parameter(n,"maximum_matches",1048576,legacy.maximum_matches))return false;
    p.inputs=2;p.outputs=5;p.shapes[0]=p.shapes[1]=vector(legacy.maximum_ticks,true);
    p.shapes[2]=scalar();p.shapes[3]=vector(legacy.maximum_matches,true);p.shapes[4]=scalar(DType::Float64);
    return p.columns==3 || p.columns==8 || p.columns==11;
}
bool snapshot_geometry(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p,NumericBufferContract& c) noexcept {
    const auto matrix=p.kind==EssentiaKind::SharedRate || p.kind==EssentiaKind::SharedLegacy;
    if(!input(n,0,matrix?Rank::Matrix:Rank::Vector,c))return false;
    p.rows=std::size_t(c.shape.extents[0].maximum);p.columns=std::size_t(c.shape.extents[1].maximum);p.inputs=1;
    return p.rows && p.rows<=65536;
}
bool snapshot(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    if(p.kind==EssentiaKind::SharedRate && n.inputs.size()==3)return rate_normalization_plan(n,p);
    NumericBufferContract c;if(!snapshot_geometry(n,p,c))return false;
    if(p.kind==EssentiaKind::SharedRate)return rate_plan(n,p);
    if(p.kind==EssentiaKind::SharedPulse)return pulse_plan(n,p);
    if(p.kind==EssentiaKind::SharedLegacy)return legacy_plan(n,p,c);
    p.outputs=2;p.shapes[0]=vector(p.rows,true);p.shapes[1]=scalar(DType::Float64);return true;
}
bool loop_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    NumericBufferContract a,b,c;
    if(!input(n,0,Rank::Vector,a) || !input(n,1,Rank::Scalar,b) || !input(n,2,Rank::Vector,c) ||
       !scalar_parameter(n,"confidence_threshold",.95f,p.threshold))return false;
    p.inputs=3;p.outputs=3;p.shapes[0]=p.shapes[1]=p.shapes[2]=scalar();return true;
}
bool dance_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    NumericBufferContract a,b;if(!input(n,0,Rank::Vector,a) || !input(n,1,Rank::Vector,b))return false;
    p.rows=std::size_t(a.shape.extents[0].maximum);p.inputs=2;p.outputs=2;
    p.shapes[0]=scalar();p.shapes[1]=scalar(DType::UInt64);return true;
}
bool kind_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    if(p.kind==EssentiaKind::SharedFeatures)return features(n,p);
    if(p.kind==EssentiaKind::SharedLoop)return loop_plan(n,p);
    if(p.kind==EssentiaKind::SharedDance)return dance_plan(n,p);
    return snapshot(n,p);
}
}
bool essentia_adapted_kind(std::string_view name) noexcept {return std::find(names.begin(),names.end(),name)!=names.end();}
bool essentia_adapted_plan(const dataflow_runtime::NumericOperationNodeView& n,EssentiaPlan& p) noexcept {
    const auto at=std::find(names.begin(),names.end(),n.kind);if(at==names.end())return false;
    p.kind=EssentiaKind(std::size_t(EssentiaKind::SharedFeatures)+std::size_t(at-names.begin()));
    if(!settings(n,p))return false;
    p.bins=p.adapted.fft_size/2+1;
    if(!kind_plan(n,p) || n.inputs.size()!=p.inputs)return false;
    for(std::size_t i=0;i<n.inputs.size();++i)if(n.inputs[i].id!=i)return false;
    return true;
}
}
