// SPDX-License-Identifier: GPL-3.0-or-later
// Port of BTrack@9d6127618a5679e9caa74c594b88f1d74f0e035f/src/BTrack.cpp.
// Copyright (C) 2008-2014 Queen Mary University of London, Adam Stark.
// C++/Float32 decomposition Copyright (C) 2026 Koba Production.
// GPL version3 or any later version; no warranty. See ../COPYING.
#include <rhythm_reference_ports/predictive_beat_tracker.h>
#include <dsp_kernels/sequence_statistics.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>
#include <dsp_kernels/prepared_storage.h>
namespace rhythm_reference_ports {
namespace {
constexpr std::size_t first_comb_period=2,last_comb_period=127;

bool normalized(std::span<float> values) noexcept {
    const float total=std::accumulate(values.begin(),values.end(),0.f);
    if(!std::isfinite(total))return false;
    if(total>0)for(auto& value:values)value/=total;
    return true;
}
float mean(std::span<const float> values,std::size_t begin,std::size_t end) noexcept {
    if(end<=begin)return 0;
    float result=0;
    return dsp_kernels::arithmetic_mean_float32(values.subspan(begin,end-begin),result)?
        result:std::numeric_limits<float>::quiet_NaN();
}
void fill_thresholds(std::span<const float> values,std::span<float> thresholds) noexcept {
    const auto count=values.size(),boundary=std::min(count,std::size_t{7});
    for(std::size_t i=0;i<=boundary && i<count;++i)thresholds[i]=mean(values,1,std::min(i+8,count));
    for(std::size_t i=boundary+1;i+7<count;++i)thresholds[i]=mean(values,i-8,i+7);
    for(std::size_t i=count>7?count-7:0;i<count;++i)thresholds[i]=mean(values,i>7?i-7:1,count);
}
bool prediction_geometry(std::size_t count,float period) noexcept {
    if(count>std::size_t(PTRDIFF_MAX)/2 || !std::isfinite(period) || period<1)return false;
    const float width=std::round(2.f*period);
    return std::isfinite(width) && width<float(SIZE_MAX) && std::size_t(width)<=count;
}
bool valid_tempo_range(PredictiveTempoConfig c) noexcept {
    return std::isfinite(c.minimum_bpm) && c.minimum_bpm>0 &&
        std::isfinite(40.f*c.maximum_bpm) && c.maximum_bpm>=2.f*c.minimum_bpm &&
        std::isfinite(c.preferred_bpm) && c.preferred_bpm>=c.minimum_bpm && c.preferred_bpm<=c.maximum_bpm;
}
bool valid_comb_geometry(PredictiveTempoConfig c) noexcept {
    const float factor=60.f*c.resampled_frame_rate;
    if(!valid_tempo_range(c) || !std::isfinite(factor) || factor<=0)return false;
    const float longest=std::round(factor/c.minimum_bpm);
    const float shortest=std::round(factor/(2.f*c.maximum_bpm));
    return longest<=float(last_comb_period) && shortest>=float(first_comb_period);
}
float grid_tempo(PredictiveTempoConfig c,std::size_t index) noexcept {
    if(index==40)return c.maximum_bpm;
    return c.minimum_bpm+(c.maximum_bpm-c.minimum_bpm)*float(index)/40.f;
}
float folded_tempo(float bpm,PredictiveTempoConfig c) noexcept {
    if(!std::isfinite(bpm) || bpm<=0)return 0;
    while(bpm>c.maximum_bpm)bpm*=.5f;
    while(bpm<c.minimum_bpm)bpm*=2.f;
    return bpm<=c.maximum_bpm?bpm:0;
}
}
bool PreparedCombTempoTransition::prepare(std::size_t hop) noexcept {
    std::size_t bytes=0;if(!storage_bytes(hop,bytes))return false;
    config_={};explicit_clock_=false;hop_=hop;prepare_weights();reset();return true;
}
bool PreparedCombTempoTransition::prepare(PredictiveTempoConfig c) noexcept {
    std::size_t bytes=0;if(!storage_bytes(c,bytes))return false;
    config_=c;explicit_clock_=true;hop_=1;prepare_weights();reset();return true;
}
bool PreparedCombTempoTransition::storage_bytes(std::size_t hop,std::size_t& output) noexcept {
    if(!hop || hop>262144)return false;
    output=0;return true;
}
bool PreparedCombTempoTransition::storage_bytes(PredictiveTempoConfig c,std::size_t& output) noexcept {
    const float factor=60.f*c.frame_rate;
    if(!std::isfinite(factor) || factor<=0 || !valid_comb_geometry(c) ||
       !std::isfinite(factor/c.minimum_bpm) || std::round(factor/c.maximum_bpm)<1.f)return false;
    output=0;return true;
}
void PreparedCombTempoTransition::prepare_weights() noexcept {
    for(std::size_t from=0;from<41;++from)for(std::size_t to=0;to<41;++to){
        const float distance=float(to)-float(from);
        transitions_[from*41+to]=std::exp(-distance*distance/50.f)/(5.f*std::sqrt(2.f*std::numbers::pi_v<float>));
    }
}
void PreparedCombTempoTransition::reset() noexcept {
    fixed_=false;bpm_=config_.preferred_bpm;previous_.fill(1);fixed_previous_.fill(0);current_.fill(0);observation_.fill(0);
}
bool btrack_adaptive_threshold(std::span<const float> input,std::span<float> output) noexcept {
    if((input.size()!=512 && input.size()!=128) || output.size()!=input.size())return false;
    fill_thresholds(input,output);
    for(std::size_t i=0;i<input.size();++i)output[i]=std::max(0.f,input[i]-output[i]);
    return true;
}
bool PreparedBTrackCombResponse::prepare() noexcept {
    prepare_weights(43.f);return true;
}
bool PreparedBTrackCombResponse::prepare(PredictiveTempoConfig c) noexcept {
    if(!valid_comb_geometry(c))return false;
    prepare_weights(60.f*c.resampled_frame_rate/c.preferred_bpm);return true;
}
void PreparedBTrackCombResponse::prepare_weights(float preferred) noexcept {
    for(std::size_t i=0;i<rayleigh_.size();++i)
        rayleigh_[i]=float(i)/(preferred*preferred)*std::exp(-float(i*i)/(2.f*preferred*preferred));
}
bool PreparedBTrackCombResponse::process(std::span<const float> input,std::span<float> output) const noexcept {
    if(input.size()!=512 || output.size()!=128)return false;
    std::fill(output.begin(),output.end(),0);
    for(std::size_t period=first_comb_period;period<=last_comb_period;++period)
        for(std::ptrdiff_t harmonic=1;harmonic<=4;++harmonic)
            for(std::ptrdiff_t offset=1-harmonic;offset<=harmonic-1;++offset){
                const auto index=std::size_t(std::ptrdiff_t(period)*harmonic+offset-1);
                output[period-1]+=input[index]*rayleigh_[period-1]/float(2*harmonic-1);
            }
    return true;
}
bool btrack_comb_observations(std::span<const float> input,std::span<float> output) noexcept {
    return btrack_comb_observations(input,output,{});
}
bool btrack_comb_observations(std::span<const float> input,std::span<float> output,PredictiveTempoConfig c) noexcept {
    if(input.size()!=128 || output.size()!=41 || !valid_comb_geometry(c))return false;
    const float factor=60.f*c.resampled_frame_rate;
    for(std::size_t i=0;i<output.size();++i){
        const float tempo=grid_tempo(c,i);
        const auto first=std::size_t(std::round(factor/tempo));
        const auto second=std::size_t(std::round(factor/(2.f*tempo)));
        output[i]=input[first-1]+input[second-1];
    }
    return true;
}
void PreparedCombTempoTransition::transition() noexcept {
    if(fixed_)previous_=fixed_previous_;
    for(std::size_t to=0;to<41;++to){
        float maximum=0;
        for(std::size_t from=0;from<41;++from)maximum=std::max(maximum,previous_[from]*transitions_[from*41+to]);
        current_[to]=maximum*observation_[to];
    }
}
float PreparedCombTempoTransition::select() noexcept {
    const auto selected=std::size_t(std::max_element(current_.begin(),current_.end())-current_.begin());
    previous_=current_;
    const float tempo=grid_tempo(config_,selected);
    const float period=std::round(explicit_clock_?60.f*config_.frame_rate/tempo:60.f*44100.f/(tempo*float(hop_)));
    bpm_=period>0?(explicit_clock_?60.f*config_.frame_rate/period:60.f*44100.f/(float(hop_)*period)):0;
    return period;
}
float PreparedCombTempoTransition::tempo_bpm(std::size_t index) const noexcept {
    return index<observation_.size()?grid_tempo(config_,index):0;
}
std::size_t PreparedCombTempoTransition::tempo_index(float bpm) const noexcept {
    const float folded=folded_tempo(bpm,config_);
    if(folded<=0)return observation_.size();
    return std::size_t(std::round(40.f*(folded-config_.minimum_bpm)/(config_.maximum_bpm-config_.minimum_bpm)));
}
bool PreparedCombTempoTransition::advance_observations(std::span<const float> values,float& period) noexcept {
    if(!hop_ || values.size()!=observation_.size() ||
       !std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x) && x>=0;}))return false;
    std::copy(values.begin(),values.end(),observation_.begin());transition();
    if(!normalized(current_))return false;
    period=select();return period>0;
}
bool PreparedCombTempoTransition::set_tempo(float bpm) noexcept {
    if(!hop_)return false;
    const auto index=tempo_index(bpm);if(index>=41)return false;
    previous_.fill(0);previous_[index]=1;return true;
}
bool PreparedCombTempoTransition::fix_tempo(float bpm) noexcept {
    if(!hop_)return false;
    const auto index=tempo_index(bpm);if(index>=41)return false;
    fixed_previous_.fill(0);fixed_previous_[index]=1;fixed_=true;return true;
}
bool PreparedBeatPrediction::prepare(std::size_t count,float period,float tightness,float alpha) {
    std::size_t bytes=0;if(!storage_bytes(count,period,tightness,alpha,bytes))return false;
    PreparedBeatPrediction next;if(!next.score_.prepare(count))return false;
    next.period_=period;next.tightness_=tightness;next.alpha_=alpha;
    next.future_.resize(2*count);next.weight_.resize(2*count);if(next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedBeatPrediction::storage_bytes(std::size_t count,float period,float tightness,float alpha,std::size_t& output) noexcept {
    if(!prediction_geometry(count,period) || !std::isfinite(tightness) || tightness<=0 || !std::isfinite(alpha) || alpha<0 || alpha>1)return false;
    return dsp_kernels::prepared_storage::mul_bytes(count,6*sizeof(float),output);
}
std::size_t PreparedBeatPrediction::weighting(float period) noexcept {
    const auto width=std::size_t(std::round(2.f*period)-std::round(period*.5f))+1;
    for(std::size_t i=0;i<width;++i){
        const float value=-2.f*period+float(i),distance=tightness_*std::log(-value/period);
        weight_[i]=std::exp(-distance*distance*.5f);
    }
    return width;
}
float PreparedBeatPrediction::cumulative(std::span<const float> values,std::size_t start,std::size_t end,float onset,float alpha,std::span<const float> future) const noexcept {
    float maximum=0;
    for(std::size_t i=start;i<=end;++i){
        const float score=i<values.size()?values[i]:future[i-values.size()];
        maximum=std::max(maximum,score*weight_[i-start]);
    }
    return (1.f-alpha)*onset+alpha*maximum;
}
bool PreparedBeatPrediction::predict() noexcept {
    const auto history=score_.values();const auto count=history.size(),steps=std::size_t(period_);
    const auto start=count-std::size_t(std::round(2.f*period_)),end=count-std::size_t(std::round(.5f*period_));
    weighting(period_);
    for(std::size_t i=0;i<steps;++i)future_[i]=cumulative(history,start+i,end+i,0,1,future_);
    select_next_beat(steps);
    next_prediction_=next_beat_+std::ptrdiff_t(std::round(period_*.5f));return true;
}
void PreparedBeatPrediction::select_next_beat(std::size_t steps) noexcept {
    float maximum=0;
    for(std::size_t i=0;i<steps;++i){
        const float delta=float(i+1)-period_*.5f;
        const float weighted=future_[i]*std::exp(-delta*delta/(2.f*period_*.5f*period_*.5f));
        if(weighted>maximum){maximum=weighted;next_beat_=std::ptrdiff_t(i);}
    }
}
bool PreparedBeatPrediction::set_period(float period) noexcept {
    if(!prediction_geometry(score_.values().size(),period))return false;
    period_=period;return true;
}
bool PreparedBeatPrediction::reset(float period) noexcept {
    if(!set_period(period))return false;
    score_.clear();std::fill(future_.begin(),future_.end(),0.f);std::fill(weight_.begin(),weight_.end(),0.f);
    next_beat_=-1;next_prediction_=10;return true;
}
bool PreparedBeatPrediction::resize_history(std::size_t count,float period) {
    if(score_.values().empty() || !prediction_geometry(count,period))return false;
    ScalarHistory score;if(!score.prepare(count))return false;
    std::vector<float> future(2*count),weight(2*count);
    score_=std::move(score);future_=std::move(future);weight_=std::move(weight);period_=period;return true;
}
bool PreparedBeatPrediction::indicate_tempo(float period) noexcept {
    if(!std::isfinite(period) || period<1 || period>float(score_.values().size()))return false;
    std::size_t position=1;const auto interval=std::size_t(period);
    for(std::size_t i=score_.values().size();i-->0;){score_.set(i,position==1?150.f:10.f);if(++position>interval)position=1;}
    next_beat_=0;next_prediction_=std::ptrdiff_t(std::round(period*.5f));return true;
}
bool PreparedBeatPrediction::process(float onset,BeatPredictionObservation& output) noexcept {
    if(score_.values().empty() || !std::isfinite(onset))return false;
    --next_prediction_;--next_beat_;
    const auto count=score_.values().size();const auto start=count-std::size_t(std::round(2.f*period_)),end=count-std::size_t(std::round(period_*.5f));
    weighting(period_);const float value=cumulative(score_.values(),start,end,onset,alpha_);
    if(!std::isfinite(value))return false;
    score_.push(value);if(next_prediction_==0 && !predict())return false;
    output={next_beat_==0,next_beat_,next_prediction_,period_};return true;
}
}
