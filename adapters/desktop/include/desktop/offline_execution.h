#pragma once
#include <desktop/compute_workers.h>
#include <dataflow_runtime/runtime.h>
#include <graph_core/frame_runtime.h>
#include <chrono>

namespace desktop {
class OfflineWorkers final {
    desktop::ComputeWorkers workers_;
    using Clock=std::chrono::steady_clock;
    using Status=graph_core::frames::Status;
public:
    explicit OfflineWorkers(unsigned count):workers_(count){}
    ~OfflineWorkers(){workers_.stop();}
    dataflow_runtime::ReadyTaskExecutor* executor() noexcept {return &workers_;}
    std::size_t reserved_bytes() const {return workers_.reserved_bytes();}
    template<class Submit>
    graph_core::frames::Status submit(const dataflow_runtime::PreparedGraph& plan,dataflow_runtime::RuntimeContext& state,
                                   dataflow_runtime::NumericRuntimeCallbacks callbacks,Submit call) noexcept {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
        for(;;){
            const auto prior=workers_.completions();
            const auto committed=graph_core::frames::Status(plan.commit_ready_tasks(state,{},callbacks));
            if(committed!=graph_core::frames::Status::ok)return committed;
            const auto status=graph_core::frames::Status(call());
            if(status!=graph_core::frames::Status::would_block)return status;
            if(state.has_ready_completions())continue;
            if(!workers_.wait_after(prior,deadline))return graph_core::frames::Status::would_block;
        }
    }
    Status drain(const dataflow_runtime::PreparedGraph& plan,dataflow_runtime::RuntimeContext& state,
                 dataflow_runtime::NumericRuntimeCallbacks callbacks) noexcept {
        return settle(plan,state,callbacks,Clock::now()+std::chrono::seconds(120),false);
    }
    Status service_until(const dataflow_runtime::PreparedGraph& plan,dataflow_runtime::RuntimeContext& state,
                         dataflow_runtime::NumericRuntimeCallbacks callbacks,Clock::time_point deadline) noexcept {
        return settle(plan,state,callbacks,deadline,true);
    }
    void stop() noexcept {workers_.stop();}
private:
    static Status commit_ready(const dataflow_runtime::PreparedGraph& plan,dataflow_runtime::RuntimeContext& state,
                               dataflow_runtime::NumericRuntimeCallbacks callbacks,Status first_error) noexcept {
        const auto next=Status(plan.commit_ready_tasks(state,{},callbacks));
        return first_error==Status::ok?next:first_error;
    }
    Status settle(const dataflow_runtime::PreparedGraph& plan,dataflow_runtime::RuntimeContext& state,
                  dataflow_runtime::NumericRuntimeCallbacks callbacks,Clock::time_point deadline,bool paced) noexcept {
        auto status=Status::ok;
        while(state.has_pending_tasks()){
            if(paced && Clock::now()>=deadline)break;
            const auto prior=workers_.completions();
            status=commit_ready(plan,state,callbacks,status);
            if(paced && status!=Status::ok)return status;
            if(!state.has_pending_tasks())break;
            if(!state.has_ready_completions() && !workers_.wait_after(prior,deadline))return paced?status:Status::would_block;
        }
        return status;
    }
};
}
