// Adapted from librosa 1.0.0 beat.py: plp, ISC.
// Copyright (c) 2013--2026, librosa development team.
// Full notice: packaging/licenses/librosa.txt.
// Source: librosa/librosa@3e4ff7bf5898ac5b326e7dee56463b4b325b91cb.
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/local_pulse.h>
#include <dsp_kernels/tempogram.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace dsp_kernels {
namespace {
bool valid(const LocalPulseConfig& c) noexcept {
    return std::isfinite(c.frame_rate) && c.frame_rate>0 && std::isfinite(c.frame_rate*60.f) &&
        (!c.limit_min || !std::isnan(c.min_bpm)) &&
        (!c.limit_max || !std::isnan(c.max_bpm)) &&
        (!c.limit_min || !c.limit_max || c.max_bpm>c.min_bpm);
}
bool finite_prior(std::span<const float> prior) noexcept {
    return std::all_of(prior.begin(),prior.end(),[](float x){return !std::isnan(x) && x!=std::numeric_limits<float>::infinity();});
}
bool reset_overlap(PreparedOverlapAdd& overlap,std::size_t frames,bool ordered_weights) noexcept {
    if(ordered_weights)return overlap.reset_ordered(frames);
    overlap.reset();
    return true;
}
float bin_bpm(const LocalPulseConfig& config,std::size_t bin) noexcept {
    return 60.f*config.frame_rate*float(bin)/float(config.window.length);
}
float log_magnitude(float real,float imaginary) noexcept {
    if(real==0.f && imaginary==0.f)return 0.f;
    return std::log1p(1e6f*std::hypot(real,imaginary));
}
void clear_weaker_bins(std::span<float> spectrum,std::span<const float> scores,
                       std::size_t first,std::size_t end,float peak) noexcept {
    for(std::size_t i=first;i<end;++i)if(scores[i]<peak){spectrum[2*i]=0;spectrum[2*i+1]=0;}
}
}
bool PreparedLocalPulse::prepare(std::size_t maximum,LocalPulseConfig config,std::span<const float> coefficients) {
    std::size_t required=0;if(!storage_bytes(maximum,config,coefficients,required))return false;
    if(!maximum || !valid(config))return false;
    PreparedLocalPulse next;if(!next.window_.prepare(config.window,coefficients) || !next.inverse_.prepare(config.window.length))return false;
    if(!next.overlap_.prepare(next.window_.frames(maximum),next.window_.coefficients(),config.window.hop,config.window.center))return false;
    next.prepare_buffers(maximum,config);
    if(next.workspace_bytes()>required)return false;
    *this=std::move(next);return true;
}
void PreparedLocalPulse::prepare_buffers(std::size_t maximum,LocalPulseConfig config) {
    maximum_samples_=maximum;
    const auto length=config.window.length;
    bins_=length/2+1;
    prepare_tempo_band(config);
    spectrum_.resize(2*bins_);
    score_.resize(bins_);
    real_.resize(length);
    imaginary_.resize(length);
    transformed_.resize(2*length);
    frame_.resize(length);
    pulse_.resize(maximum);
    prior_row_.resize(bins_);
}
void PreparedLocalPulse::prepare_tempo_band(const LocalPulseConfig& config) noexcept {
    while(config.limit_min && first_tempo_bin_<bins_ && bin_bpm(config,first_tempo_bin_)<config.min_bpm)
        ++first_tempo_bin_;
    end_tempo_bin_=first_tempo_bin_;
    while(end_tempo_bin_<bins_ && (!config.limit_max || bin_bpm(config,end_tempo_bin_)<=config.max_bpm))
        ++end_tempo_bin_;
}
bool PreparedLocalPulse::load(FloatMatrixSource source,std::size_t index,std::span<const float> prior) noexcept {
    if(!source.read || !source.read(source.context,index,spectrum_))return false;
    if(!std::all_of(spectrum_.begin(),spectrum_.end(),[](float x){return std::isfinite(x);}))return false;
    std::fill_n(spectrum_.begin(),2*first_tempo_bin_,0.f);
    std::fill(spectrum_.data()+2*end_tempo_bin_,spectrum_.data()+spectrum_.size(),0.f);
    return select(prior);
}
bool PreparedLocalPulse::score_bins(std::span<const float> prior,std::size_t first,std::size_t end) noexcept {
    for(std::size_t i=first;i<end;++i){
        score_[i]=log_magnitude(spectrum_[2*i],spectrum_[2*i+1])+(prior.empty()?0:prior[i]);
        if(std::isnan(score_[i]) || score_[i]==std::numeric_limits<float>::infinity())return false;
    }
    return true;
}
float PreparedLocalPulse::peak_score(std::size_t first,std::size_t end) const noexcept {
    if(first==end)return 0.f;
    const float peak=*std::max_element(score_.begin()+first,score_.begin()+end);
    // Each omitted bin has score +0. Keep its original precedence on ties.
    if(first)return std::max(0.f,peak);
    return end<bins_?std::max(peak,0.f):peak;
}
bool PreparedLocalPulse::select(std::span<const float> prior) noexcept {
    // A prior can select the masked-out bins, so it still scores the full row.
    const auto first=prior.empty()?first_tempo_bin_:0;
    const auto end=prior.empty()?end_tempo_bin_:bins_;
    if(!score_bins(prior,first,end))return false;
    const float peak=peak_score(first,end);
    clear_weaker_bins(spectrum_,score_,first,end,peak);
    const float scale=divisor(first,end);
    for(auto& value:std::span(spectrum_).subspan(2*first,2*(end-first)))if(value!=0.f)value/=scale;
    return true;
}
float PreparedLocalPulse::divisor(std::size_t first,std::size_t end) const noexcept {
    // Original np.max on complex bins is lexicographic, NOT max(abs(bin)).
    // A run of discarded +0 bins is represented by its first occurrence.
    float re=0.f,im=0.f;
    if(!first && end){re=spectrum_[0];im=spectrum_[1];++first;}
    for(std::size_t i=first;i<end;++i)if(spectrum_[2*i]>re || (spectrum_[2*i]==re && spectrum_[2*i+1]>im)){re=spectrum_[2*i];im=spectrum_[2*i+1];}
    if(end<bins_ && (0.f>re || (0.f==re && 0.f>im))){re=0.f;im=0.f;}
    return std::sqrt(std::numeric_limits<float>::min())+std::hypot(re,im);
}
void PreparedLocalPulse::expand_spectrum() noexcept {
    for(std::size_t i=0;i<bins_;++i){
        real_[i]=spectrum_[2*i];imaginary_[i]=spectrum_[2*i+1];
        const auto mirror=real_.size()-i;
        if(i && mirror!=i){real_[mirror]=real_[i];imaginary_[mirror]=-imaginary_[i];}
    }
    imaginary_[0]=0;if(real_.size()%2==0)imaginary_[real_.size()/2]=0;
}
bool PreparedLocalPulse::reconstruct() noexcept {
    expand_spectrum();
    if(!inverse_.process(real_,imaginary_,transformed_,true))return false;
    for(std::size_t i=0;i<frame_.size();++i)frame_[i]=transformed_[2*i];
    return true;
}
bool PreparedLocalPulse::add_frame(FloatMatrixSource source,std::size_t index,std::span<const float> prior,
                                   CachedFrames cache) noexcept {
    std::span<float> saved;
    const auto slot=index-cache.first;
    if(!cache.values.empty() && index>=cache.first && slot<cache.values.size()/frame_.size())
        saved=cache.values.subspan(slot*frame_.size(),frame_.size());
    if(!saved.empty() && slot>=cache.reused_first && slot<cache.reused_end)return overlap_.add(index,saved);
    if(!load(source,index,prior) || !reconstruct())return false;
    if(!saved.empty())std::copy(frame_.begin(),frame_.end(),saved.begin());
    return overlap_.add(index,frame_);
}
bool PreparedLocalPulse::read_prior(FloatMatrixSource rows,std::size_t index,std::span<const float>& prior) noexcept {
    if(!rows.read(rows.context,index,prior_row_) || !finite_prior(prior_row_))return false;
    prior=prior_row_;
    return true;
}
bool PreparedLocalPulse::process(FloatMatrixSource source,std::size_t frames,std::span<float> output,std::span<const float> prior,FloatMatrixSource prior_rows) noexcept {
    return process_frames(source,frames,output,prior,prior_rows,{});
}
bool PreparedLocalPulse::process_frames(FloatMatrixSource source,std::size_t frames,std::span<float> output,
                                        std::span<const float> prior,FloatMatrixSource prior_rows,CachedFrames cache,
                                        bool ordered_weights) noexcept {
    if(!maximum_samples_ || output.size()>maximum_samples_ || frames!=window_.frames(output.size()) ||
       (!prior.empty() && prior.size()!=bins_) || !finite_prior(prior) || (prior_rows.read && !prior.empty()))return false;
    if(!reset_overlap(overlap_,frames,ordered_weights))return false;
    for(std::size_t i=0;i<frames;++i){
        if(prior_rows.read && !read_prior(prior_rows,i,prior))return false;
        if(!add_frame(source,i,prior,cache))return false;
    }
    return finish(output);
}
bool PreparedLocalPulse::finish(std::span<float> output) noexcept {
    auto values=std::span(pulse_).first(output.size());if(!overlap_.finish(values))return false;
    for(auto& value:values)value=std::max(0.f,value);
    if(!normalize_vector(values,VectorNormalization::Maximum))return false;
    std::copy(values.begin(),values.end(),output.begin());return true;
}
}


