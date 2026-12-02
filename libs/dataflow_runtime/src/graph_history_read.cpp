#include "graph_tasks.h"
#include "history_publication.h"
#include <algorithm>

namespace dataflow_runtime::detail {
namespace {
bool selector_output_written(const PlanNode& node,std::size_t lane,std::size_t output) noexcept {
    if(node.operation!=ProcessingOperation::InputSelector || !node.endpoint_plan)return true;
    if(output==lane)return true;
    const auto& inputs=node.endpoint_plan->inputs;
    const auto anchor=std::find_if(inputs.begin(),inputs.end(),[](const auto& input){return input.parent!=absent;});
    const auto first=anchor==inputs.end()?0:std::size_t(anchor-inputs.begin());
    return lane==first && output<inputs.size() && inputs[output].parent==absent;
}
bool output_pending(const GraphTask& task,NodeId node,PortId port) noexcept {
    for(std::size_t at=task.publication_output;at<task.output_count;++at){
        const auto& output=task.outputs[task.output_order[at]];
        if(task.nodes[output.producer].node.id==node && output.port==port)return true;
    }
    return false;
}
bool sink_pending(const GraphTask& task,PortIdentity endpoint) noexcept {
    for(std::size_t at=task.publication_sink;at<task.sink_count;++at)
        if(task.sinks[at].identity==endpoint)return true;
    return false;
}
bool history_pending(const GraphTask& task,PortIdentity endpoint) noexcept {
    for(std::size_t at=task.publication_history;at<task.history_count;++at)
        if(task.histories[at].event.endpoint.identity==endpoint)return true;
    return false;
}
bool publication_pending(const GraphTask& task,NodeId node,PortId port) noexcept {
    return !task.published &&
        (output_pending(task,node,port) || sink_pending(task,{node,port}) || history_pending(task,{node,port}));
}
bool reset_empty_storage(const PlanNode& node,const State& state,const HistoryPublication& publication) noexcept {
    return node.operation==ProcessingOperation::History && publication.storage.port==0 && !state.numeric_marker &&
        !state.progress && !state.row_ordinal && history_owner_generation(node,state,0)!=publication.storage_generation;
}
struct EmptyBinding {std::size_t node=absent;PortId port=0;};
bool empty_forwarder(const PlanNode& node) noexcept {
    return node.operation==ProcessingOperation::Sink || node.operation==ProcessingOperation::Gate ||
        node.operation==ProcessingOperation::Switch || node.operation==ProcessingOperation::Splitter ||
        node.operation==ProcessingOperation::InputSelector || (node.operation==ProcessingOperation::Converter && node.identity_bypass);
}
EmptyBinding empty_binding(const PlanNode& node,PortId port) noexcept {
    if(!empty_forwarder(node))return {};
    if(!node.endpoint_plan || (node.operation==ProcessingOperation::Sink && !node.scalar_view()))return {node.parent,node.parent_port};
    EmptyBinding result;std::size_t count=0;
    for(const auto& input:node.endpoint_plan->inputs){
        if(input.parent==absent || (node.operation==ProcessingOperation::Sink && input.port!=port))continue;
        result={input.parent,input.parent_port};++count;
    }
    return count==1?result:EmptyBinding{};
}
}

bool GraphTasks::read_endpoint_reached(std::size_t from,PortId port,std::size_t target,PortId target_port) const noexcept {
    if(from>=nodes_.size())return false;
    if(from==target && port==target_port)return true;
    if(from>=routes_.size() || port>=routes_[from].size())return false;
    const auto strand=writer_strand(from,port);
    const auto memo=strand==absent?absent:strand-3*nodes_.size();
    if(memo<read_reachability_.size())return memoized_read_reach(memo,routes_[from][port],target,target_port);
    return routes_reach_read_endpoint(routes_[from][port],target,target_port);
}
bool GraphTasks::routes_reach_read_endpoint(std::span<const GraphTaskRoute> routes,std::size_t target,PortId port) const noexcept {
    return std::ranges::any_of(routes,[&](const auto& route){return read_route_reached(route,target,port);});
}
bool GraphTasks::memoized_read_reach(std::size_t memo,std::span<const GraphTaskRoute> routes,std::size_t target,PortId port) const noexcept {
    auto& state=read_reachability_[memo];
    if(state)return state==3;
    state=1;
    const auto reached=routes_reach_read_endpoint(routes,target,port);
    state=reached?3:2;
    return reached;
}
bool GraphTasks::read_route_reached(const GraphTaskRoute& route,std::size_t target,PortId target_port) const noexcept {
    const auto& node=nodes_[route.node];
    if(node.operation==ProcessingOperation::Sink){
        if(route.mode!=GraphTaskMode::ScalarSink || !node.endpoint_plan)return route.node==target && target_port==0;
        if(route.node!=target || route.lane>=node.endpoint_plan->inputs.size())return false;
        return node.endpoint_plan->inputs[route.lane].port==target_port;
    }
    for(std::size_t output=0;output<routes_[route.node].size();++output)
        if(selector_output_written(node,route.lane,output) && read_endpoint_reached(route.node,PortId(output),target,target_port))return true;
    return false;
}
bool GraphTasks::boundary_read_reached(std::size_t node,PortId port) const noexcept {
    if(node==read_.node && (nodes_[node].operation!=ProcessingOperation::Source || port==read_.port))return true;
    if(node>=routes_.size() || port>=routes_[node].size())return false;
    for(const auto& route:routes_[node][port])
        if(route.node==read_.node || reaches(route.node,read_.node))return true;
    return false;
}
bool GraphTasks::clock_read_reached(std::size_t node,bool boundary) const noexcept {
    const auto task=std::find_if(work_->tasks.begin(),work_->tasks.end(),[node](const auto& value){return value.node==node;});
    if(task==work_->tasks.end())return false;
    for(const auto target:task->clock_targets){
        if(read_endpoint_reached(target,0,read_.node,read_.port))return true;
        if(boundary && (target==read_.node || reaches(target,read_.node)))return true;
    }
    return false;
}
bool GraphTasks::admission_fenced(std::size_t node,PortId port,bool boundary) const noexcept {
    if(read_.node==absent || read_.held)return false;
    if(node>=nodes_.size())return false;
    if(nodes_[node].operation==ProcessingOperation::Clock)return clock_read_reached(node,boundary);
    return read_endpoint_reached(node,port,read_.node,read_.port) || (boundary && boundary_read_reached(node,port));
}
bool GraphTasks::read_remaining_pending(const GraphTask& task) const noexcept {
    if(publication_pending(task,nodes_[read_.node].node.id,read_.port))return true;
    for(std::size_t ordinal=0;ordinal<task.output_count;++ordinal){
        const auto& output=task.outputs[task.output_order[ordinal]];
        if(output.pending_routes && read_output_pending(task,output))return true;
    }
    return false;
}
bool GraphTasks::read_output_pending(const GraphTask& task,const GraphTaskOutput& output) const noexcept {
    const auto& routes=routes_[task.node][output.route_port];
    for(std::size_t at=0;at<routes.size();++at)
        if(output.route_progress[at]!=RouteDelivered && read_route_reached(routes[at],read_.node,read_.port))return true;
    return false;
}
bool GraphTasks::read_boundary_pending(const GraphTask& task) const noexcept {
    if(!task.boundary)return false;
    for(const auto target:task.boundary_strands)
        if(boundary_target(task,target) && (target==read_.node || reaches(target,read_.node)))return true;
    return false;
}
bool GraphTasks::read_task_pending(const GraphTask& task) const noexcept {
    if(task.event>read_.watermark || task.phase==GraphTask::Phase::Free || task.phase==GraphTask::Phase::Retained)return false;
    if(task.phase==GraphTask::Phase::Routing)return read_remaining_pending(task);
    if(read_boundary_pending(task))return true;
    const auto& node=nodes_[task.node];
    if(node.operation==ProcessingOperation::Source)return read_endpoint_reached(task.node,task.ingress_port,read_.node,read_.port);
    if(node.operation==ProcessingOperation::Clock && read_clock_outputs_pending(task))return true;
    return read_route_reached({task.node,task.lane,task.mode},read_.node,read_.port);
}
bool GraphTasks::read_clock_outputs_pending(const GraphTask& task) const noexcept {
    return std::ranges::any_of(task.clock_targets,[&](const auto target){return read_endpoint_reached(target,0,read_.node,read_.port);});
}
bool GraphTasks::pin_read_endpoint(PortIdentity endpoint) noexcept {
    const auto node=index(nodes_,endpoint.node);const auto strand=writer_strand(node,endpoint.port);
    if(strand==absent)return true;
    if(std::find(read_.pins.begin(),read_.pins.end(),strand)!=read_.pins.end())return true;
    if(scheduler_->strand_busy(strand) || read_.pins.size()==read_.pins.capacity() || !scheduler_->pin_strand(strand))return false;
    read_.pins.push_back(strand);return true;
}
bool GraphTasks::pin_read_empty(std::size_t at,PortId port,bool pin_path) noexcept {
    for(std::size_t step=0;step<nodes_.size() && at<nodes_.size();++step){
        const auto& node=nodes_[at];const auto& state=(*work_->states)[at];
        if(node.operation==ProcessingOperation::History)return port || pin_read_endpoint({node.node.id,port});
        // Latest did not drain its predecessors. Guard reads of publication
        // locators as well as the storage for any returned empty History.
        if(pin_path && !pin_read_endpoint({node.node.id,port}))return false;
        const auto slot=history_port_slot(node,port);
        if(slot<state.history_sources.size() && state.history_sources[slot].known)return true;
        const auto parent=empty_binding(node,port);at=parent.node;port=parent.port;
    }
    return true;
}
bool GraphTasks::pin_read_publication(std::size_t at,PortId port,bool pin_empty_path) noexcept {
    const auto& node=nodes_[at];const auto& state=(*work_->states)[at];
    const auto slot=history_port_slot(node,port);
    if(slot>=state.history_sources.size() || !state.history_sources[slot].known)return pin_read_empty(at,port,pin_empty_path);
    const auto& publication=state.history_sources[slot];
    if(!pin_read_endpoint(publication.storage))return false;
    const auto storage=index(nodes_,publication.storage.node);
    if(storage!=absent && reset_empty_storage(nodes_[storage],(*work_->states)[storage],publication))return true;
    return pin_read_metadata(publication);
}
bool GraphTasks::pin_read_metadata(const HistoryPublication& publication) noexcept {
    for(std::size_t axis=0;axis<2;++axis)
        if(publication.coordinate_sizes[axis] && !pin_read_endpoint(publication.coordinates[axis]))return false;
    return !publication.mask_size || pin_read_endpoint(publication.mask);
}
void GraphTasks::unpin_read_owners() noexcept {
    for(const auto strand:read_.pins)scheduler_->unpin_strand(strand);
    read_.pins.clear();
}
Status GraphTasks::begin_read(std::size_t node,PortId port) noexcept {
    if(writer_strand(node,port)==absent)return Status::invalid_argument;
    if(read_.detached || read_.latest || (read_.node!=absent && (read_.node!=node || read_.port!=port)))
        return Status::would_block;
    if(read_.node==absent)start_read(node,port);
    if(read_.held)return Status::ok;
    for(const auto& task:work_->tasks)if(read_task_pending(task))return Status::would_block;
    return pin_read_owners(node,port);
}
void GraphTasks::start_read(std::size_t node,PortId port) noexcept {
    read_.node=node;read_.port=port;read_.watermark=event_;read_.held=false;
    std::fill(read_reachability_.begin(),read_reachability_.end(),0);
}
Status GraphTasks::pin_read_owners(std::size_t node,PortId port,bool pin_empty_path) noexcept {
    if(!pin_read_endpoint({nodes_[node].node.id,port}) || !pin_read_publication(node,port,pin_empty_path)){
        unpin_read_owners();return Status::would_block;
    }
    note_peak();return Status::ok;
}
Status GraphTasks::query_history(std::size_t node,PortId port,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    const auto ready=begin_read(node,port);if(ready!=Status::ok)return ready;
    return read_history(node,port,output,filled,ordinal,storage);
}
Status GraphTasks::query_latest_history(std::size_t node,PortId port,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    if(servicing_ || read_.node!=absent)return Status::would_block;
    if(writer_strand(node,port)==absent)return Status::invalid_argument;
    const auto ready=pin_read_owners(node,port,true);if(ready!=Status::ok)return ready;
    read_.node=node;read_.port=port;read_.latest=true;
    return read_history(node,port,output,filled,ordinal,storage);
}
Status GraphTasks::read_history(std::size_t node,PortId port,DataFrameView& output,std::uint64_t* filled,std::uint64_t* ordinal,
    graph_core::frames::HistoryStorageRevision* storage) noexcept {
    const auto status=query_history_publication(nodes_,*work_->states,node,port,output,filled,ordinal,storage);
    if(status==Status::ok)read_complete(node);else release_reads();
    return status;
}
void GraphTasks::request_read(std::size_t node) noexcept {(void)begin_read(node,0);}
void GraphTasks::read_complete(std::size_t node) noexcept {if(read_.node==node)read_.held=true;}
bool GraphTasks::read_busy(std::size_t node) const noexcept {
    if(node>=nodes_.size())return false;
    for(const auto strand:writer_strands_[node])if(scheduler_->strand_busy(strand))return true;
    if(read_.node==node)for(const auto& task:work_->tasks)if(read_task_pending(task))return true;
    return false;
}
bool GraphTasks::read_recovering(std::size_t node) const noexcept {
    for(const auto& task:work_->tasks){
        if(!task.resetting || (task.phase!=GraphTask::Phase::Pending && task.phase!=GraphTask::Phase::Computing))continue;
        if(task.node==node || std::find(task.mutation_strands.begin(),task.mutation_strands.end(),node)!=task.mutation_strands.end())return true;
    }
    return false;
}
void GraphTasks::release_reads() noexcept {
    if(read_.detached)return;
    const bool active=read_.node!=absent;
    unpin_read_owners();read_.node=absent;read_.port=0;read_.watermark=0;read_.held=false;read_.latest=false;
    if(active)adapter_->completed();
}
bool GraphTasks::detach_history_read() noexcept {
    if(!read_.held || read_.detached)return false;
    read_.detached=true;
    return true;
}
void GraphTasks::release_detached_history_read() noexcept {
    if(!read_.detached)return;
    read_.detached=false;
    release_reads();
}
}
