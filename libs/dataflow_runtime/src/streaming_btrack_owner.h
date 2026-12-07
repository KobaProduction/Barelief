#pragma once
#include <dataflow_runtime/runtime.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <numeric>

namespace dataflow_runtime::detail {
inline bool btrack_source_proof(const StreamingRhythmTimingPort& port,const signal_contracts::FrameStamp& window,
    std::uint64_t context,std::uint64_t ingress,dsp_kernels::rhythm::DependencyTiming& proof) noexcept {
    using namespace signal_contracts::streaming_rhythm_profile;
    constexpr auto divisor=std::gcd(source_rate_hz,analysis_rate_hz);
    constexpr auto raw_step=source_rate_hz/divisor,analysis_step=analysis_rate_hz/divisor;
    const auto end=std::uint64_t(window.sample_begin)+fft_size;
    const auto raw_end=end/analysis_step*raw_step+(end%analysis_step*raw_step+analysis_step-1)/analysis_step;
    return context && ingress && port.resolve_dependency(port.user,context,ingress,window,proof) &&
        dsp_kernels::rhythm::complete_dependency(proof) && proof.context_generation==context && proof.ticket==ingress &&
        proof.mapping_ref==port.timing.policy.mapping.mapping_ref && proof.accepted_source_end>=raw_end;
}
inline std::optional<dsp_kernels::rhythm::StageReceipt> btrack_ready(const StreamingRhythmTimingPort& port,
    const dsp_kernels::rhythm::DependencyTiming& proof) noexcept {
    namespace r=dsp_kernels::rhythm;
    const auto& clock=port.timing.clock;
    const auto sample=clock.sample_clock(clock.user);
    const auto& mapping=port.timing.policy.mapping;
    if(sample.flags!=7 || sample.reason || sample.observed_provider_epoch!=mapping.provider_epoch ||
        sample.ns<proof.source_offer_ns || r::mapping_reason(mapping,sample.ns)!=r::TemporalReason::None)return {};
    return r::StageReceipt{sample.ns,7,0};
}
}
