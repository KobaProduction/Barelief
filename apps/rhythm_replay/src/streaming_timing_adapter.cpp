#include "streaming_timing_adapter.h"
#include <desktop/pcm_release.h>
#include <domain/graph/processing_model.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <algorithm>
#include <chrono>
#include <limits>
#include <thread>

namespace rhythm_replay::detail {
namespace r=dsp_kernels::rhythm;
std::optional<signal_contracts::ClockContract> streaming_feature_clock(const domain::ConfiguredProcessingNode& node) noexcept {
    const auto inputs=domain::data_inputs(node);
    const auto features=std::ranges::find(inputs,domain::PortId{0},&domain::ProcessingPort::id);
    if(features==inputs.end() || features->direction!=domain::PortDirection::Input)return {};
    const auto contract=features->contract.view();
    const auto* numeric=std::get_if<signal_contracts::NumericContract>(&contract);
    return numeric?std::optional{numeric->clock}:std::nullopt;
}
namespace {
bool known(const r::ClockReading& reading) noexcept {return reading.flags==7 && !reading.reason;}
r::TimingPolicy replay_policy(r::ClockReading origin,std::uint64_t source_epoch) noexcept {
    r::TimingPolicy policy;
    policy.mapping={1,origin.observed_provider_epoch,1,source_epoch,1,origin.ns,origin.ns,UINT64_MAX,0,0,1,0,0,0,r::complete_mapping_flags};
    // No implicit freshness policy for retained estimators/latches. Their
    // leases and consumer visibility remain Unknown in this bridge profile.
    policy.source_boundary=r::SourceDataBoundary::SourceOfferEntryReceipt;
    return policy;
}

bool compatible_port(const dataflow_runtime::StreamingRhythmTimingPort& port,const signal_contracts::ClockContract& clock,
    const std::optional<std::uint64_t>& bound_epoch,std::uint64_t source_epoch) {
    return port.source_clock_domain==clock.domain && port.source_tick_seconds==clock.tick_seconds &&
        port.source_sample_rate==clock.sample_rate && bound_epoch==source_epoch;
}
void apply_owner_timing(r::TimingPolicy& policy,const StreamingOwnerTiming& authority) noexcept {
    policy.leases=authority.leases;
    policy.required_lead_s=authority.required_lead_s;
    policy.visibility_lag_bound_s=authority.visibility_lag_bound_s;
    policy.visibility_boundary=r::PublicationBoundary::OwnerCohortLinearization;
}
std::optional<r::TimingPolicy> prepared_policy(r::ClockReading origin,std::uint64_t source_epoch,
    const std::optional<r::ClockMappingRecord>& mapping,const std::optional<StreamingOwnerTiming>& authority) noexcept {
    if(mapping && authority)return {};
    auto policy=replay_policy(origin,source_epoch);
    if(mapping)policy.mapping=*mapping;
    if(authority)apply_owner_timing(policy,*authority);
    if(authority && !r::valid_timing_policy(policy))return {};
    return policy;
}
void populate_port(dataflow_runtime::StreamingRhythmTimingPort& result,const r::TimingPolicy& policy,
    const r::ClockSource& provider,const signal_contracts::ClockContract& clock,std::uint64_t generation) {
    result.timing={policy,provider};
    result.source_clock_domain=clock.domain;result.source_tick_seconds=clock.tick_seconds;result.source_sample_rate=clock.sample_rate;
    result.kernel_profile=2;result.prepared_context_generation=generation;
}
void dependency_flags(r::DependencyTiming& result,const r::ClockMappingRecord& mapping,std::uint32_t offer_flags,
    std::uint64_t origin_epoch) noexcept {
    constexpr auto offer=std::uint32_t(r::DependencyFlag::SourceOffer);
    if(offer_flags==7 && !result.reason)result.flags|=offer;
    if(mapping.flags&std::uint32_t(r::MappingFlag::Reference)){
        result.mapping_ref=mapping.mapping_ref;result.flags|=std::uint32_t(r::DependencyFlag::Mapping);
    }
    if((result.flags&offer) && (mapping.flags&std::uint32_t(r::MappingFlag::ProviderEpoch)) && mapping.provider_epoch==origin_epoch)
        result.flags|=std::uint32_t(r::DependencyFlag::ClockVerified);
}
r::ClockReading validate_offer(r::ClockReading reading,std::uint64_t origin_epoch,
    std::optional<std::uint64_t>& last_offer,r::StreamingReason& failure) noexcept {
    if((reading.flags&2) && !(reading.flags&~7U) && reading.observed_provider_epoch!=origin_epoch)
        failure=r::StreamingReason::IncompatibleClockEpoch;
    if(known(reading) && last_offer && reading.ns<*last_offer)failure=r::StreamingReason::CounterOrder;
    if(known(reading))last_offer=reading.ns;
    if(failure!=r::StreamingReason::None){reading.flags=0;reading.reason=std::uint32_t(failure);}
    return reading;
}
std::optional<signal_contracts::TimeBounds> covered_prefix_bounds(const signal_contracts::WindowContentTiming& content,
    const r::ClockMappingRecord& mapping,std::uint32_t target_rate,std::uint64_t source_end) noexcept {
    using namespace signal_contracts;
    const auto prefix=unsigned_ratio_seconds(source_end,streaming_rhythm_profile::source_rate_hz);
    const auto offset=signed_ratio_seconds(mapping.source_origin_sample,target_rate);
    const auto origin=point_time_bounds(mapping.source_origin_s);
    if(!content.available() || !content.bounds_known || !prefix || !offset || !origin)return std::nullopt;
    const auto relative=subtract_time_bounds(prefix->bounds,offset->bounds);if(!relative)return std::nullopt;
    const auto anchored=add_time_bounds(*origin,*relative);if(!anchored)return std::nullopt;
    return widen_time_bounds(*anchored,mapping.coordinate_error_s);
}
}
r::ClockReading StreamingTimingAdapter::sample(const void*) noexcept {
    static_assert(std::chrono::steady_clock::is_steady);
    const auto value=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if(value<0)return {0,1,2,std::uint32_t(r::StreamingReason::ClockUnavailable)};
    // Epoch1 names this process-local steady implementation lifetime; the
    // mapping copies the observed epoch rather than inventing it on receipt.
    return {std::uint64_t(value),1,7,0};
}
 r::ClockReading StreamingTimingAdapter::reading() const noexcept {
    return clock_.sample_clock?clock_.sample_clock(clock_.user):r::ClockReading{};
}
std::shared_ptr<StreamingTimingAdapter> StreamingTimingAdapter::prepare(std::size_t capacity,std::uint64_t generation,const StreamingClockFixture* fixture) {
    auto result=std::make_shared<StreamingTimingAdapter>();
    result->clock_=fixture?fixture->clock:r::ClockSource{sample,nullptr,{}};
    if(result->clock_.user && !result->clock_.owner)return {};
    if(fixture)result->mapping_=fixture->mapping;
    result->origin_=result->reading();
    if(!known(result->origin_) || result->ledger_.prepare(capacity,generation)!=StreamingIngressStatus::Ok)return {};
    return result;
}
std::shared_ptr<const dataflow_runtime::StreamingRhythmTimingPort> StreamingTimingAdapter::port(const signal_contracts::ClockContract& clock,
    std::uint64_t source_epoch,const std::optional<StreamingOwnerTiming>& authority) {
    const auto policy=prepared_policy(origin_,source_epoch,mapping_,authority);
    if(!policy)return {};
    if(const auto existing=port_.lock())
        return compatible_port(*existing,clock,bound_source_epoch_,source_epoch) && r::same_timing_policy(existing->timing.policy,*policy)?existing:nullptr;
    if(bound_policy_)return {};
    auto result=std::make_shared<dataflow_runtime::StreamingRhythmTimingPort>();
    bound_policy_=*policy;target_rate_=clock.sample_rate;bound_source_epoch_=source_epoch;
    populate_port(*result,*policy,clock_,clock,ledger_.context_generation());
    bind_port_owner(*result);
    port_=result;return result;
}
void StreamingTimingAdapter::bind_port_owner(dataflow_runtime::StreamingRhythmTimingPort& result) {
    result.resolve_dependency=dependency;result.user=this;result.owner=shared_from_this();
    result.reserved_bytes=sizeof(StreamingTimingAdapter)+ledger_.reserved_bytes()+sizeof(dataflow_runtime::StreamingRhythmTimingPort)+result.source_clock_domain.capacity();
}
std::optional<std::uint64_t> StreamingTimingAdapter::deadline(std::uint64_t end,std::uint32_t rate) const noexcept {
    return desktop::pcm_clock_nanoseconds(origin_.ns,end,rate,desktop::PcmTimeBound::Upper);
}
r::ClockReading StreamingTimingAdapter::offer_entry(std::uint64_t end,std::uint32_t rate,bool paced,StreamingReleaseService service) noexcept {
    if(!rate || (paced && rate!=signal_contracts::streaming_rhythm_profile::source_rate_hz))
        return {0,origin_.observed_provider_epoch,2,std::uint32_t(r::StreamingReason::InvalidBounds)};
    const auto due=deadline(end,rate);
    if(paced && !due)return {0,origin_.observed_provider_epoch,2,std::uint32_t(r::StreamingReason::InvalidBounds)};
    auto reading=this->reading();
    while(paced && known(reading) && reading.observed_provider_epoch==origin_.observed_provider_epoch && reading.ns<*due){
        const auto remaining=std::chrono::nanoseconds(std::min(*due-reading.ns,UINT64_C(1000000000)));
        const auto wake=std::chrono::steady_clock::now()+remaining;
        if(service.run && !service.run(service.user,wake))return {};
        std::this_thread::sleep_until(wake);reading=this->reading();
    }
    return validate_offer(reading,origin_.observed_provider_epoch,last_offer_,offer_failure_);
}
StreamingIngressStatus StreamingTimingAdapter::accepted(std::uint64_t ticket,const signal_contracts::FrameStamp& frame,r::ClockReading offer) noexcept {
    return ledger_.accept(ledger_.context_generation(),ticket,frame.sample_begin,frame.sample_count,offer.ns,offer.flags,offer.reason);
}
StreamingIngressStatus StreamingTimingAdapter::terminal(std::uint64_t ticket) noexcept {return ledger_.terminal(ledger_.context_generation(),ticket);}
bool StreamingTimingAdapter::window_covered(const signal_contracts::FrameStamp& stamp,std::uint64_t source_end) const noexcept {
    using namespace signal_contracts;
    if(!bound_policy_ || !target_rate_)return false;
    const auto& mapping=bound_policy_->mapping;if((mapping.flags&(64U|2048U|4096U))!=(64U|2048U|4096U))return false;
    const auto content=window_content_time(stamp,target_rate_,bound_policy_->window,
        {mapping.source_origin_sample,mapping.source_origin_s,mapping.coordinate_error_s});
    const auto bounded=covered_prefix_bounds(content,mapping,target_rate_,source_end);
    return bounded && content.end_bounds.upper<=bounded->lower;
}
bool StreamingTimingAdapter::dependency(const void* raw,std::uint64_t context,std::uint64_t ticket,const signal_contracts::FrameStamp& stamp,r::DependencyTiming& result) noexcept {
    const auto& self=*static_cast<const StreamingTimingAdapter*>(raw);const auto entry=self.ledger_.find(context,ticket);
    if(!entry)return false;
    result={context,ticket,entry->accepted_source_end,entry->offer_monotonic_ns,r::dependency_identity_flags,entry->offer_reason,0};
    if(!self.bound_policy_)return true;
    const auto& mapping=self.bound_policy_->mapping;
    dependency_flags(result,mapping,entry->offer_flags,self.origin_.observed_provider_epoch);
    if(self.window_covered(stamp,entry->accepted_source_end))result.flags|=std::uint32_t(r::DependencyFlag::BoundaryVerified);
    return true;
}
}
