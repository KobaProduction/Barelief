#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <chrono>
#include <memory>

namespace desktop {
// Platform service only: Core owns admission, readiness, claims and completion.
class ComputeWorkers final:public dataflow_runtime::ReadyTaskExecutor {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    static constexpr unsigned stack_bytes=2*1024*1024;
    static bool initialize_current_thread() noexcept;
    static const char* environment_description() noexcept;
    explicit ComputeWorkers(unsigned count);
    ~ComputeWorkers() override;
    void ready(dataflow_runtime::ReadyTaskQueue&) noexcept override;
    void completed() noexcept override;
    std::uint64_t completions();
    bool wait_after(std::uint64_t,std::chrono::steady_clock::time_point);
    std::size_t reserved_bytes() const noexcept;
    void stop() noexcept;
};
}
