// SPDX-License-Identifier: GPL-3.0-or-later
// Port of Aubio src/onset/peakpicker.c and src/temporal/filter.c,
// revision ad5cf975aed08cc4562dd008cf9f83b12b82ffb8.
// Copyright (C) 2003-2009 Paul Brossier.
// C++/Float32 decomposition Copyright (C) 2026 Koba Production.
// GPL version3 or later, without warranty. See ../COPYING.
#include <rhythm_reference_ports/adaptive_peak_picker.h>
#include "source_median.h"
#include <dsp_kernels/order_statistics.h>
#include <dsp_kernels/sequence_statistics.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
namespace rhythm_reference_ports {
namespace {
bool finite(std::span<const float> values) noexcept {
    return std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x);});
}
bool mean(std::span<const float> values,float& output,bool source) noexcept {
    if(!source)return dsp_kernels::arithmetic_mean_float32(values,output);
    float sum=0;
    if(values.empty() || !dsp_kernels::sum_float32(values,sum,dsp_kernels::Float32Summation::Plain,true))return false;
    output=sum/float(values.size());return true;
}
bool peak(std::span<const float> values,std::size_t center) noexcept {
    return values[center]>values[center-1] && values[center]>values[center+1] && values[center]>0;
}
}
bool PreparedAdaptivePeakPicker::prepare(AdaptivePeakConfig c) {
    std::size_t bytes=0;if(!storage_bytes(c,bytes))return false;
    PreparedAdaptivePeakPicker next;next.config_=c;next.scratch_.resize(c.pre+c.post+1);
    if(next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedAdaptivePeakPicker::storage_bytes(AdaptivePeakConfig c,std::size_t& output) noexcept {
    if(c.pre>SIZE_MAX-c.post || c.pre+c.post==SIZE_MAX || !std::isfinite(c.threshold))return false;
    if(c.statistic<ThresholdStatistic::Median || c.statistic>ThresholdStatistic::Mean)return false;
    std::size_t bytes=0;
    if(!dsp_kernels::prepared_storage::add_array(bytes,c.pre+c.post+1,sizeof(float)))return false;
    output=bytes;return true;
}
void PreparedAdaptivePeakPicker::reset() noexcept {peak_.fill(0);}
bool PreparedAdaptivePeakPicker::state_compatible(const PreparedAdaptivePeakPicker& other) const noexcept {
    return !scratch_.empty() && config_.pre==other.config_.pre && config_.post==other.config_.post;
}
bool PreparedAdaptivePeakPicker::copy_state_from(const PreparedAdaptivePeakPicker& other) noexcept {
    if(!state_compatible(other))return false;
    config_=other.config_;
    peak_=other.peak_;
    return true;
}
bool PreparedAdaptivePeakPicker::set_threshold(float threshold) noexcept {
    if(scratch_.empty() || !std::isfinite(threshold))return false;
    config_.threshold=threshold;return true;
}
bool PreparedAdaptivePeakPicker::set_threshold_source(float value) noexcept {
    if(scratch_.empty())return false;
    config_.threshold=value;return true;
}
float PreparedAdaptivePeakPicker::statistic(std::span<const float> values,bool source) noexcept {
    std::copy(values.begin(),values.end(),scratch_.begin());
    if(config_.threshold_function)return config_.threshold_function(scratch_);
    if(config_.statistic==ThresholdStatistic::Median)
        return source?detail::aubio_source_median(scratch_):dsp_kernels::median_in_place(scratch_,dsp_kernels::EvenMedian::Lower);
    float value=0;
    return mean(scratch_,value,source)?value:std::numeric_limits<float>::quiet_NaN();
}
bool PreparedAdaptivePeakPicker::process(std::span<const float> values,AdaptivePeakObservation& output) noexcept {
    if(!finite(values))return false;
    return process_smoothed(values,output,false);
}
bool PreparedAdaptivePeakPicker::process_source(std::span<const float> values,AdaptivePeakObservation& output) noexcept {
    return process_smoothed(values,output,true);
}
bool PreparedAdaptivePeakPicker::process_smoothed(std::span<const float> values,AdaptivePeakObservation& output,bool source) noexcept {
    if(scratch_.empty() || values.size()!=scratch_.size())return false;
    float average=0;
    if(!mean(values,average,source))return false;
    const float median=statistic(values,source);
    const float thresholded=values[config_.post]-median-average*config_.threshold;
    if(!source && !std::isfinite(thresholded))return false;
    publish(average,median,thresholded,output,source);return true;
}
void PreparedAdaptivePeakPicker::publish(float average,float median,float thresholded,AdaptivePeakObservation& output,bool source) noexcept {
    peak_[0]=peak_[1];peak_[1]=peak_[2];peak_[2]=thresholded;
    const bool picked=config_.peak_function?config_.peak_function(peak_,1):peak(peak_,1);
    const float denominator=peak_[0]-2.f*peak_[1]+peak_[2];
    const float position=picked?1.f+((source || denominator!=0)?.5f*(peak_[0]-peak_[2])/denominator:0):0;
    output={picked,position,thresholded,average,median};
}
}
