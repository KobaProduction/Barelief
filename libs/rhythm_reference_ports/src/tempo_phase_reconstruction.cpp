// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of Essentia BpmHistogram at b9fa6cb674ca43dfb94d28d293aeda441c6745db.
// Copyright (C) 2006-2021 Music Technology Group, Universitat Pompeu Fabra.
// Float32 decomposition Copyright (C) 2026 Koba Production. See ../AGPL-COPYING.
#include <rhythm_reference_ports/tempo_phase_reconstruction.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <utility>

namespace rhythm_reference_ports {
namespace {
constexpr float pi=std::numbers::pi_v<float>,tau=2.f*pi;
bool unwrap(std::span<float> values) noexcept {
    if(!std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x);}))return false;
    for(std::size_t i=1;i<values.size();++i){
        const float difference=values[i-1]-values[i];
        if(std::abs(difference)<=pi)continue;
        values[i]+=std::round(difference/tau)*tau;
        if(!std::isfinite(values[i]))return false;
    }
    return true;
}
bool positive(float value) noexcept {
    return std::isfinite(value) && value>0;
}
}
bool PreparedTempoPhaseReconstruction::prepare_filter_and_peaks(std::size_t samples) {
    const float maximum=30.f*config_.frame_rate;
    const float limit=std::nextafter(float(std::numeric_limits<int>::max()),0.f);
    if(!std::isfinite(maximum) || maximum<1 || maximum>limit)return false;
    if(!average_.prepare(std::size_t(maximum)))return false;
    auto novelty=std::size_t(.1f*config_.frame_rate);
    if(novelty%2)++novelty;
    novelty_delay_=float(novelty/2);
    InterpolatedPeakConfig peaks;peaks.range=float(samples-1);peaks.maximum=peaks.range;
    peaks.threshold=1e-4f;peaks.maximum_peaks=samples;
    return detector_.prepare(samples,peaks);
}
bool PreparedTempoPhaseReconstruction::configure(std::size_t frames,std::size_t bins,std::span<const float> window,TempoPhaseReconstructionConfig config) {
    if(!frames || bins<2 || window.empty() || !config.hop || frames>SIZE_MAX/config.hop)return false;
    if(!positive(config.frame_rate) || config.frame_rate<1 || !positive(config.frequency_step) ||
       !positive(config.frequency_step*60.f))return false;
    const auto samples=frames*config.hop;
    if(samples<2 || samples>std::size_t(std::numeric_limits<std::ptrdiff_t>::max()))return false;
    config_=config;maximum_frames_=frames;bpm_ratio_=config.frequency_step*60.f;
    if(!overlap_.prepare(frames,window,config.hop,false,dsp_kernels::OverlapNormalization::None,
                         dsp_kernels::OverlapSampleSelection::Positive) || !prepare_filter_and_peaks(samples))return false;
    allocate(bins,window.size(),samples);
    return true;
}
void PreparedTempoPhaseReconstruction::allocate(std::size_t bins,std::size_t frame_size,std::size_t samples) {
    phase_.resize(bins);
    frame_.resize(frame_size);
    pulse_.resize(samples);
    ticks_.resize(samples);
}
bool PreparedTempoPhaseReconstruction::prepare(std::size_t frames,std::size_t bins,std::span<const float> window,TempoPhaseReconstructionConfig config) {
    std::size_t bound=0;if(!storage_bytes(frames,bins,window,config,bound))return false;
    PreparedTempoPhaseReconstruction next;
    if(!next.configure(frames,bins,window,config) || next.workspace_bytes()>bound)return false;
    *this=std::move(next);return true;
}
void PreparedTempoPhaseReconstruction::reset() noexcept {
    samples_=0;tick_count_=0;diagnostic_frame_=false;overlap_.reset();average_.reset();
}
bool PreparedTempoPhaseReconstruction::load_phase(dsp_kernels::FloatMatrixSource source,std::size_t index) noexcept {
    return source.read && source.read(source.context,index,phase_) && unwrap(phase_);
}
bool PreparedTempoPhaseReconstruction::synthesize(std::size_t index,float bpm) noexcept {
    const float bin=bpm/bpm_ratio_;
    if(!std::isfinite(bin) || bin<0 || bin>float(phase_.size()-1))return false;
    const auto lower=std::size_t(bin),upper=std::min(lower+1,phase_.size()-1);
    const float phase=phase_[lower]+(bin-float(lower))*(phase_[upper]-phase_[lower]);
    const float frequency=bin*config_.frequency_step;
    if(frequency==0){diagnostic_frame_=false;return true;}
    for(std::size_t i=0;i<frame_.size();++i)
        frame_[i]=std::cos(tau*frequency*float(i)/config_.frame_rate+phase);
    diagnostic_frame_=true;
    return overlap_.add(index,frame_);
}
bool PreparedTempoPhaseReconstruction::reconstruct(dsp_kernels::FloatMatrixSource source,std::span<const float> bpms) noexcept {
    for(std::size_t i=0;i<bpms.size();++i){
        if(!std::isfinite(bpms[i]) || bpms[i]<0 || !load_phase(source,i) || !synthesize(i,bpms[i]))return false;
    }
    return overlap_.finish(std::span(pulse_).first(bpms.size()*config_.hop));
}
bool PreparedTempoPhaseReconstruction::smooth(std::span<const float> bpms,float& delay) noexcept {
    float maximum=1;
    for(const float bpm:bpms)maximum=std::max(maximum,bpm);
    const float length=30.f/maximum*config_.frame_rate;
    if(!std::isfinite(length) || length<1)return false;
    if(!average_.set_length(std::size_t(length)))return false;
    delay=length/2.f+novelty_delay_;
    auto values=std::span(pulse_).first(bpms.size()*config_.hop);
    return average_.process(values,values);
}
bool PreparedTempoPhaseReconstruction::detect(std::size_t samples,float delay) noexcept {
    const float range=float(samples-1);
    if(!detector_.set_coordinates(range,0,range) ||
       !detector_.process(std::span(pulse_).first(samples)))return false;
    samples_=samples;
    tick_count_=0;
    for(const auto& peak:detector_.peaks())
        ticks_[tick_count_++]={std::max(0.f,peak.position-delay)/config_.frame_rate,peak.value};
    return true;
}
bool PreparedTempoPhaseReconstruction::process(dsp_kernels::FloatMatrixSource phases,std::span<const float> bpms) noexcept {
    reset();
    if(!maximum_frames_ || bpms.size()>maximum_frames_)return false;
    if(bpms.empty())return true;
    if(bpms.size()*config_.hop<2 || !reconstruct(phases,bpms))return false;
    float delay=0;
    if(!smooth(bpms,delay))return false;
    return detect(bpms.size()*config_.hop,delay);
}
namespace {
InterpolatedPeakConfig phase_pulse_peak_config(std::size_t samples) noexcept {
    InterpolatedPeakConfig peaks;peaks.range=float(samples-1);peaks.maximum=peaks.range;
    peaks.threshold=1e-4f;peaks.maximum_peaks=samples;return peaks;
}
}
bool PreparedTempoPhaseReconstruction::storage_bytes(std::size_t frames,std::size_t bins,std::span<const float> window,TempoPhaseReconstructionConfig c,std::size_t& out) noexcept {
    return std::all_of(window.begin(),window.end(),[](float v){return std::isfinite(v);}) && storage_bytes(frames,bins,window.size(),c,out);
}
bool PreparedTempoPhaseReconstruction::storage_bytes(std::size_t frames,std::size_t bins,std::size_t window,TempoPhaseReconstructionConfig c,std::size_t& out) noexcept {
    if(!frames || bins<2 || !window || !c.hop || frames>SIZE_MAX/c.hop || !std::isfinite(c.frame_rate) || c.frame_rate<1 ||
       !std::isfinite(c.frequency_step) || c.frequency_step<=0 || !std::isfinite(c.frequency_step*60.f) || c.frequency_step*60.f<=0)return false;
    using namespace dsp_kernels;
    const auto samples=frames*c.hop;const float average=30.f*c.frame_rate;
    if(samples<2 || samples>std::size_t(PTRDIFF_MAX) || !std::isfinite(average) || average<1 || average>std::nextafter(float(std::numeric_limits<int>::max()),0.f))return false;
    const auto peaks=phase_pulse_peak_config(samples);
    std::size_t bytes=0,nested=0;
    if(!PreparedOverlapAdd::storage_bytes(frames,window,c.hop,OverlapNormalization::None,OverlapSampleSelection::Positive,bytes) ||
       !PreparedCausalAverage::storage_bytes(std::size_t(average),nested) || !prepared_storage::add_bytes(bytes,nested) ||
       !PreparedInterpolatedPeaks::storage_bytes(samples,peaks,nested) || !prepared_storage::add_bytes(bytes,nested))return false;
    if(!prepared_storage::add_array(bytes,bins,sizeof(float)) || !prepared_storage::add_array(bytes,window,sizeof(float)) ||
       !prepared_storage::add_array(bytes,samples,sizeof(float)+sizeof(InterpolatedPeak)))return false;
    out=bytes;return true;
}
std::size_t PreparedTempoPhaseReconstruction::workspace_bytes() const noexcept {
    return overlap_.workspace_bytes()+average_.workspace_bytes()+detector_.workspace_bytes()+(phase_.capacity()+frame_.capacity()+pulse_.capacity())*sizeof(float)+ticks_.capacity()*sizeof(InterpolatedPeak);
}
}
