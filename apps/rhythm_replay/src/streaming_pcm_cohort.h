#pragma once
#include "streaming_pcm_evidence_state.h"
#include <signal_contracts/data_frame.h>
#include <QCryptographicHash>
#include <array>

namespace rhythm_replay::detail {
struct StreamingPcmCohort {
    static constexpr std::array<std::size_t,8> offsets{0,126,504,2552,2808,2834,2852,2947};
    std::array<std::uint64_t,2953> payload{};
    StreamingFrameRecord record;
    StreamingTimingFrameRecord timing;
    signal_contracts::FrameStamp stamp;
    signal_contracts::ClockContract clock;
    StreamingPublicationReceipt receipt;
    std::array<char,128> stream{},clock_domain{};
    QCryptographicHash hash{QCryptographicHash::Sha256};
    bool active=false;
    bool begin(const dataflow_runtime::NumericPortFrameView&,const StreamingPublicationReceipt&) noexcept;
    bool matches(const dataflow_runtime::NumericPortFrameView&,const StreamingPublicationReceipt&) const noexcept;
    bool copy(std::size_t,const dataflow_runtime::NumericPortFrameView&) noexcept;
    bool copy_legacy(std::size_t,const dataflow_runtime::NumericPortFrameView&) noexcept;
    void fingerprint() noexcept;
    void extract(std::uint32_t& errors) noexcept;
};
}
