// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of Essentia BpmHistogram at b9fa6cb674ca43dfb94d28d293aeda441c6745db.
// Copyright (C) 2006-2021 Music Technology Group, Universitat Pompeu Fabra.
// Float32 decomposition Copyright (C) 2026 Koba Production. See ../AGPL-COPYING.
#include <rhythm_reference_ports/novelty_tempo_histogram.h>
#include <dsp_kernels/complex_values.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace rhythm_reference_ports {
namespace {
FourierTempoHistogramConfig novelty_histogram_config(NoveltyTempoHistogramConfig c,std::size_t fft,std::size_t hop) noexcept {
    FourierTempoHistogramConfig histogram;histogram.maximum_peaks=c.maximum_peaks;histogram.weight_by_magnitude=c.weight_by_magnitude;
    histogram.path={c.frame_rate/float(fft),c.frame_rate,c.minimum_bpm,c.maximum_bpm,3,c.minimum_change_seconds,c.induced_bpm,hop,c.constant_tempo};
    return histogram;
}
void publish_histogram_frame(std::size_t length,float hop,std::size_t factor,dsp_kernels::TemporalWindowConfig& frame,std::size_t& padding) noexcept {
    frame.length=length;frame.hop=std::size_t(hop);frame.center=true;frame.periodic=false;
    padding=factor*length;
}
}
bool PreparedNoveltyTempoHistogram::geometry(NoveltyTempoHistogramConfig config,dsp_kernels::TemporalWindowConfig& frame,std::size_t& padding) noexcept {
    if(!std::isfinite(config.frame_rate) || config.frame_rate<1 || !std::isfinite(config.frame_seconds) ||
       config.frame_seconds<1 || !std::isfinite(config.overlap) || config.overlap<=0)return false;
    const float requested=config.frame_seconds*config.frame_rate;
    const float bound=std::nextafter(float(std::numeric_limits<int>::max()),0.f);
    if(!std::isfinite(requested) || requested<2 || requested>bound)return false;
    const auto length=std::bit_ceil(std::size_t(requested));
    const float hop=float(length)/config.overlap;
    if(length>std::size_t(std::numeric_limits<int>::max()) || !std::isfinite(hop) || hop<1 || hop>bound)return false;
    if(config.zero_padding_factor>(std::size_t(std::numeric_limits<int>::max())-length)/length)return false;
    publish_histogram_frame(length,hop,config.zero_padding_factor,frame,padding);return true;
}
bool PreparedNoveltyTempoHistogram::windows(std::size_t length,NoveltyTempoHistogramConfig config,std::span<const float> supplied) {
    if(!supplied.empty() && supplied.size()!=length)return false;
    analysis_window_.resize(length);synthesis_window_.resize(length);
    if(supplied.empty()){
        SpectralWindowConfig window;window.shape=config.window;window.precision=config.window_precision;
        if(!spectral_window(analysis_window_,window))return false;
    }else{
        std::copy(supplied.begin(),supplied.end(),analysis_window_.begin());
        if(!normalize_spectral_window(analysis_window_))return false;
    }
    std::copy(analysis_window_.begin(),analysis_window_.end(),synthesis_window_.begin());
    return dsp_kernels::normalize_vector(synthesis_window_,dsp_kernels::VectorNormalization::Maximum);
}
bool PreparedNoveltyTempoHistogram::prepare_histogram(std::size_t maximum,NoveltyTempoHistogramConfig config) {
    const auto histogram=novelty_histogram_config(config,fft_size_,spectrum_.config().hop);
    return histogram_.prepare(spectrum_.frames(maximum),spectrum_.bins(),synthesis_window_,histogram);
}
bool PreparedNoveltyTempoHistogram::configure(std::size_t maximum,NoveltyTempoHistogramConfig config,std::span<const float> supplied,const dsp_kernels::FourierBackendFactory* factory) {
    if(!maximum || maximum>std::size_t(std::numeric_limits<std::ptrdiff_t>::max())/2)return false;
    dsp_kernels::TemporalWindowConfig frame;std::size_t padding=0;
    if(!geometry(config,frame,padding) || !windows(frame.length,config,supplied))return false;
    if(!spectrum_.prepare(frame,analysis_window_,padding,true,factory))return false;
    fft_size_=frame.length+padding;maximum_samples_=maximum;complex_.resize(2*spectrum_.bins());
    return prepare_histogram(maximum,config);
}
bool PreparedNoveltyTempoHistogram::prepare(std::size_t maximum,NoveltyTempoHistogramConfig config,std::span<const float> supplied,const dsp_kernels::FourierBackendFactory* factory) {
    std::size_t bound=0;if(!storage_bytes(maximum,config,supplied,bound,factory))return false;
    PreparedNoveltyTempoHistogram next;
    if(!next.configure(maximum,config,supplied,factory) || next.workspace_bytes()>bound)return false;
    *this=std::move(next);return true;
}
bool PreparedNoveltyTempoHistogram::read_magnitude(const void* context,std::size_t index,std::span<float> output) noexcept {
    const auto& view=*static_cast<const BorrowedInput*>(context);
    auto& self=*view.self;
    return self.spectrum_.process_frame(view.values,index,self.complex_) &&
        dsp_kernels::cartesian_to_polar(self.complex_,output,{});
}
bool PreparedNoveltyTempoHistogram::read_phase(const void* context,std::size_t index,std::span<float> output) noexcept {
    const auto& view=*static_cast<const BorrowedInput*>(context);
    auto& self=*view.self;
    return self.spectrum_.process_frame(view.values,index,self.complex_) &&
        dsp_kernels::cartesian_to_polar(self.complex_,{},output);
}
bool PreparedNoveltyTempoHistogram::process(std::span<const float> novelty) noexcept {
    if(!maximum_samples_ || novelty.size()>maximum_samples_)return false;
    BorrowedInput input{this,novelty};
    return histogram_.process({&input,read_magnitude},{&input,read_phase},spectrum_.frames(novelty.size()));
}


