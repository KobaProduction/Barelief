#include "state.h"

namespace dsp_kernels::rhythm::detail {
void clear_output(Output& output) noexcept {
    std::destroy_at(&output);std::construct_at(&output);
}
double rounded(double value,unsigned digits) noexcept {
    const double factor=std::pow(10.,double(digits));
    // Round half to even independently of the process floating-point mode.
    const double scaled=value*factor,lo=std::floor(scaled),fraction=scaled-lo;
    const double up=fraction>.5 || (fraction==.5 && std::fmod(lo,2.)!=0);
    return (lo+up)/factor;
}
float rounded(float value,unsigned digits) noexcept {
    const float factor=std::pow(10.f,float(digits));
    const float scaled=value*factor,lo=std::floor(scaled),fraction=scaled-lo;
    const float up=float(fraction>.5f || (fraction==.5f && std::fmod(lo,2.f)!=0));
    return (lo+up)/factor;
}
double modulo(double value,double period) noexcept {
    const double result=std::fmod(value,period);
    return result<0?result+period:result;
}
bool strong(Kind kind) noexcept {return kind==Kind::Bass || kind==Kind::Snare || kind==Kind::Clap;}
bool octave(float a,float b) noexcept {
    const auto [low,high]=std::minmax(a,b);
    return low>0 && std::abs(high/(2.f*low)-1.f)<=.015f;
}
bool equivalent(double a,double b,unsigned fps) noexcept {
    if(a<=0 || b<=0 || fps==0)return false;
    const double difference=std::abs(a-b);
    return difference<=.5/fps && difference/std::min(a,b)<=.02;
}
namespace {
int compare_product(double value,double factor,double boundary) noexcept {
    const double product=value*factor;
    if(product<boundary)return -1;
    if(product>boundary)return 1;
    const double residual=std::fma(value,factor,-boundary);
    return (residual>0)-(residual<0);
}
bool equivalent_mixed(double seconds,double half_frames,double rate) noexcept {
    // At a rounded equality, the fused residual distinguishes a true endpoint
    // from a distinct IOI on the outside of either exact bound.
    return compare_product(seconds,rate,half_frames-1)>=0 &&
        compare_product(seconds,rate,half_frames+1)<=0 &&
        compare_product(seconds,51*rate,50*half_frames)>=0 &&
        compare_product(seconds,50*rate,51*half_frames)<=0;
}
}
bool equivalent(PeriodProposal a,PeriodProposal b,unsigned fps) noexcept {
    if(!a.acf_based() && !b.acf_based())return equivalent(a.canonical(),b.canonical(),fps);
    if(!a.acf_based())std::swap(a,b);
    const double rate=2.*fps;
    const auto first=std::lround(a.seconds()*rate);
    if(!b.acf_based())return equivalent_mixed(b.seconds(),double(first),rate);
    const auto second=std::lround(b.seconds()*rate);
    const auto difference=std::abs(first-second);
    return difference<=1 && 50*difference<=std::min(first,second);
}
bool Engine::equivalent_candidates(std::size_t a,std::size_t b) const noexcept {
    return equivalent(families.values[candidate_families[a]].period,
        families.values[candidate_families[b]].period,cfg.feature_rate_fps);
}
namespace {
void add_reduced_phase(double delta,double period,float& real,float& imaginary) noexcept {
    // Each half-turn flips the sign. Evaluate only the signed residual angle.
    int half_turn=0;
    const double residual=std::remquo(delta,period/2,&half_turn);
    const float sign=half_turn%2?-1.f:1.f;
    if(residual==0){real+=sign;return;}
    const float angle=float(2*std::numbers::pi*(residual/period));
    real+=sign*std::cos(angle);imaginary+=sign*std::sin(angle);
}
template<bool reduce,class Times> std::array<float,2> phase_sums(const Times& times,std::size_t count,double period) noexcept {
    float real=0,imaginary=0;
    for(std::size_t i=0;i<count;++i){
        const double delta=times[i]-times[0];
        if constexpr(reduce)add_reduced_phase(delta,period,real,imaginary);
        else{
            const float turns=float(std::abs(delta/period)>1e12?modulo(delta,period)/period:delta/period);
            const float angle=2.f*std::numbers::pi_v<float>*turns;
            real+=std::cos(angle);imaginary+=std::sin(angle);
        }
    }
    return {real,imaginary};
}
template<bool reduce,class Times> Phase fit(const Times& times,std::size_t count,double period) noexcept {
    if(count<2 || period<=0)return {};
    const auto [real,imaginary]=phase_sums<reduce>(times,count,period);
    const float coherence=std::hypot(real,imaginary)/float(count);
    if constexpr(reduce){
        if(!std::isfinite(coherence))return {};
    }
    if(coherence<1e-12f)return {};
    return {modulo(times[0]+double(std::atan2(imaginary,real))*period/(2*std::numbers::pi),period),std::min(1.f,coherence)};
}
bool unit(double value) noexcept {return std::isfinite(value) && value>=0 && value<=1;}
bool positive(double value) noexcept {return std::isfinite(value) && value>0;}
bool valid_thresholds(const Config& c) noexcept {
    return unit(c.score_threshold) && unit(c.score_margin) && unit(c.phase_threshold)
        && positive(c.max_age_s) && positive(c.max_event_age_s)
        && positive(c.onset_threshold) && c.onset_threshold<1 && c.onset_min_positive_u8>0
        && positive(c.onset_refractory_s) && positive(c.octave_accent_min) && c.octave_accent_min<=1
        && positive(c.octave_accent_margin) && c.octave_accent_margin<=1;
}
bool valid_accents(const Config& c) noexcept {
    return positive(c.accent_phase_tolerance) && c.accent_phase_tolerance<.25
        && unit(c.accent_min_strength) && unit(c.subdivision_min_strength) && positive(c.accent_horizon_s)
        && c.change_min_intervals>=2 && c.change_min_intervals<=23
        && positive(c.change_stability_relative) && c.change_stability_relative<c.change_separation_relative
        && c.change_separation_relative<.5 && positive(c.change_hold_s) && unit(c.change_min_strong_strength)
        && positive(c.phase_innovation_tolerance_fraction) && c.phase_innovation_tolerance_fraction<.25
        && positive(c.relock_primary_period_tolerance) && c.relock_primary_period_tolerance<.1;
}
bool valid_geometry(const Config& c) noexcept {
    return (c.feature_rate_fps==30 || c.feature_rate_fps==45 || c.feature_rate_fps==60)
        && (c.feature_count==64 || c.feature_count==96)
        && c.acf_min_frames>=12 && c.acf_window>=c.acf_min_frames && c.acf_window<=512
        && positive(c.min_bpm) && positive(c.max_bpm) && c.min_bpm<c.max_bpm
        && c.max_bpm/c.min_bpm<=10 && c.min_bpm>=1 && c.max_bpm<=3600
        && c.refinement_gap_frames>=1 && c.min_events>=2 && c.min_events<=96
        && c.max_provenance_groups>=1 && c.max_provenance_groups<=8
        && positive(c.min_ioi_s) && positive(c.max_ioi_s) && c.min_ioi_s<c.max_ioi_s;
}
bool valid_accent(const Accent& event,double now) noexcept {
    return std::isfinite(event.t_obs) && event.t_obs>=0 && event.t_obs<=now
        && (!event.t_support || (std::isfinite(*event.t_support) && *event.t_support>=event.t_obs && *event.t_support<=now))
        && unit(event.strength) && unsigned(event.kind)<=unsigned(Kind::Unknown);
}
bool valid_features(const Frame& frame) noexcept {
    if(feature_count(frame)!=64 && feature_count(frame)!=96)return false;
    const auto* values=std::get_if<1>(&frame.features);
    return !values || std::all_of(values->begin(),values->end(),[](float value){return std::isfinite(value) && value>=0;});
}
}
Phase phase_fit(std::span<const double> times,double period) noexcept {return fit<false>(times,times.size(),period);}
Phase phase_fit(const Ring<double,96>& times,double period) noexcept {return fit<false>(times,times.count,period);}
Phase hierarchy_phase_fit(std::span<const double> times,double period) noexcept {return fit<true>(times,times.size(),period);}
float ioi_support(const Ring<double,96>& times,double period) noexcept {
    if(times.count<3 || period<=0)return 0;
    float total=0;
    for(std::size_t i=1;i<times.count;++i){
        const double delta=times[i]-times[i-1],nearest=std::max(1.,rounded(delta/period,0));
        total+=std::max(0.f,1.f-float(std::abs(delta-nearest*period)/(.18*period)));
    }
    return total/float(times.count-1);
}
Estimate estimate(Status status,std::optional<float> score,std::optional<double> observed,
                  const Frame& frame,Reason reason) noexcept {
    Estimate result;result.status=status;result.score=score;result.t_obs=observed;
    result.t_pub=frame.t_pub;result.reason=reason;
    if(observed){result.t_ready=frame.t_ready;if(frame.t_pub)result.age_s=std::max(0.,*frame.t_pub-*observed);}
    return result;
}
namespace {
bool valid_adaptive_refinement(const Config& c,TempoRefinementMode mode) noexcept {
    if(!c.adaptive_refinement)return true;
    const auto& policy=*c.adaptive_refinement;
    const auto period=policy.maximum_period_frames;
    return mode==TempoRefinementMode::RefineWhenNeeded && c.refinement_period_frames==1 && policy.stable_frames>=1 &&
        (period==1 || period==2 || period==4 || period==8);
}
}
bool valid_config(const Config& c,TempoRefinementMode mode) noexcept {
    return unsigned(mode)<=unsigned(TempoRefinementMode::RefineWhenNeeded) && c.refinement_period_frames>=1
        && (c.refinement_period_frames==1 || mode==TempoRefinementMode::RefineWhenNeeded)
        && valid_adaptive_refinement(c,mode)
        && (!c.postdurational_accents || (c.onset_channel_count==0 && c.feature_hop_samples))
        && valid_geometry(c) && valid_thresholds(c) && valid_accents(c)
        && std::isfinite(c.onset_merge_s) && c.onset_merge_s>=0 && c.onset_merge_s<=1;
}
std::size_t feature_count(const Frame& frame) noexcept {
    return std::visit([](auto values){return values.size();},frame.features);
}
float feature_value(const Frame& frame,std::size_t index) noexcept {
    if(const auto* bytes=std::get_if<0>(&frame.features))return float((*bytes)[index])/255.f;
    return std::min(1.f,std::get<1>(frame.features)[index]);
}
bool valid_frame(const Frame& f) noexcept {
    if(!positive(f.sample_rate_hz) || !std::isfinite(f.t_obs) || f.t_obs<0)return false;
    if(f.t_ready && (!std::isfinite(*f.t_ready) || *f.t_ready<f.t_obs))return false;
    if(f.t_pub && (!f.t_ready || !std::isfinite(*f.t_pub) || *f.t_pub<*f.t_ready))return false;
    if(!valid_features(f))return false;
    if(!f.accents)return true;
    if(f.accents->size()>256)return false;
    return std::all_of(f.accents->begin(),f.accents->end(),[&](const Accent& a){return valid_accent(a,f.t_obs);});
}
}
namespace dsp_kernels::rhythm {
std::optional<std::uint64_t> median_beat_interval_samples(std::array<std::uint64_t,4> anchors) noexcept {
    std::array<std::uint64_t,3> intervals{};
    for(std::size_t i=0;i<intervals.size();++i){
        if(anchors[i+1]<=anchors[i])return {};
        intervals[i]=anchors[i+1]-anchors[i];
    }
    std::sort(intervals.begin(),intervals.end());
    return intervals[1];
}
std::optional<double> normalized_grid_phase(double publication,double phase,double period) noexcept {
    if(!std::isfinite(publication) || !std::isfinite(phase) || !std::isfinite(period) || period<=0)return {};
    const auto value=detail::modulo(publication-phase,period)/period;
    return std::isfinite(value)?std::optional{value}:std::nullopt;
}
}
