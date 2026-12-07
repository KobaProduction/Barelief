#pragma once
#include <dataflow_runtime/runtime.h>
#include <QJsonObject>

namespace rhythm_replay::detail {
struct StreamingRetryInputSnapshot {
    std::uint64_t sequence=0,source_sequence=0,epoch=0,revision=0,producer_epoch=0,generation=0,sample_count=0;
    std::int64_t sample_begin=0,timestamp_ticks=0;
    bool has_interval=false,discontinuity=false,available=false;
};
struct StreamingRetryRefusalSnapshot {
    StreamingRetryInputSnapshot input;
    dataflow_runtime::SchedulerDiagnostics scheduler;
    dataflow_runtime::SourceRetryState state=dataflow_runtime::SourceRetryState::Ready;
};
// Optional owner-only observer. All storage is cold-owned and fixed; no frame
// payload, string view or runtime pointer survives observe().
class StreamingRetryDiagnostics {
    std::array<std::uint64_t,9> counts_{};
    std::uint64_t total_=0;
    bool overflow_=false;
    std::optional<std::uint8_t> first_unknown_;
    std::optional<StreamingRetryRefusalSnapshot> first_refusal_;
    std::optional<dataflow_runtime::SourceResultWitness> first_task_;
    StreamingRetryInputSnapshot task_input_;
    void count(dataflow_runtime::SourceRetryState) noexcept;
    void remember(const signal_contracts::FrameStamp&,const dataflow_runtime::SourceResultWitness&) noexcept;
public:
    // Called only after actual NotAccepted and before the next owner service.
    void observe(const dataflow_runtime::PreparedGraph&,const dataflow_runtime::RuntimeContext&,
        const signal_contracts::FrameStamp&) noexcept;
    QJsonObject report(std::uint64_t scheduler_not_accepted) const;
};
}
