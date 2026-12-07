#include <dsp_kernels/onset_fusion.h>
#include <algorithm>
#include <cmath>

namespace dsp_kernels {
namespace {
bool valid_observation(const OnsetObservation& value,double observed,std::optional<double> ready) noexcept {
    if(value.pending_t_obs && (!std::isfinite(*value.pending_t_obs) || *value.pending_t_obs<0 || *value.pending_t_obs>observed))return false;
    if(!value.peak)return true;
    const auto& peak=*value.peak;
    if(peak.t_support && (!std::isfinite(*peak.t_support) || *peak.t_support<peak.t_obs || *peak.t_support>observed))return false;
    if(peak.t_ready && peak.t_support && *peak.t_ready<*peak.t_support)return false;
    return std::isfinite(peak.t_obs) && peak.t_obs>=0 && peak.t_obs<=observed
        && (!peak.t_ready || (std::isfinite(*peak.t_ready) && *peak.t_ready>=peak.t_obs && (!ready || *peak.t_ready<=*ready)))
        && std::isfinite(peak.strength) && peak.strength>=0 && peak.strength<=1
        && std::isfinite(peak.positive_mass) && peak.positive_mass>=0;
}
double observed_watermark(std::span<const OnsetObservation> values,double observed) noexcept {
    for(const auto& value:values)if(value.pending_t_obs)observed=std::min(observed,*value.pending_t_obs);
    return observed;
}

auto incoming_peak_count(std::span<const OnsetObservation> values) noexcept {
    return std::count_if(values.begin(),values.end(),[](const auto& value){return value.peak.has_value();});
}
}
bool PreparedOnsetFusion::prepare(unsigned channels,double window) noexcept {
    if(!channels || channels>max_onset_channels || !std::isfinite(window) || window<0 || window>1)return false;
    channels_=channels;window_s_=channels==1?0:window;reset();return true;
}
void PreparedOnsetFusion::reset() noexcept {
    pending_count_=0;output_count_=0;dropped_=0;watermark_=0;last_time_.reset();last_peaks_.fill({});
    std::fill(lineage_.begin(),lineage_.end(),rhythm::Lineage{});
}
bool PreparedOnsetFusion::valid(std::span<const OnsetObservation> values,double observed,std::optional<double> ready) const noexcept {
    if(!channels_ || values.size()!=channels_ || !std::isfinite(observed) || observed<0)return false;
    if(ready && (!std::isfinite(*ready) || *ready<observed))return false;
    if(last_time_ && observed<=*last_time_)return false;
    for(unsigned i=0;i<channels_;++i)if(!valid_channel(values[i],i,observed,ready))return false;
    return true;
}
bool PreparedOnsetFusion::valid_channel(const OnsetObservation& value,unsigned channel,double observed,std::optional<double> ready) const noexcept {
    if(!valid_observation(value,observed,ready))return false;
    if(value.pending_t_obs && *value.pending_t_obs<watermark_)return false;
    if(!value.peak)return true;
    if(value.peak->t_obs<watermark_)return false;
    return !last_peaks_[channel] || value.peak->t_obs>*last_peaks_[channel];
}
void PreparedOnsetFusion::append(std::span<const OnsetObservation> values) noexcept {
    for(unsigned i=0;i<channels_;++i)if(values[i].peak){
        if(temporal_){
            lineage_[pending_count_]=temporal_->mint(temporal_->onset_values[i*70+67]);
            lineage_[512+i]=lineage_[pending_count_];
        }
        pending_[pending_count_++]={*values[i].peak,std::uint16_t(1U<<i)};
        last_peaks_[i]=values[i].peak->t_obs;
    }
    sort_pending();
}
void PreparedOnsetFusion::sort_pending() noexcept {
    const auto before=[](const auto& a,const auto& b){return a.peak.t_obs<b.peak.t_obs ||
        (a.peak.t_obs==b.peak.t_obs && a.channels<b.channels);};
    for(std::size_t i=1;i<pending_count_;++i){
        auto index=i;
        while(index && before(pending_[index],pending_[index-1])){
            std::swap(pending_[index],pending_[index-1]);
            if(temporal_)std::swap(lineage_[index],lineage_[index-1]);
            --index;
        }
    }
}
rhythm::Lineage PreparedOnsetFusion::group_lineage(std::size_t count) const noexcept {
    auto result=lineage_[520];
    for(std::size_t i=0;i<std::min(count+1,pending_count_);++i)result=rhythm::detail::join_lineage(result,lineage_[i]);
    return result;
}
std::optional<double> PreparedOnsetFusion::group_support(std::size_t count,double observed) const noexcept {
    for(std::size_t i=0;i<count;++i){
        if(!pending_[i].peak.t_support)return {};
        observed=std::max(observed,*pending_[i].peak.t_support);
    }
    return observed;
}
std::size_t PreparedOnsetFusion::group(ConsolidatedOnset& value) const noexcept {
    value=pending_[0];std::size_t count=1;
    while(count<pending_count_){
        const auto& next=pending_[count];
        if(next.peak.t_obs-value.peak.t_obs>window_s_ || (next.channels&value.channels))break;
        value.channels|=next.channels;
        value.peak.strength=std::max(value.peak.strength,next.peak.strength);
        value.peak.positive_mass=std::max(value.peak.positive_mass,next.peak.positive_mass);++count;
    }
    return count;
}
void PreparedOnsetFusion::drain(double watermark,double observed,std::optional<double> ready) noexcept {
    while(pending_count_ && pending_[0].peak.t_obs+window_s_<watermark){
        ConsolidatedOnset value;const auto count=group(value);value.peak.t_ready=ready;
        value.peak.t_support=group_support(count,observed);
        if(temporal_){
            lineage_[256+output_count_]=temporal_->mint(group_lineage(count));
            const auto& proof=lineage_[256+output_count_];
            value.peak.t_support=(proof.flags&std::uint16_t(rhythm::LineageFlag::SupportNominal))?
                std::optional{proof.support_nominal}:std::nullopt;
            std::move(lineage_.begin()+std::ptrdiff_t(count),lineage_.begin()+std::ptrdiff_t(pending_count_),lineage_.begin());
        }
        output_[output_count_++]=value;
        std::move(pending_.begin()+std::ptrdiff_t(count),pending_.begin()+std::ptrdiff_t(pending_count_),pending_.begin());
        pending_count_-=count;
    }
}

void PreparedOnsetFusion::publish_watermark_lineage() noexcept {
    if(!temporal_)return;
    auto proof=temporal_->current;
    for(unsigned i=0;i<channels_;++i)proof=rhythm::detail::join_lineage(proof,temporal_->onset_values[i*70+67]);
    lineage_[520]=temporal_->mint(proof);lineage_[521]=temporal_->mint(temporal_->current);
}
bool PreparedOnsetFusion::process(std::span<const OnsetObservation> values,double observed,std::optional<double> ready) noexcept {
    if(!valid(values,observed,ready))return false;
    output_count_=0;dropped_=0;last_time_=observed;
    const auto incoming=incoming_peak_count(values);
    if(pending_count_+std::size_t(incoming)>max_pending_onsets){
        dropped_=unsigned(pending_count_)+unsigned(incoming);pending_count_=0;return true;
    }
    append(values);const double watermark=observed_watermark(values,observed);
    publish_watermark_lineage();
    drain(watermark,observed,ready);watermark_=watermark;return true;
}
}