namespace dsp_kernels {
bool PreparedLocalPulse::storage_bytes(std::size_t maximum,LocalPulseConfig c,std::span<const float> coeff,std::size_t& out) noexcept {
    if(!maximum || !valid(c))return false;
    std::size_t bytes=0,nested=0,frames=0;
    if(!PreparedTemporalWindow::storage_bytes(c.window,coeff,bytes) || !PreparedTemporalWindow::frame_count(c.window,maximum,frames) ||
       !PreparedFourierTransform::storage_bytes(c.window.length,nested) || !prepared_storage::add_bytes(bytes,nested) ||
       !PreparedOverlapAdd::storage_bytes(frames,c.window.length,c.window.hop,OverlapNormalization::WindowSquared,OverlapSampleSelection::All,nested) ||
       !prepared_storage::add_bytes(bytes,nested))return false;
    if(!prepared_storage::add_array(bytes,c.window.length,5*sizeof(float)) ||
       !prepared_storage::add_array(bytes,c.window.length/2+1,4*sizeof(float)) || !prepared_storage::add_array(bytes,maximum,sizeof(float)))return false;
    out=bytes;return true;
}
std::size_t PreparedLocalPulse::workspace_bytes() const noexcept {
    return window_.workspace_bytes()+inverse_.workspace_bytes()+overlap_.workspace_bytes()+
        (spectrum_.capacity()+score_.capacity()+real_.capacity()+imaginary_.capacity()+transformed_.capacity()+frame_.capacity()+pulse_.capacity()+prior_row_.capacity())*sizeof(float);
}
}
