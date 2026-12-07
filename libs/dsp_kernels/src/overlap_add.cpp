// The sum-of-squared-window compensation follows librosa 1.0.0 core.istft.
// ISC, Copyright (c) 2013--2026 librosa development team.
// Full notice: packaging/licenses/librosa.txt.
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/overlap_add.h>
#include "numeric_arithmetic.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace dsp_kernels {
namespace {
bool normal_squared_weight(float value) noexcept {
    // Exclude nonzero coefficients whose square can depend on whether
    // subnormals are flushed. 0x20000000 is the Float32 magnitude 2^-63.
    const auto magnitude=std::bit_cast<std::uint32_t>(value)&0x7fffffffu;
    return !magnitude || magnitude>=0x20000000u;
}
}
void PreparedOverlapAdd::configure(std::size_t frames,std::span<const float> window,std::size_t hop,bool center,OverlapNormalization normalization,OverlapSampleSelection selection) {
    maximum_frames_=frames;hop_=hop;offset_=center?window.size()/2:0;
    window_.assign(window.begin(),window.end());
    sum_.resize((frames-1)*hop+std::max(window.size(),hop));
    normalization_=normalization;selection_=selection;
    cacheable_weights_=std::all_of(window_.begin(),window_.end(),normal_squared_weight);
    weight_.resize(sum_.size());
    reset();
}
bool PreparedOverlapAdd::prepare(std::size_t frames,std::span<const float> window,std::size_t hop,bool center,
                                 OverlapNormalization normalization,OverlapSampleSelection selection) {
    std::size_t required=0;if(!storage_bytes(frames,window.size(),hop,normalization,selection,required))return false;
    if(!std::all_of(window.begin(),window.end(),[](float value){return std::isfinite(value);}))return false;
    PreparedOverlapAdd next;
    next.configure(frames,window,hop,center,normalization,selection);
    if(next.workspace_bytes()>required)return false;
    *this=std::move(next);return true;
}
void PreparedOverlapAdd::reset_signal() noexcept {
    std::fill(sum_.begin(),sum_.end(),0.f);used_=0;valid_=maximum_frames_>0;
}
void PreparedOverlapAdd::reset() noexcept {
    reset_signal();
    std::fill(weight_.begin(),weight_.end(),0.f);
    cached_weight_frames_=ordered_frames_=next_ordered_frame_=0;
    reuse_weights_=false;ordered_=false;
}
bool PreparedOverlapAdd::reset_ordered(std::size_t frames) noexcept {
    if(frames>maximum_frames_ || normalization_!=OverlapNormalization::WindowSquared ||
       selection_!=OverlapSampleSelection::All)return false;
    reset_signal();
    ordered_=true;ordered_frames_=frames;next_ordered_frame_=0;
    reuse_weights_=frames && frames==cached_weight_frames_ && numeric_detail::known_nearest_rounding();
    if(!reuse_weights_){
        std::fill(weight_.begin(),weight_.end(),0.f);
        cached_weight_frames_=0;
    }
    return true;
}
bool PreparedOverlapAdd::add(std::size_t frame,std::span<const float> values) noexcept {
    if(!valid_ || frame>=maximum_frames_ || values.size()!=window_.size())return false;
    if(ordered_ && (frame!=next_ordered_frame_ || frame>=ordered_frames_))return false;
    if(!std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x);}))return false;
    const auto start=frame*hop_;
    if(!add_samples(start,values))return false;
    if(ordered_ && ++next_ordered_frame_==ordered_frames_ && cacheable_weights_ &&
       numeric_detail::known_nearest_rounding())cached_weight_frames_=ordered_frames_;
    used_=std::max(used_,start+values.size());return true;
}
bool PreparedOverlapAdd::add_samples(std::size_t start,std::span<const float> values) noexcept {
    if(reuse_weights_)return add_with_cached_weights(start,values);
    for(std::size_t i=0;i<values.size();++i)if(!accumulate(start+i,values[i],window_[i]))return false;
    return true;
}
bool PreparedOverlapAdd::add_with_cached_weights(std::size_t start,std::span<const float> values) noexcept {
    for(std::size_t i=0;i<values.size();++i){
        const float sample=values[i]*window_[i];
        if(!std::isfinite(sample)){valid_=false;return false;}
        const auto at=start+i;
        accumulate_overlap_sample(sum_[at],weight_[at],sample,window_[i],OverlapNormalization::None);
        if(!std::isfinite(sum_[at])){valid_=false;return false;}
    }
    return true;
}
bool PreparedOverlapAdd::accumulate(std::size_t index,float value,float window) noexcept {
    const float sample=value*window;
    if(!std::isfinite(sample)){valid_=false;return false;}
    if(selection_==OverlapSampleSelection::Positive && sample<=0)return true;
    accumulate_overlap_sample(sum_[index],weight_[index],sample,window,normalization_);
    valid_=std::isfinite(sum_[index]) && std::isfinite(weight_[index]);return valid_;
}
bool PreparedOverlapAdd::finish(std::span<float> output) const noexcept {
    if(!valid_ || offset_>sum_.size() || output.size()>sum_.size()-offset_ ||
       (ordered_ && next_ordered_frame_!=ordered_frames_))return false;
    for(std::size_t i=0;i<output.size();++i){
        const auto at=i+offset_;const float scale=weight_[at];
        output[i]=at>=used_?0:normalized_overlap_sample(sum_[at],scale,normalization_);
    }
    return true;
}
}


namespace dsp_kernels {
bool PreparedOverlapAdd::storage_bytes(std::size_t frames,std::size_t window,std::size_t hop,
    OverlapNormalization normalization,OverlapSampleSelection selection,std::size_t& out) noexcept {
    if(!frames || !window || !hop || frames-1>(SIZE_MAX-std::max(window,hop))/hop ||
       unsigned(normalization)>unsigned(OverlapNormalization::None) || unsigned(selection)>unsigned(OverlapSampleSelection::Positive))return false;
    std::size_t bytes=0;
    if(!prepared_storage::add_array(bytes,window,sizeof(float)) ||
       !prepared_storage::add_array(bytes,(frames-1)*hop+std::max(window,hop),2*sizeof(float)))return false;
    out=bytes;return true;
}
}
