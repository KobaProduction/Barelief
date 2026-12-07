#include "streaming_capacity.h"
#include "streaming_frame_identity.h"
#include <signal_contracts/data_frame.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <chrono>
#include <limits>

namespace rhythm_replay::detail {
using namespace signal_contracts;
using namespace dataflow_runtime;
namespace {
std::uint64_t steady_ns() noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool terminal_ok(const NumericTerminalEvent& event) noexcept {
    return event.status==Status::ok && (event.terminal==NumericTerminal::Succeeded || event.terminal==NumericTerminal::NoResult);
}
bool valid_failure(const StreamingPublicationReceipt& value) noexcept {
    const auto& h=value.header;
    const bool miss=h.disposition==StreamingOutcomeDisposition::NoDeliveryMiss && h.key_presence_mask==15;
    const bool refused=h.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate && h.key_presence_mask==11;
    return (miss || refused) && !h.reserved35 && !h.reserved38 && !value.outer.reserved74 &&
        value.outer.identity_mask==31 && !(h.flags&~4095U);
}
void inventory_row(void* raw,const NumericBufferAllocation& row) {
    auto& out=*static_cast<StreamingCapacityStorage*>(raw);
    auto& sum=row.owned?out.runtime_owned_requested_bytes:out.runtime_borrowed_requested_bytes;
    if(row.bytes>UINT64_MAX-sum){out.runtime_sum_valid=false;return;}
    sum+=row.bytes;
}
}
bool StreamingCapacity::add(std::uint64_t& value,std::uint64_t amount) noexcept {
    if(amount>UINT64_MAX-value){errors_|=CapacityOverflow;return false;}
    value+=amount;return true;
}
bool StreamingCapacity::prepare_contracts(const PreparedGraph& plan,domain::NodeId analyzer) {
    for(unsigned port=0;port<20;++port) {
        const auto value=plan.port_contract(analyzer,domain::PortDirection::Output,domain::PortId(port));
        if(!value)return false;
        const auto* numeric=std::get_if<NumericContract>(&*value);
        if(!numeric)return false;
        contracts_[port]=*numeric;
    }
    return true;
}
bool StreamingCapacity::prepare(const PreparedGraph& plan,domain::NodeId analyzer,std::uint64_t intended,std::uint64_t generation) {
    if(prepared_ || analyzer<0 || !prepare_contracts(plan,analyzer))return false;
    analyzer_=analyzer;intended_=intended;generation_=generation;resources_=comparison_process_resources();prepared_=true;return true;
}
bool StreamingCapacity::record(unsigned port,bool available,bool unavailable) noexcept {
    auto& row=counters_[port];
    auto& bucket=available?row.available:unavailable?row.unavailable:row.error;
    if(row.total==UINT64_MAX || bucket==UINT64_MAX){errors_|=CapacityOverflow;return false;}
    ++row.total;++bucket;return true;
}
bool StreamingCapacity::payload_valid(unsigned port,const NumericPortFrameView& event) const noexcept {
    constexpr FrameLimits limits{1,8192,65536,65536,1024,65536};
    const auto* view=std::get_if<NumericView>(&event.frame.payload);
    if(!view || !view->contract || !same_contract(*view->contract,contracts_[port]) ||
        !same_contract(event.contract,contracts_[port]))return false;
    return validate_view(event.frame,limits)==event.status;
}
bool StreamingCapacity::begin_cohort(const NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    if(receipt.header.prepared_context_generation!=generation_ || receipt.header.producer_invocation<=last_invocation_ || !frame_identity::valid_outcome(receipt,event))return false;
    const auto* view=std::get_if<NumericView>(&event.frame.payload);
    if(!view || !view->contract)return false;
    current_=receipt;stamp_=event.frame.stamp;clock_=view->contract->clock;
    return frame_identity::own_text(stamp_.stream_id,stream_,stamp_.stream_id) &&
        frame_identity::own_text(clock_.domain,domain_,clock_.domain);
}
bool StreamingCapacity::matches(const NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) const noexcept {
    const auto* view=std::get_if<NumericView>(&event.frame.payload);
    if(!view || !view->contract)return false;
    const auto& clock=view->contract->clock;
    return current_==receipt && frame_identity::same_lineage(stamp_,event.frame.stamp) &&
        frame_identity::same_time(stamp_,event.frame.stamp) && clock_.domain==clock.domain &&
        clock_.sample_rate==clock.sample_rate && clock_.tick_seconds==clock.tick_seconds;
}
void StreamingCapacity::close_cohort() noexcept {
    if(!add(cohorts_,1))return;
    last_invocation_=current_.header.producer_invocation;mask_=0;
}
bool StreamingCapacity::observe_payload(unsigned port,const NumericPortFrameView& event) noexcept {
    const bool valid=payload_valid(port,event);
    const bool available=valid && event.status==Status::ok && event.frame.stamp.available;
    const bool unavailable=valid && event.status==Status::unavailable && !event.frame.stamp.available;
    if(!record(port,available,unavailable))return false;
    if(!available && !unavailable){errors_|=CapacityPayload;return false;}
    return true;
}
bool StreamingCapacity::observe_identity(const NumericPortFrameView& event,const std::optional<StreamingPublicationReceipt>& receipt) noexcept {
    if(!receipt || !frame_identity::valid_outcome(*receipt,event)){errors_|=CapacityIdentity;return false;}
    if(!mask_ && !begin_cohort(event,*receipt)){errors_|=CapacityIdentity;return false;}
    if(!matches(event,*receipt)){errors_|=CapacityIdentity;return false;}
    return true;
}
void StreamingCapacity::observe_cohort(unsigned port,const NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) noexcept {
    const auto bit=1U<<port;
    if(mask_&bit){errors_|=CapacityDuplicate;return;}
    if(receipt.header.disposition==StreamingOutcomeDisposition::IssuedUnavailable && event.status!=Status::unavailable)errors_|=CapacityOutcome;
    if(receipt.header.disposition==StreamingOutcomeDisposition::Issued && port>=12 && event.status!=Status::ok)errors_|=CapacityOutcome;
    mask_|=bit;if(mask_==0xfffff)close_cohort();
}
void StreamingCapacity::observe(const NumericPortFrameView& event,const std::optional<StreamingPublicationReceipt>& receipt) noexcept {
    if(event.direction!=domain::PortDirection::Output || event.identity.node!=analyzer_)return;
    if(!prepared_ || finished_ || event.identity.port>=20){errors_|=CapacityPayload;return;}
    const unsigned port=event.identity.port;
    if(!observe_payload(port,event) || !observe_identity(event,receipt))return;
    observe_cohort(port,event,*receipt);
}
void StreamingCapacity::observe_failure(const std::optional<StreamingPublicationReceipt>& receipt) noexcept {
    errors_|=CapacityProcessing;
    if(!receipt || receipt->header.prepared_context_generation!=generation_ || !valid_failure(*receipt)){errors_|=CapacityOutcome;return;}
    const auto invocation=receipt->header.producer_invocation;
    if(invocation<=last_failure_){errors_|=CapacityDuplicate;return;}
    last_failure_=invocation;
    if(receipt->header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss)(void)add(no_delivery_,1);
    else (void)add(refused_,1);
}
void StreamingCapacity::emitted_target_samples(std::uint64_t count) noexcept {(void)add(emitted_,count);}
void StreamingCapacity::terminal(const NumericTerminalEvent& event,StreamingIngressStatus ledger) noexcept {
    if(ledger!=StreamingIngressStatus::Ok || !terminal_ok(event))errors_|=CapacityTerminal;
}
void StreamingCapacity::reconcile_outputs(const SchedulerDiagnostics& scheduler) noexcept {
    const auto expected=signal_contracts::streaming_rhythm_profile::complete_analysis_windows(emitted_);
    if(cohorts_!=expected)errors_|=CapacityExtent;
    if(scheduler.streaming_issued>UINT64_MAX-scheduler.streaming_unavailable ||
        scheduler.streaming_issued+scheduler.streaming_unavailable!=cohorts_ ||
        scheduler.streaming_no_delivery!=no_delivery_ || scheduler.streaming_refused!=refused_ ||
        scheduler.streaming_unobserved || scheduler.streaming_controls)errors_|=CapacityOutcome;
    for(const auto& row:counters_)if(row.total!=cohorts_ || row.error)errors_|=CapacityIncomplete;
}
void StreamingCapacity::finish(const StreamingIngressLedger& ledger,std::uint64_t decoded,const SchedulerDiagnostics& scheduler) noexcept {
    if(!prepared_ || finished_){errors_|=CapacityProcessing;return;}
    if(mask_)errors_|=CapacityIncomplete;
    if(ledger.active() || scheduler.active_ingress || scheduler.active_tasks)errors_|=CapacityTerminal;
    if(decoded!=intended_ || ledger.accepted_samples()!=decoded || ledger.source_frontier_end()!=decoded)errors_|=CapacityExtent;
    reconcile_outputs(scheduler);
    finished_=true;
}
void StreamingCapacity::begin_measurement() noexcept {
    if(measuring_ || measured_){errors_|=CapacityProcessing;return;}
    resources_=comparison_process_resources();resources_.before_process=comparison_process_memory();
    steady_started_=steady_ns();resources_.cpu_first_ns=comparison_process_cpu_ns();measuring_=true;
}
void StreamingCapacity::end_measurement() noexcept {
    if(!measuring_)return;
    resources_.cpu_last_ns=comparison_process_cpu_ns();steady_finished_=steady_ns();
    resources_.after_eof_drain_before_report=comparison_process_memory();measuring_=false;measured_=true;
}
StreamingCapacityStorage streaming_capacity_storage(const PreparedGraph& plan,const RuntimeContext& context,
    const StreamingIngressLedger& ledger,std::size_t session_bytes) {
    StreamingCapacityStorage result{session_bytes,ledger.capacity(),ledger.reserved_bytes()};
    plan.inspect_numeric_buffers(context,inventory_row,&result);return result;
}
}
