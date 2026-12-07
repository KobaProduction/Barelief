#include "rhythm_accent_source.h"
#include "operation_kernel_state.h"
#include "preparation_support.h"
#include <domain/music/contracts.h>
#include <dsp_kernels/controlled_accents.h>
#include <algorithm>
#include <cmath>

namespace dataflow_runtime::detail {
namespace r=dsp_kernels::rhythm;
using signal_contracts::Status;
namespace {
struct AccentSourceKey {
    std::uint64_t epoch=0,profile=0,sequence=0,sample=0;
    double observed=0,rate=0;
    std::size_t format=0;
    bool discontinuity=false,saturated=false;
    bool operator==(const AccentSourceKey&) const=default;
};
AccentSourceKey source_key(const r::Frame& frame) noexcept {
    return {frame.epoch,frame.profile,frame.sequence,frame.sample_index,frame.t_obs,frame.sample_rate_hz,
            frame.features.index(),frame.discontinuity,frame.saturated};
}
r::Kind source_kind(std::string_view kind) noexcept {
    if(kind=="Bass")return r::Kind::Bass;
    if(kind=="Snare")return r::Kind::Snare;
    if(kind=="Clap")return r::Kind::Clap;
    if(kind=="Hat")return r::Kind::Hat;
    return r::Kind::Unknown;
}
dsp_kernels::ControlledAccentConfig source_config(const domain::RhythmAccentSourceParameters& parameters,unsigned features) noexcept {
    dsp_kernels::ControlledAccentConfig result;
    result.feature_count=features;result.route_count=parameters.channel_count;
    result.model=dsp_kernels::ControlledAccentSourceModel::ControlledSignaturesV1;
    for(unsigned i=0;i<parameters.channel_count;++i){
        const auto& route=parameters.routes[i];
        result.routes[i]={{route.first,route.count},source_kind(route.kind),route.provenance,route.group};
    }
    return result;
}
bool valid_content(const r::Frame& frame,unsigned features) noexcept {
    if(!std::isfinite(frame.t_obs) || frame.t_obs<0 || !std::isfinite(frame.sample_rate_hz) || frame.sample_rate_hz<=0)return false;
    if(frame.t_ready && (!std::isfinite(*frame.t_ready) || *frame.t_ready<frame.t_obs))return false;
    if(frame.t_pub && (!frame.t_ready || !std::isfinite(*frame.t_pub) || *frame.t_pub<*frame.t_ready))return false;
    return std::visit([&](auto values){
        return values.size()==features && std::all_of(values.begin(),values.end(),[](auto value){return std::isfinite(value) && value>=0;});
    },frame.features);
}
bool same_context(const AccentSourceKey& previous,const r::Frame& frame) noexcept {
    return previous.epoch==frame.epoch && previous.profile==frame.profile && previous.rate==frame.sample_rate_hz && previous.format==frame.features.index();
}
bool cadence_gap(const AccentSourceKey& previous,const r::Frame& frame,unsigned hop) noexcept {
    if(previous.sequence==UINT64_MAX || frame.sequence!=previous.sequence+1 || frame.sample_index<=previous.sample)return true;
    const auto samples=frame.sample_index-previous.sample;
    return (hop && samples!=hop) || std::abs(double(samples)/frame.sample_rate_hz-(frame.t_obs-previous.observed))>2/frame.sample_rate_hz;
}
}
struct RhythmAccentSourceData {
    dsp_kernels::PreparedControlledAccents mapper;
    std::optional<AccentSourceKey> previous;
    unsigned hop=0;
    bool gap_pending=false,materialized=false,output_discontinuity=false;
};
namespace {
void clear_source(RhythmAccentSourceData& source,bool gap) noexcept {
    source.mapper.reset();source.previous.reset();source.gap_pending=gap;source.materialized=false;source.output_discontinuity=false;
}
bool valid_continuity(const RhythmAccentSourceData& source,const r::Frame& frame) noexcept {
    if(!valid_content(frame,source.mapper.config().feature_count))return false;
    if(!source.previous || !same_context(*source.previous,frame) || frame.discontinuity || frame.saturated)return true;
    return source_key(frame)==*source.previous || frame.t_obs>source.previous->observed;
}
void source_boundary(RhythmAccentSourceData& source,r::Frame& frame) noexcept {
    if(source.gap_pending)frame.discontinuity=true;
    const bool changed=source.previous && !same_context(*source.previous,frame);
    const bool gap=source.previous && !changed && cadence_gap(*source.previous,frame,source.hop);
    if(gap)frame.discontinuity=true;
    if(changed || frame.discontinuity || frame.saturated)clear_source(source,false);
}
Status observe_source(RhythmAccentSourceData& source,const r::Frame& frame) noexcept {
    if(frame.saturated)return Status::ok;
    const bool accepted=std::visit([&](auto input){return source.mapper.process(input,frame.t_obs);},frame.features);
    if(accepted)return Status::ok;
    if(source.mapper.needs_reset())clear_source(source,true);
    return Status::invalid_argument;
}
void expose_source(RhythmAccentSourceData& source,r::Frame& frame) noexcept {
    frame.discontinuity=source.output_discontinuity;frame.accents=source.mapper.output();source.materialized=true;
}
void commit_source(RhythmAccentSourceData& source,const AccentSourceKey& key,r::Frame& frame) noexcept {
    source.previous=key;source.output_discontinuity=frame.discontinuity;expose_source(source,frame);
}
}
RhythmAccentSourceSlot::RhythmAccentSourceSlot()=default;
RhythmAccentSourceSlot::~RhythmAccentSourceSlot()=default;
RhythmAccentSourceSlot::RhythmAccentSourceSlot(RhythmAccentSourceSlot&&) noexcept=default;
RhythmAccentSourceSlot& RhythmAccentSourceSlot::operator=(RhythmAccentSourceSlot&&) noexcept=default;
RhythmAccentSourceSlot::RhythmAccentSourceSlot(const RhythmAccentSourceSlot& other){
    if(other.value_)value_=std::make_unique<RhythmAccentSourceData>(*other.value_);
}
RhythmAccentSourceSlot& RhythmAccentSourceSlot::operator=(const RhythmAccentSourceSlot& other){
    if(this!=&other){RhythmAccentSourceSlot copy(other);*this=std::move(copy);}return *this;
}
bool RhythmAccentSourceSlot::prepare(const dsp_kernels::ControlledAccentConfig& config,unsigned hop){
    auto value=std::make_unique<RhythmAccentSourceData>();
    if(!value->mapper.prepare(config))return false;
    value->hop=hop;value_=std::move(value);return true;
}
void RhythmAccentSourceSlot::reset() noexcept {if(value_)clear_source(*value_,false);}
std::size_t RhythmAccentSourceSlot::reservation_bytes() noexcept {return sizeof(RhythmAccentSourceData);}
Status prepare_rhythm_accent_source(OperationKernelState& kernel,const domain::ResolvedProcessingNode& node,unsigned features,unsigned hop){
    domain::RhythmAccentSourceParameters parameters;
    if(!domain::rhythm_accent_source_parameters(node,features,parameters))return Status::invalid_argument;
    if(!parameters.controlled){kernel.rhythm_accents=RhythmAccentSourceSlot{};return Status::ok;}
    return kernel.rhythm_accents.prepare(source_config(parameters,features),hop)?Status::ok:Status::invalid_argument;
}
bool rhythm_accent_source_resources(const domain::ResolvedProcessingNode& node,domain::ProcessingResources& resources) noexcept {
    double width=0;
    if(!numeric_parameter(node,"feature_bins",width) || width<1 || width>UINT32_MAX || std::floor(width)!=width)return false;
    domain::RhythmAccentSourceParameters parameters;
    if(!domain::rhythm_accent_source_parameters(node,unsigned(width),parameters))return false;
    return !parameters.controlled || numeric_add(resources.scratch_bytes,RhythmAccentSourceSlot::reservation_bytes());
}
Status materialize_rhythm_accents(OperationKernelState& kernel,r::Frame& frame) noexcept {
    auto* source=kernel.rhythm_accents.get();if(!source)return Status::ok;
    if(!valid_continuity(*source,frame))return Status::invalid_argument;
    const auto key=source_key(frame);
    if(!source->gap_pending && source->previous && source_key(frame)==*source->previous){
        expose_source(*source,frame);return Status::ok;
    }
    source_boundary(*source,frame);
    const auto status=observe_source(*source,frame);if(status!=Status::ok)return status;
    commit_source(*source,key,frame);return Status::ok;
}
void finish_rhythm_accents(OperationKernelState& kernel,bool accepted) noexcept {
    auto* source=kernel.rhythm_accents.get();if(!source || !source->materialized)return;
    if(!accepted){clear_source(*source,true);return;}
    source->materialized=false;
}
bool rhythm_accent_copy_compatible(const OperationKernelState& target,const OperationKernelState& source) noexcept {
    const auto* a=target.rhythm_accents.get();const auto* b=source.rhythm_accents.get();
    if(bool(a)!=bool(b))return false;
    return !a || (!a->materialized && !b->materialized && a->hop==b->hop && a->mapper.config()==b->mapper.config());
}
void copy_rhythm_accent_state(OperationKernelState& target,const OperationKernelState& source) noexcept {
    if(auto* value=target.rhythm_accents.get())*value=*source.rhythm_accents.get();
}
std::span<const std::uint16_t> rhythm_accent_contributions(const OperationKernelState& kernel) noexcept {
    const auto* value=kernel.rhythm_accents.get();return value?value->mapper.contributing_routes():std::span<const std::uint16_t>{};
}
std::span<const r::Accent> rhythm_accent_observations(const OperationKernelState& kernel) noexcept {
    const auto* value=kernel.rhythm_accents.get();return value?value->mapper.output():std::span<const r::Accent>{};
}
}
