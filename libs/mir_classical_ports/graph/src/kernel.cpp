// SPDX-License-Identifier: AGPL-3.0-or-later
#include "internal.h"
#include <stdexcept>
namespace mir_classical_graph::detail {
namespace {
a::PitchPipeline pitch(const Plan& p) {
    a::PitchPipeline out(p.method,p.frame,p.hop,unsigned(p.rate));
    if(out.set_unit(p.unit) || out.set_silence(p.silence))throw std::invalid_argument("source pitch controls");
    if(p.has_tolerance)out.set_tolerance(p.tolerance);return out;
}
a::OnsetPipeline onset(const Plan& p) {
    a::OnsetPipeline out;a::OouraBackendFactory fft(p.frame);
    if(!out.prepare_source(p.onset,&fft) || !out.set_threshold_source(p.threshold) || !out.set_silence_source(p.silence) ||
       !out.set_compression_source(p.compression) || !out.set_whitening_source(p.whitening) || !out.set_delay_samples_source(p.delay) ||
       !out.set_minimum_interval_samples_source(p.interval))throw std::invalid_argument("source onset controls");return out;
}
a::OnsetDescriptor descriptor(const Plan& p) {
    a::OnsetDescriptor out;if(!out.prepare(p.bins,p.descriptor))throw std::invalid_argument("source descriptor");return out;
}
a::AdaptiveWhitening whitening(const Plan& p) {
    a::AdaptiveWhitening out;if(!out.prepare_source(p.bins,{float(p.hop)/float(p.rate),p.relax,p.floor}))throw std::invalid_argument("source whitening");return out;
}
a::PeakPicker picker(const Plan& p) {
    a::PeakPicker out;if(!out.prepare_source() || !out.set_threshold_source(p.threshold))throw std::invalid_argument("source picker");return out;
}
a::TransientSteadySeparation tss(const Plan& p) {
    a::TransientSteadySeparation out(p.frame,p.hop);out.set_threshold(p.threshold);out.set_alpha(p.alpha);out.set_beta(p.beta);return out;
}
bool advance_pitch(a::PitchPipeline& x,std::span<const float> pcm,std::array<float,6>& values) noexcept {
    if(!x.process_hop(pcm,values[0]))return false;values[1]=x.confidence();return true;
}
bool advance_onset(a::OnsetPipeline& x,std::span<const float> pcm,std::array<float,6>& values,std::uint32_t& sample) noexcept {
    a::OnsetObservation out;if(!x.process_hop_source(pcm,out))return false;
    values={out.onset.peak_position,out.descriptor,out.peak.thresholded,0,x.last_onset_seconds_source(),x.last_onset_milliseconds_source()};sample=x.last_onset_sample_source();return true;
}
bool advance_picker(a::PeakPicker& x,float novelty,std::array<float,6>& values) noexcept {
    rhythm_reference_ports::AdaptivePeakObservation out;if(!x.process_source(novelty,out))return false;values[0]=out.position;values[1]=out.thresholded;return true;
}
template<class T> bool copy(T& a,const T& b) noexcept {
    if constexpr(std::is_same_v<T,std::monostate>)return true;
    else return a.copy_state_from(b);
}
}
Kernel prepare_kernel(const Plan& p) {
    switch(p.kind){
    case Kind::Pitch:return pitch(p);case Kind::Onset:return onset(p);case Kind::Descriptor:return descriptor(p);
    case Kind::Whitening:return whitening(p);case Kind::Picker:return picker(p);case Kind::Tss:return tss(p);
    default:return std::monostate{};
    }
}
std::size_t kernel_bytes(const Kernel& kernel) noexcept {
    return std::visit([](const auto& x)->std::size_t{using T=std::decay_t<decltype(x)>;
        if constexpr(std::is_same_v<T,std::monostate>)return 0;
        else if constexpr(std::is_same_v<T,a::PitchPipeline>)return x.owned_bytes();
        else return x.workspace_bytes();},kernel);
}
bool copy_kernel(Kernel& a,const Kernel& b) noexcept {
    if(a.index()!=b.index())return false;
    return std::visit([&](auto& x){return copy(x,std::get<std::decay_t<decltype(x)>>(b));},a);
}
void reset_kernel(Kernel& kernel) noexcept {
    std::visit([](auto& x){using T=std::decay_t<decltype(x)>;
        if constexpr(std::is_same_v<T,a::PitchPipeline> || std::is_same_v<T,a::TransientSteadySeparation>)x.reconstruct();
        else if constexpr(std::is_same_v<T,a::OnsetDescriptor>)x.restart();
        else if constexpr(!std::is_same_v<T,std::monostate>)x.reset();},kernel);
}
bool advance(Kernel& k,const Plan& p,std::array<std::vector<float>,6>& b,std::array<float,6>& values,std::uint32_t& sample) noexcept {
    switch(p.kind){
    case Kind::Pitch:return advance_pitch(std::get<a::PitchPipeline>(k),b[0],values);
    case Kind::Onset:return advance_onset(std::get<a::OnsetPipeline>(k),b[0],values,sample);
    case Kind::Descriptor:return std::get<a::OnsetDescriptor>(k).process_source(b[0],b[1],values[0]);
    case Kind::Statistic:return a::spectral_statistic(p.statistic,b[0],values[0]);
    case Kind::Whitening:return std::get<a::AdaptiveWhitening>(k).process_source(b[0],b[2]);
    case Kind::Tss:return std::get<a::TransientSteadySeparation>(k).process(b[0],b[1],b[2],b[3],b[4],b[5]);
    case Kind::Picker:return advance_picker(std::get<a::PeakPicker>(k),b[0][0],values);
    }
    return false;
}
}
