#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace rhythm_replay::detail {
struct StreamingIngressRecord {
    std::uint64_t ticket=0,accepted_source_end=0,offer_monotonic_ns=0;
    std::uint32_t offer_flags=0,offer_reason=0;
};
static_assert(sizeof(StreamingIngressRecord)<=32);
enum class StreamingIngressStatus {
    Ok,ContextMismatch,DuplicateTicket,UnknownTicket,Exhausted,InvalidInterval,
    CounterOverflow,ActiveContext,GenerationOverflow
};
// One serialized prepared-context ledger. Ticket zero is reserved by runtime.
// A terminal releases its root only after every descendant publication.
class StreamingIngressLedger {
public:
    StreamingIngressStatus prepare(std::size_t capacity,std::uint64_t context_generation);
    StreamingIngressStatus accept(std::uint64_t context_generation,std::uint64_t ticket,
        std::int64_t sample_begin,std::uint64_t sample_count,std::uint64_t offer_ns,
        std::uint32_t offer_flags=7,std::uint32_t offer_reason=0) noexcept;
    StreamingIngressStatus terminal(std::uint64_t context_generation,std::uint64_t ticket) noexcept;
    std::optional<StreamingIngressRecord> find(std::uint64_t context_generation,std::uint64_t ticket) const noexcept;
    std::size_t active() const noexcept {return active_;}
    std::size_t capacity() const noexcept {return records_.size();}
    std::size_t reserved_bytes() const noexcept {return records_.capacity()*sizeof(StreamingIngressRecord);}
    std::uint64_t context_generation() const noexcept {return generation_;}
    std::uint64_t accepted_samples() const noexcept {return accepted_;}
    std::uint64_t source_frontier_end() const noexcept {return frontier_;}
private:
    std::vector<StreamingIngressRecord> records_;
    std::uint64_t generation_=0,accepted_=0,frontier_=0;
    std::size_t active_=0;
    bool initialized_=false;
};
}
