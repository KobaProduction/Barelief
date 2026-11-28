// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <QJsonObject>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
inline constexpr std::size_t comparison_maximum_threads=16;
struct ComparisonWorkerStorage {
    std::size_t object_bytes=0,charged_bytes=0;
    std::array<std::size_t,comparison_maximum_threads> stack_reservations{};
};
struct ComparisonDispatchTiming {
    std::uint64_t ready=0,started=0,finished=0,discarded_before_start=0,unmatched=0;
    std::uint64_t ready_to_start_total_ns=0,ready_to_start_maximum_ns=0;
    std::size_t running=0,peak_running=0;
};
struct ComparisonThreadEnvironment {
    int rounding=-1;
    std::uint32_t mxcsr=0;
    bool mxcsr_available=false,affinity_available=false,cpu_sets_available=false;
    int windows_group=-1;
    std::array<std::uint64_t,16> affinity_masks{};
    std::array<std::uint32_t,256> cpu_sets{};
    std::size_t cpu_set_count=0;
};
struct ComparisonThreadStack {
    std::uintptr_t base=0,high=0;
    std::optional<std::uint64_t> committed_first,committed_end;
    void begin() noexcept;
    void end() noexcept;
    QJsonObject report() const;
};
struct ComparisonThreadObservation {
    std::uint32_t os_tid=0;
    std::uint64_t monotonic_first_ns=0,monotonic_last_ns=0,cpu_first_ns=0,cpu_last_ns=0;
    std::uint64_t starts=0,finishes=0;
    bool cpu_first_available=false,cpu_last_available=false;
    int ending_rounding=-1;
    std::uint32_t ending_mxcsr=0;
    ComparisonThreadEnvironment environment;
    ComparisonThreadStack stack;
    void begin(std::uint32_t tid,std::uint64_t timestamp) noexcept;
    void finish(std::uint64_t timestamp) noexcept;
    QJsonObject report(const char* role) const;
};
std::uint32_t comparison_os_thread_id() noexcept;
std::optional<std::uint64_t> comparison_process_cpu_ns() noexcept;
struct ComparisonReadyTrace {
    struct Stamp {std::uint64_t epoch=0,graph_revision=0,producer_epoch=0,generation=0,sequence=0,source_sequence=0;std::int64_t timestamp_ticks=0;};
    struct Causal {std::uint64_t sequence=0;std::int64_t timestamp_ticks=0;};
    struct Identity {
        domain::NodeId node=-1;std::uint16_t output_port=0;
        std::uint64_t ticket=0,slot_generation=0,causal_ticket=0,delivery_revision=0,delivery_epoch=0;
        Stamp stamp;Causal causal_frame;std::uint64_t workspace=0;
    };
    dataflow_runtime::ReadyTaskEvent event;
    std::uint32_t worker_tid=0;
    Identity identity;
    std::uint64_t nanoseconds=0;
};
// Optional bounded tracing around the same Core protocol as production.
class ComparisonReadyExecutor final:public dataflow_runtime::ReadyTaskExecutor {
public:
    ComparisonReadyExecutor(std::size_t compute_workers,std::size_t trace_limit,bool measure_dispatch=false,bool measure_threads=false);
    ~ComparisonReadyExecutor() override;
    void stop() noexcept;
    void ready(dataflow_runtime::ReadyTaskQueue&) noexcept override;
    void completed() noexcept override;
    void trace(dataflow_runtime::ReadyTaskEvent,const dataflow_runtime::ReadyTaskIdentity&) noexcept override;
    std::uint64_t completions() const noexcept;
    bool wait_after(std::uint64_t,std::chrono::steady_clock::time_point) noexcept;
    ComparisonWorkerStorage storage() const;
    std::span<const ComparisonReadyTrace> events() const noexcept;
    ComparisonDispatchTiming dispatch_timing() const noexcept;
    void sample_stacks_after_drain() noexcept;
    QJsonObject thread_observation(const ComparisonThreadObservation& coordinator) const;
    bool overflow() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
