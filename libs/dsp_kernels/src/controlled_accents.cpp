#include <dsp_kernels/controlled_accents.h>
#include <algorithm>
#include <limits>
#include <tuple>

namespace dsp_kernels {
namespace {
static_assert(max_pending_onsets<=std::tuple_size_v<decltype(rhythm::Output::events)>);
bool valid_kind(rhythm::Kind kind) noexcept {
    using enum rhythm::Kind;
    return kind==Bass || kind==Snare || kind==Clap || kind==Hat || kind==Unknown;
}
bool valid_route(const ControlledAccentRoute& route,unsigned features) noexcept {
    if(!route.band.count || route.band.first>=features || route.band.count>features-route.band.first)return false;
    if(!valid_kind(route.kind))return false;
    return route.kind==rhythm::Kind::Unknown || (route.provenance && route.group);
}
bool shared_group(const ControlledAccentConfig& config) noexcept {
    return config.route_count==2 && config.routes[0].group==config.routes[1].group;
}
bool valid_route_combination(const ControlledAccentConfig& config) noexcept {
    if(config.route_count<2)return true;
    if(shared_group(config))return config.routes[0].kind==config.routes[1].kind;
    return config.routes[0].band!=config.routes[1].band;
}
bool valid(const ControlledAccentConfig& config) noexcept {
    if(!config.feature_count || config.feature_count>max_onset_features)return false;
    if(config.model==ControlledAccentSourceModel::Disabled)return config.route_count==0;
    if(config.model!=ControlledAccentSourceModel::ControlledSignaturesV1 ||
       !config.route_count || config.route_count>max_controlled_accent_routes)return false;
    for(unsigned i=0;i<config.route_count;++i)if(!valid_route(config.routes[i],config.feature_count))return false;
    return valid_route_combination(config);
}
OnsetConfig onset_config(const ControlledAccentConfig& config) noexcept {
    OnsetConfig result;result.feature_count=config.feature_count;result.channel_count=config.route_count;
    for(unsigned i=0;i<config.route_count;++i)result.channels[i]=config.routes[i].band;
    return result;
}
std::uint32_t canonical_provenance(const ControlledAccentConfig& config,std::uint16_t mask) noexcept {
    auto result=std::numeric_limits<std::uint32_t>::max();
    for(unsigned i=0;i<config.route_count;++i)if(mask&(1U<<i))result=std::min(result,config.routes[i].provenance);
    return result;
}
}
bool PreparedControlledAccents::prepare(const ControlledAccentConfig& config) noexcept {
    if(!valid(config))return false;
    PreparedOnsets onsets;PreparedOnsetFusion fusion;
    if(!onsets.prepare(onset_config(config)))return false;
    if(shared_group(config) && !fusion.prepare(config.route_count))return false;
    config_=config;onsets_=onsets;fusion_=fusion;count_=0;
    contributing_.fill(0);prepared_=true;needs_reset_=false;return true;
}
void PreparedControlledAccents::reset() noexcept {
    onsets_.reset();fusion_.reset();count_=0;contributing_.fill(0);needs_reset_=false;
}
bool PreparedControlledAccents::process(std::span<const float> values,double observed) noexcept {
    return process_features(values,observed);
}
bool PreparedControlledAccents::process(std::span<const std::uint8_t> values,double observed) noexcept {
    return process_features(values,observed);
}
bool PreparedControlledAccents::process_features(rhythm::Features values,double observed) noexcept {
    if(!prepared_ || needs_reset_ || config_.model==ControlledAccentSourceModel::Disabled)return false;
    const bool accepted=std::visit([&](auto input){return onsets_.process(input,observed,std::nullopt);},values);
    if(!accepted)return false;
    return shared_group(config_)?publish_fused(observed):publish_direct();
}
bool PreparedControlledAccents::append_peak(const OnsetPeak& peak,std::uint16_t mask,unsigned route) noexcept {
    const auto allowed=std::uint16_t((1U<<config_.route_count)-1U);
    if(!mask || (mask&~allowed) || route>=config_.route_count || count_>=output_.size())return false;
    const auto& source=config_.routes[route];
    output_[count_]={peak.t_obs,peak.strength,source.kind,canonical_provenance(config_,mask),source.group,peak.t_support};
    contributing_[count_++]=mask;return true;
}
bool PreparedControlledAccents::publish_direct() noexcept {
    count_=0;const auto observations=onsets_.output();
    for(unsigned i=0;i<config_.route_count;++i){
        if(!observations[i].peak)continue;
        if(!append_peak(*observations[i].peak,std::uint16_t(1U<<i),i))return refuse_fusion();
    }
    return true;
}
bool PreparedControlledAccents::publish_fused(double observed) noexcept {
    if(!fusion_.process(onsets_.output(),observed,std::nullopt) || fusion_.dropped())return refuse_fusion();
    count_=0;
    for(const auto& event:fusion_.output())if(!append_peak(event.peak,event.channels,0))return refuse_fusion();
    return true;
}
bool PreparedControlledAccents::refuse_fusion() noexcept {
    count_=0;contributing_.fill(0);needs_reset_=true;return false;
}
std::span<const rhythm::Accent> PreparedControlledAccents::output() const noexcept {return {output_.data(),count_};}
std::span<const std::uint16_t> PreparedControlledAccents::contributing_routes() const noexcept {return {contributing_.data(),count_};}
bool PreparedControlledAccents::copy_state_from(const PreparedControlledAccents& source) noexcept {
    if(!prepared_ || !source.prepared_ || config_!=source.config_)return false;
    onsets_=source.onsets_;fusion_=source.fusion_;output_=source.output_;contributing_=source.contributing_;
    count_=source.count_;needs_reset_=source.needs_reset_;return true;
}
std::size_t PreparedControlledAccents::workspace_bytes() noexcept {return sizeof(PreparedControlledAccents);}
}
