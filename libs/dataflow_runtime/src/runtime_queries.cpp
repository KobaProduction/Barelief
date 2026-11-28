#include "runtime_internal.h"
#include <algorithm>

namespace dataflow_runtime {
using namespace detail;
using namespace domain;
using namespace signal_contracts;
std::optional<ExecutionCapability> PreparedGraph::node_execution_capability(domain::NodeId id) const noexcept {
    const auto at=index(impl_->nodes,id);if(at==absent)return {};
    return impl_->nodes[at].execution;
}
namespace {
NumericPreparedStage prepared_stage(const PlanNode& stage,std::string_view kind,std::span<const RoutingAlias> aliases) noexcept {
    NumericPreparedStage result{stage.node.id,kind};
    if(!stage.internal_conversion)return result;
    const auto alias=std::find_if(aliases.begin(),aliases.end(),[&](const RoutingAlias& value){
        return value.source==result.node && !value.source_port && value.direction==PortDirection::Output && !value.include_input;
    });
    if(alias!=aliases.end()){
        result.origin="metadata_literal";
        result.metadata_output=PortIdentity{alias->node,alias->port};
    }else result.origin=stage.operation==ProcessingOperation::Converter?"dtype_converter":"generated";
    return result;
}
}
void PreparedGraph::inspect_numeric_stages(NumericPreparedStageCallback callback,void* user) const {
    if(!callback || !impl_->numeric_graph)return;
    for(const auto& stage:impl_->nodes){
        const auto& node=impl_->numeric_graph->nodes[stage.configured];
        callback(user,prepared_stage(stage,node.kind,impl_->routing_aliases));
    }
}
std::optional<NodeStats> PreparedGraph::node_stats(domain::NodeId node,const RuntimeContext& context) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return {};
    const auto at=index(impl_->nodes,node);
    if(at==absent)return {};
    if(context.impl_->tasks && (context.impl_->tasks->node_busy(at) || context.impl_->tasks->read_recovering(at)))return {};
    const auto& state=context.impl_->states[at];
    auto stats=state.stats;stats.node=node;
    if(const auto* kernel=std::get_if<PreparedOperationKernel>(&state.kernel))kernel->copy_rhythm_clipping_stats(stats);
    return stats;
}
std::optional<MixerInputStats> PreparedGraph::mixer_input_stats(domain::NodeId node,domain::PortId port,const RuntimeContext& context) const noexcept {
    if(!context.impl_ || context.impl_->plan!=this)return {};
    const auto at=index(impl_->nodes,node);
    if(at==absent || impl_->nodes[at].operation!=ProcessingOperation::Mixer)return {};
    if(context.impl_->tasks && (context.impl_->tasks->node_busy(at) || context.impl_->tasks->read_recovering(at)))return {};
    const auto& n=impl_->nodes[at];for(std::size_t q=0;q<n.endpoint_plan->inputs.size();++q)if(n.endpoint_plan->inputs[q].port==port){const auto& queue=context.impl_->states[at].mixer_queues[q];return MixerInputStats{port,queue.count,queue.samples.size(),queue.dropped,queue.underrun};}return {};
}

} // namespace dataflow_runtime
