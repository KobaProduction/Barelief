// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_reference_ports/adapted_essentia.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <cmath>

namespace rhythm_reference_ports {
namespace {
AdaptiveOnsetSelectionConfig onset_rate_config(float rate) noexcept {
    AdaptiveOnsetSelectionConfig c;c.frame_rate=rate;
    const double frames=5.*rate/(44100./512.);
    c.delay=std::isfinite(frames) && frames>0 && frames<=65536?
        std::max(std::size_t{2},std::size_t(std::round(frames))):0;
    return c;
}
}
bool PreparedAdaptedOnsetRate::storage_bytes(std::size_t n,float rate,std::size_t& bytes) noexcept {
    const auto c=onset_rate_config(rate);
    return n && PreparedOnsetEvents::storage_bytes(2,n,c,bytes) &&
        dsp_kernels::prepared_storage::add_array(bytes,n,3*sizeof(float)+sizeof(std::uint8_t));
}
bool PreparedAdaptedOnsetRate::prepare(std::size_t n,float rate) {
    std::size_t bytes=0;PreparedAdaptedOnsetRate next;const auto c=onset_rate_config(rate);
    if(!storage_bytes(n,rate,bytes) || !next.events_.prepare(2,n,c))return false;
    next.hfc_.resize(n);next.complex_.resize(n);next.times_.resize(n);next.decisions_.resize(n);next.frame_rate_=rate;
    if(next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedAdaptedOnsetRate::read_feature(const void* context,std::size_t f,std::span<float> out) noexcept {
    const auto& s=*static_cast<const PreparedAdaptedOnsetRate*>(context);
    if(f>=2 || out.size()!=s.frames_)return false;
    const auto& values=f?s.complex_:s.hfc_;std::copy_n(values.begin(),out.size(),out.begin());return true;
}
bool PreparedAdaptedOnsetRate::process(dsp_kernels::FloatMatrixSource rows,std::size_t n,bool streaming,std::size_t samples,float fs) noexcept {
    ready_=false;count_=0;frames_=n;events_.reset();
    if(!n || n>hfc_.size() || !std::isfinite(fs) || fs<=0 || (!streaming && !samples))return false;
    if(!load(rows,n))return false;
    constexpr std::array<float,2> weights{1,1};
    if(!events_.process({this,read_feature},2,n,weights,std::span(decisions_).first(n)) || !events_.onset_times(times_,count_))return false;
    duration_=streaming?float(n)/frame_rate_:float(samples)/fs;rate_=float(count_)/duration_;
    ready_=std::isfinite(rate_) && std::isfinite(duration_);return ready_;
}
bool PreparedAdaptedOnsetRate::load(dsp_kernels::FloatMatrixSource rows,std::size_t n) noexcept {
    std::array<float,2> row{};
    for(std::size_t i=0;i<n;++i){if(!rows.read || !rows.read(rows.context,i,row))return false;hfc_[i]=row[0];complex_[i]=row[1];}
    return true;
}
std::size_t PreparedAdaptedOnsetRate::workspace_bytes() const noexcept {
    return events_.workspace_bytes()+(hfc_.capacity()+complex_.capacity()+times_.capacity())*sizeof(float)+decisions_.capacity();
}
bool PreparedAdaptedPulseTempo::storage_bytes(std::size_t n,float rate,float low,float high,std::size_t& bytes) noexcept {
    std::size_t part=0;
    return PreparedPulseCorrelation::storage_bytes(n,rate,low,high,bytes) &&
        PreparedLagTempoConsensus::storage_bytes(rate,{},part) && dsp_kernels::prepared_storage::add_bytes(bytes,part) &&
        dsp_kernels::prepared_storage::add_array(bytes,n,2*sizeof(float));
}
bool PreparedAdaptedPulseTempo::prepare(std::size_t n,std::size_t hop,float rate,float low,float high) {
    PreparedAdaptedPulseTempo next;std::size_t bytes=0;
    dsp_kernels::TemporalWindowConfig window;window.length=n;window.hop=hop;window.center=false;
    window.function=dsp_kernels::WindowFunction::Rectangular;window.tail=dsp_kernels::TemporalTail::CoverEnd;
    if(!hop || hop>n || !storage_bytes(n,rate,low,high,bytes) || !next.window_.prepare(window) ||
       !next.correlation_.prepare(n,rate,low,high) || !next.consensus_.prepare(percival_source_frame_rate))return false;
    next.lag_scale_=percival_source_frame_rate/rate;
    next.frame_.resize(n);if(next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedAdaptedPulseTempo::process(std::span<const float> onset) noexcept {
    result_={};consensus_.reset();
    if(!std::all_of(onset.begin(),onset.end(),[](float x){return std::isfinite(x);}))return false;
    const auto count=window_.frames(onset.size());
    for(std::size_t i=0;i<count;++i){
        float lag=-1;
        if(!window_.read(onset,i,frame_) || !correlation_.process(frame_,lag) || !std::isfinite(lag) || lag>float(INT32_MAX-128) ||
           (lag>=0 && lag*lag_scale_>float(INT32_MAX-128)) ||
           !consensus_.add(lag<0?-1:std::int32_t(std::round(lag*lag_scale_))))return false;
    }
    return consensus_.finish(result_);
}
std::size_t PreparedAdaptedPulseTempo::workspace_bytes() const noexcept {
    return correlation_.workspace_bytes()+consensus_.workspace_bytes()+window_.workspace_bytes()+frame_.capacity()*sizeof(float);
}
namespace {
CombPeriodPhaseConfig period_config(AdaptedLegacyConfig c) noexcept {
    return {c.period_window,c.hop_samples,c.sample_rate,c.minimum_bpm,c.maximum_bpm};
}
PeriodPhaseTickConfig tick_config(AdaptedLegacyConfig c) noexcept {
    return {c.evaluation_hop,c.hop_samples,c.sample_rate,float(c.period_window)};
}
LagTempoVoteConfig vote_config(AdaptedLegacyConfig c) noexcept {
    return {c.sample_rate,std::max(float(c.maximum_bpm),60.f*c.sample_rate/float(c.hop_samples)),c.hop_samples};
}
bool valid_legacy(std::size_t n,AdaptedLegacyConfig c) noexcept {
    return n && n<=65536 && (c.features==3 || c.features==8 || c.features==11) &&
        std::isfinite(c.sample_rate) && c.sample_rate>0 && c.hop_samples && c.period_window>=4 && c.evaluation_hop &&
        c.maximum_ticks && c.maximum_matches;
}
}
bool PreparedAdaptedLegacyRhythm::storage_bytes(std::size_t n,AdaptedLegacyConfig c,std::size_t& bytes) noexcept {
    using namespace dsp_kernels::prepared_storage;
    std::size_t b=0,part=0;
    if(!valid_legacy(n,c) || !PreparedFeaturePeriodTracker::storage_bytes(c.features,c.evaluation_hop,period_config(c),{},b) ||
       !PreparedPeriodPhaseTicks::storage_bytes(c.features,c.maximum_matches,c.maximum_ticks,tick_config(c),part) || !add_bytes(b,part) ||
       !PreparedLagObservationPool::storage_bytes(n,c.maximum_matches,c.maximum_matches,part) || !add_bytes(b,part))return false;
    if(!PreparedTickSequenceRefinement::storage_bytes(c.maximum_ticks,{c.sample_rate/float(c.hop_samples),.24f,.1f},part) || !add_bytes(b,part) ||
       !PreparedLagTempoVote::storage_bytes(c.maximum_matches,vote_config(c),part) || !add_bytes(b,part) ||
       !add_array(b,c.features+c.maximum_ticks,sizeof(float)) ||
       !PreparedFrameSilencePolicy::storage_bytes(1,{},part) || !add_bytes(b,part))return false;
    bytes=b;return true;
}
bool PreparedAdaptedLegacyRhythm::configure(std::size_t n,AdaptedLegacyConfig c) {
    config_=c;maximum_frames_=n;features_.resize(c.features);candidates_.resize(c.maximum_ticks);
    return periods_.prepare(c.features,c.evaluation_hop,period_config(c)) &&
        ticks_.prepare(c.features,c.maximum_matches,c.maximum_ticks,tick_config(c)) &&
        pool_.prepare(n,c.maximum_matches,c.maximum_matches) &&
        refinement_.prepare(c.maximum_ticks,{c.sample_rate/float(c.hop_samples),.24f,.1f}) &&
        vote_.prepare(c.maximum_matches,vote_config(c)) && silence_.prepare(1,{});
}
bool PreparedAdaptedLegacyRhythm::prepare(std::size_t n,AdaptedLegacyConfig c) {
    std::size_t bytes=0;PreparedAdaptedLegacyRhythm next;
    if(!storage_bytes(n,c,bytes) || !next.configure(n,c) || next.workspace_bytes()>bytes)return false;
    *this=std::move(next);return true;
}
bool PreparedAdaptedLegacyRhythm::track() noexcept {
    if(!periods_.push(features_) || !ticks_.process(periods_.periods(),periods_.phases()))return false;
    const auto values=ticks_.ticks();if(values.size()>candidates_.size()-count_)return false;
    std::copy(values.begin(),values.end(),candidates_.begin()+std::ptrdiff_t(count_));count_+=values.size();
    return pool_.push(ticks_.matching_periods());
}
bool PreparedAdaptedLegacyRhythm::process(dsp_kernels::FloatMatrixSource rows,std::span<const float> power,std::size_t n) noexcept {
    reset();
    if(!maximum_frames_ || n>maximum_frames_ || power.size()!=n || !rows.read)return false;
    for(std::size_t i=0;i<n;++i){
        if(!rows.read(rows.context,i,features_) || !silence_.observe_power(power[i]) || !track())return false;
    }
    return finish(n);
}
void PreparedAdaptedLegacyRhythm::reset() noexcept {
    ready_=false;count_=0;periods_.reset();ticks_.reset(true);pool_.reset();silence_.reset();
}
bool PreparedAdaptedLegacyRhythm::finish(std::size_t n) noexcept {
    if(!silence_.finish())return false;
    const auto bounds=silence_.bounds();
    if(!refinement_.process(std::span(candidates_).first(count_),n,float(bounds.start),float(bounds.stop)) ||
       !vote_.process(pool_.source(),pool_.flattened_size()))return false;
    ready_=true;return true;
}
std::size_t PreparedAdaptedLegacyRhythm::workspace_bytes() const noexcept {
    return periods_.workspace_bytes()+ticks_.workspace_bytes()+pool_.workspace_bytes()+refinement_.workspace_bytes()+
        vote_.workspace_bytes()+silence_.workspace_bytes()+(features_.capacity()+candidates_.capacity())*sizeof(float);
}
}
