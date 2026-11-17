// SPDX-License-Identifier: AGPL-3.0-or-later
#include "internal.h"
#include <algorithm>
namespace mir_classical_graph::detail {
std::size_t input_count(Kind k) noexcept {static constexpr std::size_t counts[]={1,1,2,1,2,1,2};return counts[std::size_t(k)];}
std::size_t output_count(Kind k) noexcept {static constexpr std::size_t counts[]={2,6,1,1,2,2,4};return counts[std::size_t(k)];}
namespace {
constexpr std::string_view stats[]={"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"};
bool statistic(std::string_view name,a::SpectralStatistic& out) noexcept {
    auto at=std::find(std::begin(stats),std::end(stats),name);if(at==std::end(stats))return false;
    out=a::SpectralStatistic(at-std::begin(stats));return true;
}
bool unsigned_setting(const NumericOperationNodeView& n,std::string_view key,std::size_t& value) noexcept {
    return b::parameter(n,key) && b::integer_parameter(n,key,0,value) && value<=UINT32_MAX;
}
bool number(const NumericOperationNodeView& n,std::string_view key,float& value) noexcept {
    return b::number_parameter(n,key,value,value,ValueDomain::AnyIeee);
}
bool port(const NumericOperationNodeView& n,bool input,std::size_t index,DType type,Rank rank,std::size_t count,NumericBufferContract& out) noexcept {
    return b::numeric_port(n,input,domain::PortId(index),out) && b::fixed_mono_shape(out,type,rank,count);
}
bool input_contracts(const NumericOperationNodeView& n,Plan& p) noexcept {
    p.input_count=input_count(p.kind);if(n.inputs.size()!=p.input_count)return false;
    const auto rank=p.kind==Kind::Picker?Rank::Scalar:Rank::Vector;
    p.input_rows[0]=p.kind==Kind::Pitch || p.kind==Kind::Onset?p.hop:p.kind==Kind::Picker?1:p.bins;
    p.input_rows[1]=p.bins;
    for(std::size_t i=0;i<p.input_count;++i)if(!port(n,true,i,DType::Float32,rank,p.input_rows[i],p.inputs[i]))return false;
    return true;
}
bool vector_output(Kind k) noexcept {return k==Kind::Tss || k==Kind::Whitening;}
bool output_contract(const NumericOperationNodeView& n,Plan& p,std::size_t i) noexcept {
    p.output_rows[i]=vector_output(p.kind)?p.bins:1;const auto type=p.kind==Kind::Onset && i==3?DType::UInt32:DType::Float32;
    return port(n,false,i,type,vector_output(p.kind)?Rank::Vector:Rank::Scalar,p.output_rows[i],p.outputs[i]);
}
bool output_contracts(const NumericOperationNodeView& n,Plan& p) noexcept {
    p.output_count=output_count(p.kind);if(n.outputs.size()!=p.output_count)return false;
    for(std::size_t i=0;i<p.output_count;++i)if(!output_contract(n,p,i))return false;return true;
}
bool named_method(Plan& p) noexcept {
    switch(p.kind){
    case Kind::Pitch:{a::PitchMethod method;return a::pitch_method(p.method,method);}
    case Kind::Onset:return a::onset_source_config(p.method,p.onset);
    case Kind::Descriptor:return a::onset_method(p.method,p.descriptor);
    case Kind::Statistic:return statistic(p.method,p.statistic);
    default:return false;
    }
}
bool direct_method(std::string_view name,Plan& p) noexcept {
    static constexpr std::pair<std::string_view,Kind> methods[]={{"tss",Kind::Tss},{"spectral_whitening",Kind::Whitening},{"peakpicker",Kind::Picker}};
    for(auto entry:methods)if(name==entry.first){p.kind=entry.second;return true;}return false;
}
bool pcm_geometry(Plan& p) noexcept {
    if(!p.frame || p.frame>INT32_MAX || !p.hop || p.hop>p.frame || !p.rate || p.rate>INT32_MAX)return false;
    p.onset.spectrum={std::uint32_t(p.frame),std::uint32_t(p.hop)};p.onset.sample_rate=std::uint32_t(p.rate);return true;
}
bool onset_defaults(Plan& p) noexcept {
    const auto c=rhythm_reference_ports::onset_recipe_parameters(p.onset.method);
    p.threshold=c.threshold;p.silence=c.silence_db;p.compression=c.compression;p.whitening=c.whitening?1u:0u;
    rhythm_reference_ports::OnsetDecisionConfig timing;
    if(!rhythm_reference_ports::onset_decision_parameters_source(p.onset.method,std::uint32_t(p.hop),std::uint32_t(p.rate),timing))return false;
    p.delay=std::uint32_t(timing.delay_samples);p.interval=std::uint32_t(timing.minimum_interval_samples);return true;
}
bool clock_controls(const NumericOperationNodeView& n,Plan& p) noexcept {
    std::size_t whitening=p.whitening,delay=p.delay,interval=p.interval;
    if(!b::integer_parameter(n,"whitening",whitening,whitening) || whitening>UINT32_MAX || !b::integer_parameter(n,"delay_samples",delay,delay) || delay>UINT32_MAX ||
       !b::integer_parameter(n,"minimum_interval_samples",interval,interval) || interval>UINT32_MAX)return false;
    p.whitening=std::uint32_t(whitening);p.delay=std::uint32_t(delay);p.interval=std::uint32_t(interval);return true;
}
bool numeric_controls(const NumericOperationNodeView& n,Plan& p) noexcept {
    return number(n,"threshold",p.threshold) && number(n,"silence",p.silence) && number(n,"compression",p.compression) && number(n,"relax_time",p.relax) &&
        number(n,"floor",p.floor) && number(n,"alpha",p.alpha) && number(n,"beta",p.beta) && number(n,"tolerance",p.tolerance);
}
bool pitch_controls(Plan& p) noexcept {
    if(p.kind!=Kind::Pitch)return true;
    return p.silence<=a::pitch_max_silence && p.silence>=a::pitch_min_silence &&
        a::pitch_output_unit(p.unit,p.pitch_unit);
}
bool onset_storage(Plan& p) noexcept {a::OouraBackendFactory f(p.frame);return a::OnsetPipeline::storage_bytes_source(p.onset,p.kernel_bytes,&f);}
bool kernel_storage(Plan& p) noexcept {
    switch(p.kind){
    case Kind::Pitch:return a::PitchPipeline::required_bytes(p.method,p.frame,p.hop,unsigned(p.rate),p.kernel_bytes);
    case Kind::Onset:return onset_storage(p);
    case Kind::Descriptor:return a::OnsetDescriptor::storage_bytes(p.bins,p.descriptor,p.kernel_bytes);
    case Kind::Whitening:return a::AdaptiveWhitening::storage_bytes_source(p.bins,{float(p.hop)/float(p.rate),p.relax,p.floor},p.kernel_bytes);
    case Kind::Picker:return a::PeakPicker::storage_bytes_source(p.kernel_bytes);
    case Kind::Tss:return numeric_operation_mul_bytes(p.bins,4*sizeof(float),p.kernel_bytes);
    default:return true;
    }
}
}
bool identify(std::string_view name,Plan& p) noexcept {
    if(!name.starts_with("mir.aubio."))return false;name.remove_prefix(10);
    static constexpr std::pair<std::string_view,Kind> groups[]={{"pitch.",Kind::Pitch},{"onset.",Kind::Onset},{"specdesc.",Kind::Descriptor},{"statistics.",Kind::Statistic}};
    for(auto group:groups)if(name.starts_with(group.first)){p.kind=group.second;p.method=name.substr(group.first.size());return named_method(p);}
    return direct_method(name,p);
}
bool geometry(const NumericOperationNodeView& n,Plan& p) noexcept {
    if(p.kind==Kind::Picker)return true;
    if(!unsigned_setting(n,"frame_size",p.frame))return false;p.bins=p.frame/2+1;
    if(p.kind==Kind::Statistic || p.kind==Kind::Descriptor)return true;
    if(!unsigned_setting(n,"hop_size",p.hop))return false;
    if(p.kind==Kind::Tss)return true;
    return unsigned_setting(n,"sample_rate",p.rate) && (p.kind==Kind::Whitening || pcm_geometry(p));
}
bool controls(const NumericOperationNodeView& n,Plan& p) noexcept {
    if(p.kind==Kind::Tss)p.threshold=.25f;
    if(p.kind==Kind::Onset && !onset_defaults(p))return false;p.has_tolerance=b::parameter(n,"tolerance")!=nullptr;
    return clock_controls(n,p) && b::string_parameter(n,"unit","default",p.unit) && numeric_controls(n,p) && pitch_controls(p);
}
bool storage(Plan& p) noexcept {
    if(!kernel_storage(p))return false;
    std::size_t count=p.input_rows[0]+(p.input_count==2?p.input_rows[1]:0);
    if(p.kind==Kind::Tss)count+=4*p.bins;else if(p.kind==Kind::Whitening)count+=p.bins;
    return numeric_operation_mul_bytes(count,sizeof(float),p.buffer_bytes);
}
bool plan(const NumericOperationNodeView& n,const NumericOperationProfile& profile,Plan& p) noexcept {
    if(!identify(n.kind,p) || !geometry(n,p) || !controls(n,p))return false;
    for(const auto& x:n.inputs)if(validate_contract(x.contract.view(),profile.admission.frame)!=Status::ok)return false;
    for(const auto& x:n.outputs)if(validate_contract(x.contract.view(),profile.admission.frame)!=Status::ok)return false;
    return input_contracts(n,p) && output_contracts(n,p) && storage(p);
}
}