using namespace dsp_kernels;
bool PreparedNoveltyTempoHistogram::dimensions(std::size_t maximum,NoveltyTempoHistogramConfig c,std::size_t& window,std::size_t& fft,std::size_t& hop,std::size_t& frames) noexcept {
    if(!maximum || maximum>std::size_t(PTRDIFF_MAX)/2)return false;
    PreparedNoveltyTempoHistogram metadata;TemporalWindowConfig frame;std::size_t padding=0;
    if(!metadata.geometry(c,frame,padding) || !PreparedTemporalWindow::frame_count(frame,maximum,frames))return false;
    window=frame.length;fft=frame.length+padding;hop=frame.hop;return true;
}
bool PreparedNoveltyTempoHistogram::storage_bytes(std::size_t maximum,NoveltyTempoHistogramConfig c,std::span<const float> window,std::size_t& out,const dsp_kernels::FourierBackendFactory* factory) noexcept {
    if(unsigned(c.window_precision)>unsigned(dsp_kernels::NumericalPrecision::DesktopReference))return false;
    if(!maximum || maximum>std::size_t(PTRDIFF_MAX)/2)return false;
    PreparedNoveltyTempoHistogram metadata;TemporalWindowConfig frame;std::size_t padding=0,frames=0,bytes=0,nested=0;
    if(!metadata.storage_geometry(maximum,c,window,frame,padding,frames))return false;
    const auto fft=frame.length+padding;
    const auto histogram=novelty_histogram_config(c,fft,frame.hop);
    if(!PreparedFourierTempogram::storage_bytes(frame,{},fft,true,bytes,factory) || !PreparedFourierTempoHistogram::storage_bytes(frames,fft/2+1,frame.length,histogram,nested) ||
       !prepared_storage::add_bytes(bytes,nested) || !prepared_storage::add_array(bytes,frame.length,2*sizeof(float)) || !prepared_storage::add_array(bytes,fft/2+1,2*sizeof(float)))return false;
    out=bytes;return true;
}
bool PreparedNoveltyTempoHistogram::storage_geometry(std::size_t maximum,NoveltyTempoHistogramConfig c,std::span<const float> window,
    TemporalWindowConfig& frame,std::size_t& padding,std::size_t& frames) noexcept {
    if(!geometry(c,frame,padding) || (!window.empty() && window.size()!=frame.length) ||
       !std::all_of(window.begin(),window.end(),[](float v){return std::isfinite(v);}) || !PreparedTemporalWindow::frame_count(frame,maximum,frames))return false;
    std::size_t nested=0;
    return !window.empty() || spectral_window_storage_bytes(frame.length,{c.window},nested);
}
std::size_t PreparedNoveltyTempoHistogram::workspace_bytes() const noexcept {
    return spectrum_.workspace_bytes()+histogram_.workspace_bytes()+(analysis_window_.capacity()+synthesis_window_.capacity()+complex_.capacity())*sizeof(float);
}
}
