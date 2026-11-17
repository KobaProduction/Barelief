// SPDX-License-Identifier: AGPL-3.0-or-later
// Port of MTG/essentia PeakDetection at b9fa6cb674ca43dfb94d28d293aeda441c6745db.
// Copyright (C) 2006-2021 Music Technology Group, Universitat Pompeu Fabra.
// Float32 decomposition Copyright (C) 2026 Koba Production. See ../AGPL-COPYING.
#include <rhythm_reference_ports/interpolated_peaks.h>
#include <dsp_kernels/peaks.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <cmath>
#include <utility>

#include <limits>

namespace rhythm_reference_ports {
namespace {
template<bool source>
bool amplitude_order(const InterpolatedPeak& a,const InterpolatedPeak& b) noexcept {
    if constexpr(!source)return a.value==b.value?a.position<b.position:a.value>b.value;
    if(a.value>b.value)return true;
    if(b.value>a.value)return false;
    return a.position<b.position;
}
template<bool source>
bool position_order(const InterpolatedPeak& a,const InterpolatedPeak& b) noexcept {
    if constexpr(!source)return a.position==b.position?a.value>b.value:a.position<b.position;
    if(a.position<b.position)return true;
    if(b.position<a.position)return false;
    return a.value>b.value;
}
bool valid_coordinates(InterpolatedPeakConfig c) noexcept {
    if(!(c.range>0) || !(c.minimum>=0) || !(c.minimum<c.maximum))return false;
    return c.profile==InterpolatedPeakProfile::Essentia ||
        (std::isfinite(c.range) && std::isfinite(c.minimum) && std::isfinite(c.maximum));
}
}
bool PreparedInterpolatedPeaks::configure(std::size_t capacity,InterpolatedPeakConfig config) {
    config_=config;
    capacity_=capacity;
    peaks_.resize(capacity);
    if(essentia_profile())ranks_.resize(capacity);
    return true;
}
std::size_t PreparedInterpolatedPeaks::workspace_bytes() const noexcept {
    return peaks_.capacity()*sizeof(InterpolatedPeak)+ranks_.capacity()*sizeof(std::size_t);
}
bool PreparedInterpolatedPeaks::storage_bytes(std::size_t capacity,InterpolatedPeakConfig config,std::size_t& bytes) noexcept {
    if(capacity<2 || !config.maximum_peaks || !valid_coordinates(config) || !(config.minimum_distance>=0))return false;
    if(config.ordering!=PeakOrdering::Position && config.ordering!=PeakOrdering::Amplitude)return false;
    const auto width=sizeof(InterpolatedPeak);
    if(config.profile==InterpolatedPeakProfile::Essentia) {
        if(capacity>std::size_t(std::numeric_limits<int>::max()))return false;
        return dsp_kernels::prepared_storage::mul_bytes(capacity,width+sizeof(std::size_t),bytes);
    }
    if(config.profile!=InterpolatedPeakProfile::Rhythm || !std::isfinite(config.threshold) ||
       !std::isfinite(config.minimum_distance))return false;
    return dsp_kernels::prepared_storage::mul_bytes(capacity,width,bytes);
}
bool PreparedInterpolatedPeaks::prepare(std::size_t capacity,InterpolatedPeakConfig config) {
    PreparedInterpolatedPeaks next;std::size_t bytes=0;
    if(!storage_bytes(capacity,config,bytes) || !next.configure(capacity,config) || next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
void PreparedInterpolatedPeaks::append(InterpolatedPeak peak) noexcept {
    if(count_<peaks_.size())peaks_[count_++]=peak;
}
InterpolatedPeak PreparedInterpolatedPeaks::candidate(std::span<const float> input,std::size_t first,std::size_t last,float scale) const noexcept {
    const float center=input[first];
    if(!config_.interpolate || !first)return {float(first)*scale,center};
    if(first!=last)return {(float(first+last)*.5f)*scale,center};
    const float left=input[first-1],right=input[first+1];
    const auto policy=essentia_profile()?dsp_kernels::QuadraticPeakPolicy::SourceQuotient
                                        :dsp_kernels::QuadraticPeakPolicy::FiniteClamped;
    const float shift=dsp_kernels::quadratic_peak_offset(left,center,right,policy);
    const float value=essentia_profile()?float(center-.25*(left-right)*shift)
                                       :center-.25f*(left-right)*shift;
    return {(float(first)+shift)*scale,value};
}
namespace {
std::pair<std::size_t,std::size_t> next_plateau(std::span<const float> input,std::size_t i) noexcept {
    const auto last=input.size()-1;
    while(i+1<last && input[i]>=input[i+1])++i;
    while(i+1<last && input[i]<input[i+1])++i;
    auto j=i;
    while(j+1<last && input[j]==input[j+1])++j;
    return {i,j};
}
}
PreparedInterpolatedPeaks::WalkResult PreparedInterpolatedPeaks::walk(
    std::span<const float> input,std::size_t& i,float scale) noexcept {
    const auto start=i;
    const auto last=input.size()-1;
    const auto [first,j]=next_plateau(input,i);
    i=first;
    if(j+1<last && input[j+1]<input[j] && input[j]>config_.threshold){
        const auto peak=candidate(input,i,j,scale);
        if(peak.position>config_.maximum)return WalkResult::StoppedAtMaximum;
        append(peak);
    }
    i=j;
    if(i+1>=last)return WalkResult::Done;
    return i==start?WalkResult::NonAdvancing:WalkResult::Continue;
}
void PreparedInterpolatedPeaks::append_upper_endpoint(std::span<const float> input,float scale) noexcept {
    const auto last=input.size()-1;
    const float upper=config_.maximum/scale;
    if(float(last-1)<upper && upper<=float(last) && input[last]>input[last-1] && input[last]>config_.threshold)
        append({float(last)*scale,input[last]});
}
PeakProcessStatus PreparedInterpolatedPeaks::collect(std::span<const float> input,float scale) noexcept {
    const float start=std::ceil(config_.minimum/scale);
    if(std::isnan(start) || (essentia_profile() && double(start)>=std::numeric_limits<int>::max()))
        return PeakProcessStatus::InvalidStart;
    if(essentia_profile()?double(start)>=double(input.size()):start>=float(input.size()))
        return PeakProcessStatus::Ready;
    const auto i=std::size_t(start);
    if(essentia_profile() && input.size()==2 && i==0)return PeakProcessStatus::TwoBinZeroStart;
    return collect_from(input,scale,i);
}
PeakProcessStatus PreparedInterpolatedPeaks::collect_from(
    std::span<const float> input,float scale,std::size_t i) noexcept {
    if(i+1<input.size() && input[i]>input[i+1] && input[i]>config_.threshold)
        append({float(i)*scale,input[i]});
    auto state=WalkResult::Continue;
    while(state==WalkResult::Continue)state=walk(input,i,scale);
    if(state==WalkResult::NonAdvancing)return PeakProcessStatus::NonAdvancing;
    if(state==WalkResult::Done && i==input.size()-2 && i &&
       input[i-1]<input[i] && input[i+1]<input[i] && input[i]>config_.threshold)
        append(candidate(input,i,i,scale));
    append_upper_endpoint(input,scale);
    return PeakProcessStatus::Ready;
}
bool PreparedInterpolatedPeaks::within_distance(float accepted,float candidate) const noexcept {
    if(essentia_profile())return accepted-config_.minimum_distance<candidate && candidate<accepted+config_.minimum_distance;
    return std::abs(candidate-accepted)<config_.minimum_distance;
}
bool PreparedInterpolatedPeaks::separated(std::size_t index,std::size_t accepted) const noexcept {
    for(std::size_t j=0;j<accepted;++j)
        if(within_distance(peaks_[j].position,peaks_[index].position))return false;
    return true;
}
bool PreparedInterpolatedPeaks::distance_filter() noexcept {
    if(!sort(PeakOrdering::Amplitude))return false;
    std::size_t accepted=0;
    for(std::size_t i=0;i<count_;++i)if(separated(i,accepted))peaks_[accepted++]=peaks_[i];
    count_=accepted;
    return true;
}
namespace {
using PeakComparison=bool (*)(const InterpolatedPeak&,const InterpolatedPeak&);
bool ranks_agree(std::span<const InterpolatedPeak> peaks,std::span<const std::size_t> ranks,
                 PeakComparison compare) noexcept {
    for(std::size_t i=0;i<peaks.size();++i)
        for(std::size_t j=0;j<peaks.size();++j)
            if(compare(peaks[i],peaks[j])!=(ranks[i]<ranks[j]))return false;
    return true;
}
}
bool PreparedInterpolatedPeaks::sortable(bool (*compare)(const InterpolatedPeak&,const InterpolatedPeak&)) noexcept {
    const auto unordered=[](const InterpolatedPeak& peak){return std::isnan(peak.position) || std::isnan(peak.value);};
    if(count_<3 || std::none_of(peaks().begin(),peaks().end(),unordered))return true;
    // For exceptional IEEE values only, verify that ordering agrees with ranks.
    // An incomparable NaN equates two otherwise ordered peaks in some inputs.
    for(std::size_t i=0;i<count_;++i)
        ranks_[i]=std::count_if(peaks().begin(),peaks().end(),[&](const auto& peak){return compare(peak,peaks_[i]);});
    return ranks_agree(peaks(),std::span(ranks_).first(count_),compare);
}
bool PreparedInterpolatedPeaks::sort(PeakOrdering ordering) noexcept {
    const bool amplitude=ordering==PeakOrdering::Amplitude;
    const auto compare=essentia_profile()?(amplitude?amplitude_order<true>:position_order<true>)
                                          :(amplitude?amplitude_order<false>:position_order<false>);
    if(essentia_profile() && !sortable(compare))return false;
    std::sort(peaks_.begin(),peaks_.begin()+std::ptrdiff_t(count_),compare);
    return true;
}
bool PreparedInterpolatedPeaks::order() noexcept {
    const bool distance=config_.minimum_distance>0 && count_>1;
    if(distance && !distance_filter())return false;
    const bool needs_sort=!essentia_profile() || (distance==(config_.ordering==PeakOrdering::Position));
    if(needs_sort && !sort(config_.ordering))return false;
    count_=std::min(count_,config_.maximum_peaks);
    return true;
}
bool PreparedInterpolatedPeaks::set_threshold(float threshold) noexcept {
    if(!capacity_ || (!essentia_profile() && !std::isfinite(threshold)))return false;
    config_.threshold=threshold;return true;
}
bool PreparedInterpolatedPeaks::set_coordinates(float range,float minimum,float maximum) noexcept {
    auto next=config_;
    next.range=range;next.minimum=minimum;next.maximum=maximum;
    if(!capacity_ || !valid_coordinates(next))return false;
    config_=next;return true;
}
bool PreparedInterpolatedPeaks::process(std::span<const float> input) noexcept {
    if(input.size()<2 || input.size()>capacity_) {
        status_=PeakProcessStatus::InvalidSize;return false;
    }
    if(!essentia_profile() && !std::all_of(input.begin(),input.end(),[](float value){return std::isfinite(value);})) {
        status_=PeakProcessStatus::NonFiniteInput;return false;
    }
    count_=0;
    status_=collect(input,config_.range/float(input.size()-1));
    if(status_!=PeakProcessStatus::Ready)return false;
    if(!order())status_=PeakProcessStatus::UnorderedPeaks;
    return status_==PeakProcessStatus::Ready;
}
}
