#pragma once
#include "node_state.h"
#include "graph_tasks.h"
namespace dataflow_runtime {
struct RuntimeContext::Impl {
    std::shared_ptr<std::vector<detail::State>> state_storage=std::make_shared<std::vector<detail::State>>();
    std::vector<detail::State>& states=*state_storage;
    const PreparedGraph *plan = nullptr;
    std::uint64_t mutation_revision=0;
    std::unique_ptr<detail::GraphTasks> tasks;
    Impl()=default;
    // Copy committed state first, then construct a fresh scheduler bound to it.
    Impl(const Impl& other):state_storage(std::make_shared<std::vector<detail::State>>(other.states)),states(*state_storage),plan(other.plan),mutation_revision(other.mutation_revision){}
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
