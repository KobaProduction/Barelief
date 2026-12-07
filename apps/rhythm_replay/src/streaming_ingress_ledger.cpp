#include "streaming_ingress_ledger.h"
#include <algorithm>
#include <limits>

namespace rhythm_replay::detail {
namespace {
StreamingIngressStatus prepare_status(const StreamingIngressLedger& ledger,bool initialized,std::size_t capacity,std::uint64_t generation) noexcept {
    if(ledger.active())return StreamingIngressStatus::ActiveContext;
    if(initialized && ledger.context_generation()==UINT64_MAX)return StreamingIngressStatus::GenerationOverflow;
    if(initialized && generation!=ledger.context_generation()+1)return StreamingIngressStatus::ContextMismatch;
    if(!capacity || capacity>SIZE_MAX/sizeof(StreamingIngressRecord))return StreamingIngressStatus::Exhausted;
    return StreamingIngressStatus::Ok;
}
bool source_end(std::int64_t begin,std::uint64_t count,std::uint64_t frontier,std::uint64_t& end) noexcept {
    if(begin<0 || !count || count>std::uint64_t(INT64_MAX) || std::uint64_t(begin)<frontier)return false;
    if(count>std::uint64_t(INT64_MAX-begin))return false;
    end=std::uint64_t(begin)+count;return true;
}
StreamingIngressStatus accept_status(const StreamingIngressLedger& ledger,std::uint64_t generation,std::uint64_t ticket,
                                 std::int64_t begin,std::uint64_t count,std::uint64_t& end) noexcept {
    if(generation!=ledger.context_generation())return StreamingIngressStatus::ContextMismatch;
    if(!ticket)return StreamingIngressStatus::UnknownTicket;
    if(ledger.find(generation,ticket))return StreamingIngressStatus::DuplicateTicket;
    if(!source_end(begin,count,ledger.source_frontier_end(),end))return StreamingIngressStatus::InvalidInterval;
    if(count>UINT64_MAX-ledger.accepted_samples())return StreamingIngressStatus::CounterOverflow;
    return StreamingIngressStatus::Ok;
}
}
StreamingIngressStatus StreamingIngressLedger::prepare(std::size_t capacity,std::uint64_t generation) {
    const auto status=prepare_status(*this,initialized_,capacity,generation);if(status!=StreamingIngressStatus::Ok)return status;
    std::vector<StreamingIngressRecord> prepared(capacity);
    records_=std::move(prepared);generation_=generation;accepted_=0;frontier_=0;active_=0;initialized_=true;
    return StreamingIngressStatus::Ok;
}
StreamingIngressStatus StreamingIngressLedger::accept(std::uint64_t generation,std::uint64_t ticket,std::int64_t begin,
                                               std::uint64_t count,std::uint64_t offer,std::uint32_t flags,std::uint32_t reason) noexcept {
    std::uint64_t end=0;const auto status=accept_status(*this,generation,ticket,begin,count,end);
    if(status!=StreamingIngressStatus::Ok)return status;
    const auto free=std::find_if(records_.begin(),records_.end(),[](const auto& record){return record.ticket==0;});
    if(free==records_.end())return StreamingIngressStatus::Exhausted;
    *free={ticket,end,offer,flags,reason};accepted_+=count;frontier_=end;++active_;
    return StreamingIngressStatus::Ok;
}
StreamingIngressStatus StreamingIngressLedger::terminal(std::uint64_t generation,std::uint64_t ticket) noexcept {
    if(generation!=generation_)return StreamingIngressStatus::ContextMismatch;
    if(!ticket)return StreamingIngressStatus::UnknownTicket;
    const auto found=std::find_if(records_.begin(),records_.end(),[&](const auto& record){return record.ticket==ticket;});
    if(found==records_.end())return StreamingIngressStatus::UnknownTicket;
    *found={};--active_;return StreamingIngressStatus::Ok;
}
std::optional<StreamingIngressRecord> StreamingIngressLedger::find(std::uint64_t generation,std::uint64_t ticket) const noexcept {
    if(generation!=generation_ || !ticket)return {};
    const auto found=std::find_if(records_.begin(),records_.end(),[&](const auto& record){return record.ticket==ticket;});
    return found==records_.end()?std::nullopt:std::optional{*found};
}
}
