// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <array>
#include <chrono>
#include <memory>
#include <span>

namespace dsp_graph_adapters { class TempogramBatchObserver; }

inline constexpr std::size_t comparison_maximum_threads=4;

struct ComparisonWorkerStorage {
    std::size_t object_bytes=0;
    std::size_t charged_bytes=0;
    std::array<std::size_t,comparison_maximum_threads-1> stack_reservations{};
};
struct ComparisonReadyTrace {
    dataflow_runtime::ReadyTaskEvent event;
    dataflow_runtime::ReadyTaskIdentity identity;
    std::uint64_t nanoseconds=0;
};
struct ComparisonOverlap {
    std::uint64_t sequence=0,first_row_ns=0,last_row_ns=0;
    bool timed_out=false;
    bool witnessed() const noexcept {return !timed_out && first_row_ns && last_row_ns;}
};
class ComparisonReadyExecutor final:public dataflow_runtime::ReadyTaskExecutor {
public:
    ComparisonReadyExecutor(std::size_t total_threads,std::size_t trace_limit,bool controlled_overlap=false);
    ~ComparisonReadyExecutor() override;
    void stop() noexcept;
    void ready(dataflow_runtime::ReadyTaskQueue&) noexcept override;
    void completed() noexcept override;
    void trace(dataflow_runtime::ReadyTaskEvent,const dataflow_runtime::ReadyTaskIdentity&) noexcept override;
    std::uint64_t completions() const noexcept;
    bool wait_after(std::uint64_t,std::chrono::steady_clock::time_point) noexcept;
    ComparisonWorkerStorage storage() const;
    // Owner reads trace after draining the ready queue.
    std::span<const ComparisonReadyTrace> events() const noexcept;
    bool overflow() const noexcept;
    std::shared_ptr<dsp_graph_adapters::TempogramBatchObserver> batch_observer() const noexcept;
    ComparisonOverlap overlap() const noexcept;
    void disarm_overlap() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
