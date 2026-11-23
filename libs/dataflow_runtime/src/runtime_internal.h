#pragma once
#include "node_state.h"
namespace dataflow_runtime {
namespace detail {
struct RuntimeReadyTask {
    State state;
    const PlanNode* node=nullptr;
    const FrameLimits* limits=nullptr;
    std::uint64_t generation=0;
    Status status=Status::unavailable;
    static void evaluate(void*) noexcept;
};
struct RuntimeReadyWork {
    std::shared_ptr<const PreparedGraph> plan;
    std::vector<RuntimeReadyTask> slots;
    RuntimeReadyWork(std::shared_ptr<const PreparedGraph>,std::size_t);
};
struct RuntimeReadyTasks {
    std::shared_ptr<ReadyTaskQueue> queue;
    std::shared_ptr<RuntimeReadyWork> work;
    std::size_t node=absent,source=absent,maximum_submissions=1;
    PortId source_port=0;
    std::uint64_t generation=0,dropped_packets=0,failed_commits=0;
    Status last_commit_error=Status::ok;
    bool source_matches(std::size_t index,PortId port) const noexcept {return source==index && source_port==port;}
    void note_failed_commit(Status status) noexcept {
        if(failed_commits!=UINT64_MAX)++failed_commits;
        last_commit_error=status;
    }
    FrameStamp lineage;
    DeliveryStamp delivery;
    bool have_lineage=false,discontinuity=false;
    RuntimeReadyTasks(std::shared_ptr<const PreparedGraph>,std::size_t,ReadyTaskExecutor&,std::size_t);
    ~RuntimeReadyTasks();
    bool accepts_ingress(std::size_t,PortId,bool) noexcept;
    void accept_lineage(const FrameStamp&,DeliveryStamp) noexcept;
    bool submit(const PlanNode&,const DataFrameView&,const FrameLimits&,DeliveryStamp) noexcept;
};
}
struct RuntimeContext::Impl {
    std::vector<detail::State> states;
    const PreparedGraph *plan = nullptr;
    std::unique_ptr<detail::RuntimeReadyTasks> ready;
    Impl()=default;
    // Preparation snapshots borrow only committed runtime state.
    Impl(const Impl& other):states(other.states),plan(other.plan){}
};
struct PreparedGraph::Impl {
    graph_core::MemoryRequirements memory;
    std::vector<detail::PlanNode> nodes;
    std::size_t content_owned_bytes=0,content_token_count=0;
    std::shared_ptr<const domain::NumericProcessingGraph> numeric_graph;
    std::shared_ptr<const domain::NumericProcessingGraph> numeric_source_graph;
    std::vector<domain::RoutingAlias> routing_aliases;
    std::shared_ptr<const std::vector<std::byte>> silence;
    NumericRuntimeProfile numeric_profile{};
    std::optional<domain::ProcessingGraphAdmission> numeric_admission;
};
}
