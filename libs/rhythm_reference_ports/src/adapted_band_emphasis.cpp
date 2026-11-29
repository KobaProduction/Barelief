// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of OnsetDetectionGlobal at MTG/essentia@b9fa6cb674ca43dfb94d28d293aeda441c6745db.
// Copyright (C) 2006-2021 Music Technology Group, Universitat Pompeu Fabra.
// C++/Float32 decomposition Copyright (C) 2026 Koba Production.
// AGPL version 3 or later; no warranty. See ../AGPL-COPYING.
#include <rhythm_reference_ports/adapted_band_emphasis.h>
#include <rhythm_reference_ports/periodic_comb.h>
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/sequence_statistics.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace rhythm_reference_ports {
namespace {
constexpr std::size_t tail=16;
bool nonnegative(std::span<const float> values) noexcept {
    return std::all_of(values.begin(),values.end(),[](float value){return std::isfinite(value) && value>=0;});
}
}

bool PreparedAdaptedBandEmphasis::prepare(std::size_t frames,AdaptedBandEmphasisConfig config,const dsp_kernels::FourierBackendFactory* factory) {
    std::size_t admitted=0;if(!storage_bytes(frames,config,admitted,factory))return false;
    PreparedAdaptedBandEmphasis next;if(!next.configure(frames,config,factory))return false;
    if(next.workspace_bytes()>admitted)return false;
    *this=std::move(next);return true;
}
bool PreparedAdaptedBandEmphasis::configure(std::size_t frames,AdaptedBandEmphasisConfig config,const dsp_kernels::FourierBackendFactory* factory) {
    if(!frames || !config.bands || frames>SIZE_MAX-tail || !std::isfinite(config.frame_rate) || config.frame_rate<=0)return false;
    const float period=std::round(5.944308390022676f*config.frame_rate);
    if(!std::isfinite(period) || period<32 || period>=float(PTRDIFF_MAX))return false;
    const float ray=std::round(43.f*512.f/period);
    if(ray<=0 || config.bands>SIZE_MAX/(frames+tail))return false;
    set_geometry(frames,config,std::size_t(period));
    if(!average_.prepare(tail+1) || !correlation_.prepare(frames+tail,dsp_kernels::CorrelationNormalization::Unbiased,factory))return false;
    allocate();
    return dsp_kernels::rayleigh_weights(rayleigh_,ray);
}
void PreparedAdaptedBandEmphasis::set_geometry(std::size_t frames,AdaptedBandEmphasisConfig config,std::size_t period) noexcept {
    config_=config;maximum_frames_=frames;stride_=frames+tail;maximum_period_=period;
}
void PreparedAdaptedBandEmphasis::allocate() {
    rows_.resize(config_.bands*stride_);row_.resize(config_.bands);acf_.resize(maximum_period_);
    rayleigh_.resize(maximum_period_);comb_.resize(maximum_period_-1);weights_.resize(config_.bands);sorted_.resize(config_.bands);result_.resize(maximum_frames_);
}
bool PreparedAdaptedBandEmphasis::read(dsp_kernels::FloatMatrixSource source,std::size_t frames) noexcept {
    if(!source.read)return false;
    for(std::size_t frame=0;frame<frames;++frame){
        if(!source.read(source.context,frame,row_) || !nonnegative(row_))return false;
        for(std::size_t band=0;band<config_.bands;++band)rows_[band*stride_+frame]=row_[band];
    }
    return true;
}
bool PreparedAdaptedBandEmphasis::normalize(std::span<float> band,std::size_t frames) noexcept {
    float variance=0;
    if(!dsp_kernels::variance_float32(band.first(frames),variance))return false;
    const float deviation=std::sqrt(variance);
    if(deviation>0)for(std::size_t i=0;i<frames;++i)band[i]/=deviation;
    std::fill(band.begin()+std::ptrdiff_t(frames),band.end(),band[frames-1]);return true;
}
bool PreparedAdaptedBandEmphasis::threshold(std::span<float> band,std::size_t frames) noexcept {
    // The first sixteen outputs are discarded, fully flushing the FIR's old
    // state. Keep the original forward alignment and appended tail in ACF.
    average_.reset();
    for(std::size_t i=0;i<frames+tail;++i){
        float mean=0;if(!average_.process(band[i],mean))return false;
        if(i<tail)continue;
        const auto at=i-tail;band[at]=std::max(0.f,band[at]-mean);
        if(!std::isfinite(band[at]))return false;
    }
    return true;
}
bool PreparedAdaptedBandEmphasis::comb_weight(float& result) noexcept {
    // The source starts at lag period*harmonic + offset. The shared comb
    // starts one lag earlier; shifting the ACF and weights retains that index.
    const auto stop=(maximum_period_-3)/4-2;
    if(!harmonic_comb_response(std::span(acf_).subspan(1),std::span(rayleigh_).subspan(1),2,stop,4,comb_))return false;
    result=*std::max_element(comb_.begin(),comb_.end());
    return true;
}
bool PreparedAdaptedBandEmphasis::weight(std::size_t band,std::size_t frames) noexcept {
    auto values=std::span(rows_).subspan(band*stride_,frames+tail);
    if(!normalize(values,frames) || !threshold(values,frames))return false;
    std::fill(acf_.begin(),acf_.end(),0);
    const auto lags=std::min(acf_.size(),values.size());
    if(!correlation_.process(values,std::span(acf_).first(lags)))return false;
    return comb_weight(weights_[band]);
}
float PreparedAdaptedBandEmphasis::select_weights() noexcept {
    const float maximum=*std::max_element(weights_.begin(),weights_.end());
    if(maximum>0)for(float& value:weights_)value/=maximum;
    std::copy(weights_.begin(),weights_.end(),sorted_.begin());std::sort(sorted_.begin(),sorted_.end());
    return sorted_[std::size_t(std::floor(float(config_.bands)*.6f))];
}
bool PreparedAdaptedBandEmphasis::combine(std::size_t frames,std::span<float> output) noexcept {
    const float threshold=select_weights();std::fill_n(result_.begin(),frames,0);
    for(std::size_t band=0;band<config_.bands;++band)
        if(weights_[band]>=threshold)
            for(std::size_t i=0;i<frames;++i)result_[i]+=rows_[band*stride_+i]*weights_[band];
    if(!nonnegative(std::span(result_).first(frames)))return false;
    std::copy_n(result_.begin(),frames,output.begin());return true;
}
bool PreparedAdaptedBandEmphasis::process(dsp_kernels::FloatMatrixSource source,std::size_t frames,std::span<float> output) noexcept {
    if(!maximum_frames_ || frames>maximum_frames_ || output.size()!=frames)return false;
    if(!frames){std::fill(weights_.begin(),weights_.end(),0);return true;}
    if(!read(source,frames))return false;
    for(std::size_t band=0;band<config_.bands;++band)if(!weight(band,frames))return false;
    return combine(frames,output);
}

bool PreparedAdaptedBandEmphasis::storage_bytes(std::size_t frames,AdaptedBandEmphasisConfig c,
    std::size_t& bytes,const dsp_kernels::FourierBackendFactory* factory) noexcept {
    using namespace dsp_kernels;
    using namespace prepared_storage;
    if(!frames || frames>SIZE_MAX-tail || !c.bands || !std::isfinite(c.frame_rate) || c.frame_rate<=0)return false;
    const float period=std::round(5.944308390022676f*c.frame_rate);
    if(!std::isfinite(period) || period<32 || period>=float(PTRDIFF_MAX) || std::round(43.f*512.f/period)<=0)return false;
    std::size_t padded=0,rows=0,correlation=0;
    if(!mul_bytes(c.bands,frames+tail,rows) || !PreparedCausalAverage::storage_bytes(tail+1,padded) ||
       !PreparedVariableAutocorrelation::storage_bytes(frames+tail,CorrelationNormalization::Unbiased,correlation,factory))return false;
    const auto periods=std::size_t(period);
    if(!add_bytes(padded,correlation) || !add_array(padded,rows,sizeof(float)) ||
       !add_array(padded,c.bands,3*sizeof(float)) || !add_array(padded,periods,3*sizeof(float)) ||
       !add_array(padded,frames,sizeof(float)))return false;
    bytes=padded;
    return true;
}
std::size_t PreparedAdaptedBandEmphasis::workspace_bytes() const noexcept {
    return (rows_.capacity()+row_.capacity()+acf_.capacity()+rayleigh_.capacity()+comb_.capacity()+
        weights_.capacity()+sorted_.capacity()+result_.capacity())*sizeof(float)+
        average_.workspace_bytes()+correlation_.workspace_bytes();
}
}
