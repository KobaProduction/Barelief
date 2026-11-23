#include "runtime_internal.h"
#include "preparation_support.h"
#include <graph_core/detail/frame_bridge.h>
#include <graph_core/frame_contract.h>

namespace dataflow_runtime {
using namespace detail;
using namespace domain;
using namespace signal_contracts;
namespace {
std::optional<DataContract> find_port_contract(std::span<const ProcessingPort> ports,PortId port) noexcept {
    for(const auto& candidate:ports)if(candidate.id==port)return candidate.contract.view();
    return {};
}
std::optional<DataContract> source_port_contract(const NumericProcessingGraph& graph,NodeId id,
                                                 PortDirection direction,PortId port,bool reroute_only) noexcept {
    for(const auto& node:graph.nodes)if(node.id==id && (!reroute_only || node.kind=="Reroute"))
        return find_port_contract(direction==PortDirection::Input?node.inputs:node.outputs,port);
    return {};
}
bool admission_within(const ProcessingAdmissionLimits& requested,const ProcessingAdmissionLimits& maximum) noexcept {
    return requested.max_nodes<=maximum.max_nodes && requested.max_edges<=maximum.max_edges &&
        requested.max_ports_per_node<=maximum.max_ports_per_node &&
        requested.max_parameters_per_node<=maximum.max_parameters_per_node &&
        requested.max_text_bytes<=maximum.max_text_bytes &&
        requested.max_owned_metadata_bytes<=maximum.max_owned_metadata_bytes &&
        requested.frame.max_planes<=maximum.frame.max_planes &&
        requested.frame.max_elements<=maximum.frame.max_elements &&
        requested.frame.max_payload_bytes<=maximum.frame.max_payload_bytes &&
        requested.frame.max_metadata_bytes<=maximum.frame.max_metadata_bytes &&
        requested.frame.max_string_bytes<=maximum.frame.max_string_bytes &&
        requested.frame.max_coordinate_bytes<=maximum.frame.max_coordinate_bytes;
}
bool resources_within(const ProcessingResourceProfile& requested,const ProcessingResourceProfile& maximum) noexcept {
    return requested.maximum.plan_bytes<=maximum.maximum.plan_bytes &&
        requested.maximum.payload_bytes<=maximum.maximum.payload_bytes &&
        requested.maximum.scratch_bytes<=maximum.maximum.scratch_bytes &&
        requested.maximum.stack_bytes<=maximum.maximum.stack_bytes &&
        requested.max_peak_bytes<=maximum.max_peak_bytes;
}
Status retain_snapshot_allocation(NumericRuntimeProfile& profile,const PreparedGraph* plan,
                                  const RuntimeContext* context) noexcept {
    if(!plan || !context)return Status::ok;
    const auto memory=plan->memory_requirements();
    if(!numeric_add(profile.resources.retained_working_bytes,memory.state_bytes) ||
       !numeric_add(profile.resources.retained_working_bytes,memory.buffer_bytes) ||
       !numeric_add(profile.resources.retained_working_bytes,memory.scratch_bytes))return Status::overflow;
    return Status::ok;
}
}
PreparedGraph::PreparedGraph() : impl_(std::make_unique<Impl>()) {}
PreparedGraph::~PreparedGraph() = default;
graph_core::MemoryRequirements PreparedGraph::memory_requirements() const noexcept {return impl_->memory;}
std::optional<DataContract> PreparedGraph::port_contract(NodeId id,PortDirection direction,std::uint16_t port) const noexcept {
    if(!impl_->numeric_graph)return {};
    const auto at=index(impl_->nodes,id);if(at==absent){
        return impl_->numeric_source_graph?
            source_port_contract(*impl_->numeric_source_graph,id,direction,port,true):std::nullopt;
    }
    const auto& node=impl_->numeric_graph->nodes[impl_->nodes[at].configured];
    if(const auto prepared=find_port_contract(direction==PortDirection::Input?node.inputs:node.outputs,port))return prepared;
    if(impl_->numeric_source_graph)
        return source_port_contract(*impl_->numeric_source_graph,id,direction,port,false);
    return {};
}
const NumericProcessingGraph* PreparedGraph::numeric_definition() const noexcept {return impl_->numeric_source_graph?&*impl_->numeric_source_graph:nullptr;}
std::shared_ptr<const NumericProcessingGraph> PreparedGraph::numeric_snapshot() const noexcept {return impl_->numeric_source_graph;}
std::optional<ProcessingGraphAdmission> PreparedGraph::numeric_admission() const noexcept {return impl_->numeric_admission;}
GraphExecutor::GraphExecutor(NumericRuntimeProfile profile):numeric_profile_(std::move(profile)) {}
Status GraphExecutor::prepare_numeric(const NumericProcessingGraph& graph,const graph_core::NumericRuntimeLimits& limits,graph_core::PreparedExecution& result) {
    PreparationBase base;base.owner=this;base.plan=plan_;base.borrowed_context=context_.get();
    const auto status=prepare_numeric_detached(graph,limits,base,result);
    return status==Status::ok?register_prepared(result,base):status;
}
Status GraphExecutor::prepare_resolved(const graph_core::ProcessingPreparationDefinition& graph,const graph_core::NumericRuntimeLimits& limits,
    graph_core::PreparedExecution& result) {
    PreparationBase base;base.owner=this;base.plan=plan_;base.borrowed_context=context_.get();
    const auto status=prepare_resolved_detached(graph,limits,base,result);
    return status==Status::ok?register_prepared(result,base):status;
}
GraphExecutor::PreparationBase GraphExecutor::snapshot_preparation_base() const {
    PreparationBase base;base.owner=this;base.plan=plan_;if(context_)base.context=std::make_unique<RuntimeContext>(*context_);return base;
}
Status GraphExecutor::register_prepared(const graph_core::PreparedExecution& result,const PreparationBase& base) noexcept {
    if(base.owner!=this)return Status::invalid_argument;
    const auto candidate=base.prepared.lock();
    if(!result || !candidate || candidate.get()!=result.plan.get() || result.context.get()!=base.prepared_context)return Status::invalid_argument;
    if(plan_.get()!=base.plan.get())return Status::would_block;
    prepared_=candidate;
    prepared_context_=result.context.get();prepared_base_plan_=base.plan.get();return Status::ok;
}
static Status detached_profile(const NumericRuntimeProfile& configured,
    const graph_core::NumericRuntimeLimits& limits,NumericRuntimeProfile& profile,
    const PreparedGraph* plan,const RuntimeContext* context) {
    if(!admission_within(limits.admission,configured.admission) ||
       !resources_within(limits.resources,configured.resources))return Status::exhausted;
    profile=configured;
    profile.admission=limits.admission;
    profile.resources=limits.resources;
    profile.preparation_values=limits.preparation_values;
    // Detached preparation retains both the live context and its owning snapshot.
    // Charge the snapshot in addition to the existing old-plan reservation.
    return retain_snapshot_allocation(profile,plan,context);
}
static Status prepare_detached_graph(const NumericProcessingGraph& graph,const NumericRuntimeProfile& profile,
    const PreparedGraph* previous,const RuntimeContext* previous_context,graph_core::PreparedExecution& result,
    std::weak_ptr<const PreparedGraph>& prepared,const graph_core::RuntimeContext*& prepared_context,
    const graph_core::ProcessingPreparationDefinition* resolved=nullptr) {
    result={};std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    const auto status=resolved?PreparedGraph::prepare_resolved(*resolved,profile,plan,context,previous,previous_context):
        PreparedGraph::prepare_numeric(graph,profile,plan,context,previous,previous_context);
    if(status!=Status::ok)return status;
    prepared=plan;prepared_context=context.get();
    result.plan=std::move(plan);result.context=std::move(context);return Status::ok;
}
Status GraphExecutor::prepare_resolved_detached(const graph_core::ProcessingPreparationDefinition& graph,
    const graph_core::NumericRuntimeLimits& limits,const PreparationBase& base,graph_core::PreparedExecution& result) const {
    if(base.owner!=this){result={};return Status::invalid_argument;}
    NumericRuntimeProfile profile;
    const auto status=detached_profile(numeric_profile_,limits,profile,base.plan.get(),base.context.get());
    if(status!=Status::ok){result={};return status;}
    return prepare_detached_graph(graph.configured(),profile,base.plan.get(),base.context?base.context.get():base.borrowed_context,
        result,base.prepared,base.prepared_context,&graph);
}
Status GraphExecutor::prepare_numeric_detached(const NumericProcessingGraph& graph,const graph_core::NumericRuntimeLimits& limits,
    const PreparationBase& base,graph_core::PreparedExecution& result) const {
    if(base.owner!=this){result={};return Status::invalid_argument;}
    NumericRuntimeProfile profile;
    const auto profile_status=detached_profile(numeric_profile_,limits,profile,base.plan.get(),base.context.get());
    if(profile_status!=Status::ok){result={};return profile_status;}
    return prepare_detached_graph(graph,profile,base.plan.get(),base.context?base.context.get():base.borrowed_context,
        result,base.prepared,base.prepared_context);
}
graph_core::frames::Status GraphExecutor::stage_platform_execution(const graph_core::ProcessingPreparationDefinition& graph,
    const graph_core::NumericRuntimeLimits& limits,const PreparationBase& base,graph_core::PreparedExecution& result) const {
    return graph_core::frames::Status(prepare_resolved_detached(graph,limits,base,result));
}
graph_core::frames::Status GraphExecutor::register_platform_execution(const graph_core::PreparedExecution& result,
    const PreparationBase& base) noexcept {
    return graph_core::frames::Status(register_prepared(result,base));
}
graph_core::frames::Status GraphExecutor::apply_platform_execution(graph_core::PreparedExecution&& result) {
    return graph_core::frames::Status(apply(std::move(result)));
}
graph_core::frames::Status GraphExecutor::shutdown_platform_execution() {
    return graph_core::frames::Status(shutdown());
}
Status GraphExecutor::process_numeric_ports(NodeId ingress,const DataFrameView& frame,DeliveryStamp stamp,NumericRuntimeCallbacks cb) noexcept {
    if(!running_ || !plan_)return Status::would_block;
    return plan_->process_numeric_ports(ingress,frame,*context_,stamp,cb);
}
Status GraphExecutor::process_numeric_owned_ports(NodeId ingress,const OwnedDataFrame& frame,DeliveryStamp stamp,NumericRuntimeCallbacks cb,
    std::optional<std::uint64_t> history_ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> history_filled_count) noexcept {
    if(!running_ || !plan_)return Status::would_block;
    return plan_->process_numeric_owned_ports(ingress,frame,*context_,stamp,cb,history_ordinal,std::move(retention_owner),history_filled_count);
}
Status GraphExecutor::apply(graph_core::PreparedExecution &&execution) {
    const auto expected = prepared_.lock();
    if (!execution || !expected || execution.plan.get() != expected.get() ||
        execution.context.get() != prepared_context_ || plan_.get() != prepared_base_plan_)
        return Status::invalid_argument;
    if(context_ && context_->ready_task_queue() && !context_->ready_task_queue()->empty())return Status::would_block;
    if(plan_ && !retained_streams_fit(*expected,*static_cast<const RuntimeContext*>(execution.context.get())))
        return Status::exhausted;
    // Identity is checked before casts, so no RTTI or foreign-plan downcast is
    // needed. The bundle came from this preparation port and remains untouched
    // on failure. Successful application consumes it at the owner's boundary.
    if (plan_)
        expected->refresh_state(*static_cast<RuntimeContext *>(execution.context.get()), *plan_, *context_);
    plan_ = std::static_pointer_cast<const PreparedGraph>(std::move(execution.plan));
    context_.reset(static_cast<RuntimeContext *>(execution.context.release()));
    prepared_.reset();
    prepared_context_ = nullptr;
    running_ = true;
    return Status::ok;
}
bool GraphExecutor::retained_streams_fit(const PreparedGraph& prepared,const RuntimeContext& destination) const noexcept {
    for(std::size_t slot=0;slot<prepared.impl_->nodes.size();++slot)if(!prepared.impl_->nodes[slot].reset) {
        const auto old=index(plan_->impl_->nodes,prepared.impl_->nodes[slot].node.id);
        if(old!=absent && context_->impl_->states[old].numeric_stamp.stream_id.size()>
           destination.impl_->states[slot].stream_storage.size())return false;
    }
    return true;
}
Status GraphExecutor::shutdown() {
    if(context_ && context_->ready_task_queue() && !context_->ready_task_queue()->empty())return Status::would_block;
    running_=false;prepared_.reset();prepared_context_=nullptr;prepared_base_plan_=nullptr;
    context_.reset();plan_.reset();return Status::ok;
}
Status GraphExecutor::process_numeric_ports(domain::NodeId ingress,domain::PortId port,const signal_contracts::DataFrameView& frame,DeliveryStamp stamp,NumericRuntimeCallbacks cb) noexcept {
    if(!running_ || !plan_ || !context_)return signal_contracts::Status::unavailable;
    return plan_->process_numeric_ports(ingress,port,frame,*context_,stamp,cb);
}
Status GraphExecutor::process_clock(domain::NodeId clock_node,const signal_contracts::FrameStamp& event,DeliveryStamp stamp,NumericRuntimeCallbacks callbacks) noexcept {
    if(!running_ || !plan_ || !context_)return signal_contracts::Status::unavailable;
    return plan_->process_clock(clock_node,event,*context_,stamp,callbacks);
}
Status GraphExecutor::commit_ready_tasks(DeliveryStamp stamp,NumericRuntimeCallbacks callbacks) noexcept {
    return plan_ && context_?plan_->commit_ready_tasks(*context_,stamp,callbacks):Status::unavailable;
}
void GraphExecutor::cancel_ready_tasks() noexcept {
    if(plan_ && context_)plan_->cancel_ready_tasks(*context_);
}
std::optional<NodeStats> GraphExecutor::node_stats(domain::NodeId node) const noexcept {return plan_ && context_?plan_->node_stats(node,*context_):std::nullopt;}
std::optional<MixerInputStats> GraphExecutor::mixer_input_stats(domain::NodeId node,domain::PortId port) const noexcept {return plan_ && context_?plan_->mixer_input_stats(node,port,*context_):std::nullopt;}
Status GraphExecutor::advance_unavailable_source(domain::NodeId node,const signal_contracts::FrameStamp& event,DeliveryStamp delivery,NumericRuntimeCallbacks callbacks,domain::PortId port) noexcept {
    if(!running_ || !plan_ || !context_)return signal_contracts::Status::unavailable;
    return plan_->advance_unavailable_source(node,event,*context_,delivery,callbacks,port);
}

namespace {
namespace cf=graph_core::frames;
cf::PortFrame frame_event(const NumericPortFrameView& source) noexcept {
    return {source.graph_id,source.identity.node,source.identity.port,cf::Direction(source.direction),
        source.kind,cf::detail::own_contract(source.contract),cf::detail::own_view(source.frame),
        cf::Status(source.status),{source.delivery.graph_revision,source.delivery.epoch}};
}
struct FrameCallbacks {
    cf::Callbacks destination;
    static void output(void* raw,const NumericPortFrameView& source) {
        const auto& target=static_cast<FrameCallbacks*>(raw)->destination;
        target.output(target.user,frame_event(source));
    }
    static void sink(void* raw,const NumericPortFrameView& source) {
        const auto& target=static_cast<FrameCallbacks*>(raw)->destination;
        target.sink_input(target.user,frame_event(source));
    }
    static void history(void* raw,const NumericHistoryRowView& source) {
        const auto& target=static_cast<FrameCallbacks*>(raw)->destination;
        const auto& row=source.compact.row;
        const cf::HistoryRow event{cf::HistoryEvent(source.event),frame_event(source.endpoint),
            cf::detail::own_contract(source.history_contract),cf::detail::own_view(source.compact.frame),
            source.filled_count,source.capacity,source.accepted_row_ordinal,row.logical_row,row.physical_row,
            row.filled_rows,row.capacity,row.history,row.mask_present,row.silenced,cf::detail::own_axis(row.time_axis),
            row.time_coordinate,row.selected_mask};
        target.history(target.user,event);
    }
    NumericRuntimeCallbacks runtime() noexcept {
        return {destination.output?output:nullptr,destination.sink_input?sink:nullptr,
            destination.history?history:nullptr,this};
    }
};
DeliveryStamp delivery_stamp(cf::Delivery stamp) noexcept {return {stamp.graph_revision,stamp.epoch};}
}
graph_core::frames::Status GraphExecutor::process_frame(NodeId node,PortId port,const cf::View& source,
    cf::Delivery stamp,cf::Callbacks callbacks) noexcept {
    std::array<PlaneLayout,128> layout;
    cf::detail::WireView frame;
    const auto mapped=frame.assign(source,layout);
    if(mapped!=Status::ok)return cf::Status(mapped);
    FrameCallbacks bridge{callbacks};
    return cf::Status(process_numeric_ports(node,port,frame.frame,delivery_stamp(stamp),bridge.runtime()));
}
graph_core::frames::Status GraphExecutor::process_owned_frame(NodeId node,const cf::OwnedFrame& frame,
    cf::Delivery stamp,cf::Callbacks callbacks,std::optional<std::uint64_t> ordinal,
    std::shared_ptr<const void> owner,std::optional<std::uint64_t> filled) noexcept {
    FrameCallbacks bridge{callbacks};
    return cf::Status(process_numeric_owned_ports(node,cf::InternalFrameAccess::storage(frame),delivery_stamp(stamp),
        bridge.runtime(),ordinal,std::move(owner),filled));
}
graph_core::frames::Status GraphExecutor::process_frame_clock(NodeId node,const cf::Stamp& stamp,
    cf::Delivery delivery,cf::Callbacks callbacks) noexcept {
    FrameCallbacks bridge{callbacks};
    return cf::Status(process_clock(node,cf::detail::wire_stamp(stamp),delivery_stamp(delivery),bridge.runtime()));
}
graph_core::frames::Status GraphExecutor::advance_missing_frame(NodeId node,const cf::Stamp& stamp,
    cf::Delivery delivery,cf::Callbacks callbacks) noexcept {
    FrameCallbacks bridge{callbacks};
    return cf::Status(advance_unavailable_source(node,cf::detail::wire_stamp(stamp),delivery_stamp(delivery),
        bridge.runtime()));
}
graph_core::frames::Status GraphExecutor::commit_frames(cf::Delivery stamp,cf::Callbacks callbacks) noexcept {
    FrameCallbacks bridge{callbacks};
    return cf::Status(commit_ready_tasks(delivery_stamp(stamp),bridge.runtime()));
}
graph_core::frames::Status GraphExecutor::history_frame(NodeId node,PortId port,cf::View& view,
    std::uint64_t* filled,std::uint64_t* ordinal) const noexcept {
    if(!plan_ || !context_)return cf::Status::unavailable;
    DataFrameView output;
    output.stamp.available=false;
    const auto result=plan_->history(node,port,*context_,output,filled,ordinal);
    if(result==Status::ok || result==Status::unavailable)view=cf::detail::own_view(output);
    return cf::Status(result);
}

} // namespace dataflow_runtime

namespace graph_core::frames {
DataContract describe(const domain::OwnedProcessingContract& contract) noexcept {
    return detail::own_contract(contract.view());
}
Limits frame_limits(const domain::ProcessingAdmissionLimits& limits) noexcept {
    return detail::own_limits(limits.frame);
}
Status own_contract(const DataContract& value,const Limits& limits,std::size_t max_owned_bytes,
                    domain::OwnedProcessingContract& output) noexcept {
    return Status(domain::own_processing_contract(detail::wire_contract(value),detail::wire_limits(limits),
        max_owned_bytes,output));
}
}
