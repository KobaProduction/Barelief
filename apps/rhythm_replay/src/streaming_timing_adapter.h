#pragma once
#include "streaming_ingress_ledger.h"
#include <dataflow_runtime/streaming_rhythm_timing.h>
#include <chrono>
#include <memory>
#include <optional>

namespace domain {struct ConfiguredProcessingNode;}
namespace rhythm_replay::detail {
// Evaluated recipe nodes retain configuration ports. Bind timing from the
// explicit data input, without resolving clocks from upstream metadata.
std::optional<signal_contracts::ClockContract> streaming_feature_clock(const domain::ConfiguredProcessingNode&) noexcept;
struct StreamingClockFixture {
    dsp_kernels::rhythm::ClockSource clock;
    dsp_kernels::rhythm::ClockMappingRecord mapping;
};
struct StreamingOwnerTiming {
    decltype(dsp_kernels::rhythm::TimingPolicy::leases) leases;
    double required_lead_s,visibility_lag_bound_s;
};
struct StreamingReleaseService {
    bool (*run)(void*,std::chrono::steady_clock::time_point) noexcept=nullptr;
    void* user=nullptr;
};
// Functional app composition: one owner ledger, independent of evidence/hash.
// Workers call only the immutable, concurrently-safe clock function.
class StreamingTimingAdapter final:public std::enable_shared_from_this<StreamingTimingAdapter> {
public:
    static std::shared_ptr<StreamingTimingAdapter> prepare(std::size_t capacity,std::uint64_t context_generation,const StreamingClockFixture* fixture=nullptr);
    std::shared_ptr<const dataflow_runtime::StreamingRhythmTimingPort> port(const signal_contracts::ClockContract&,std::uint64_t source_epoch,
        const std::optional<StreamingOwnerTiming>& authority={});
    dsp_kernels::rhythm::ClockReading offer_entry(std::uint64_t source_end,std::uint32_t source_rate,bool paced,
        StreamingReleaseService={}) noexcept;
    StreamingIngressStatus accepted(std::uint64_t ticket,const signal_contracts::FrameStamp&,
        dsp_kernels::rhythm::ClockReading) noexcept;
    StreamingIngressStatus terminal(std::uint64_t ticket) noexcept;
    StreamingIngressLedger& ledger() noexcept {return ledger_;}
    const StreamingIngressLedger& ledger() const noexcept {return ledger_;}
    std::uint64_t origin_ns() const noexcept {return origin_.ns;}
private:
    StreamingIngressLedger ledger_;
    dsp_kernels::rhythm::ClockReading origin_;
    dsp_kernels::rhythm::ClockSource clock_;
    std::optional<dsp_kernels::rhythm::ClockMappingRecord> mapping_;
    std::optional<dsp_kernels::rhythm::TimingPolicy> bound_policy_;
    std::uint32_t target_rate_=0;
    std::optional<std::uint64_t> bound_source_epoch_;
    std::weak_ptr<const dataflow_runtime::StreamingRhythmTimingPort> port_;
    std::optional<std::uint64_t> last_offer_;
    dsp_kernels::rhythm::StreamingReason offer_failure_=dsp_kernels::rhythm::StreamingReason::None;
    static dsp_kernels::rhythm::ClockReading sample(const void*) noexcept;
    dsp_kernels::rhythm::ClockReading reading() const noexcept;
    void bind_port_owner(dataflow_runtime::StreamingRhythmTimingPort&);
    static bool dependency(const void*,std::uint64_t,std::uint64_t,const signal_contracts::FrameStamp&,
        dsp_kernels::rhythm::DependencyTiming&) noexcept;
    std::optional<std::uint64_t> deadline(std::uint64_t,std::uint32_t) const noexcept;
    bool window_covered(const signal_contracts::FrameStamp&,std::uint64_t) const noexcept;
};
}
