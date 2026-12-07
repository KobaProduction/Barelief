#include "graph_tasks.h"
#include <graph_core/detail/frame_bridge.h>
#include <algorithm>

namespace dataflow_runtime::detail {
namespace {
namespace frames=graph_core::frames;
const frames::PortFrame& endpoint(const frames::ProjectionRequest& request) noexcept {
    if(const auto* frame=std::get_if<frames::PortFrame>(&request.source))return *frame;
    return std::get<frames::HistoryRow>(request.source).endpoint;
}
bool valid_projector(const frames::ProjectionRequest& request) noexcept {
    if((endpoint(request).publication.kind==frames::PublicationKind::History)!=std::holds_alternative<frames::HistoryRow>(request.source))return false;
    return request.lifetime && request.completed &&
        (std::holds_alternative<frames::PortFrame>(request.source)?bool(request.frame):bool(request.history));
}
ReadyTaskIdentity projection_identity(const frames::ProjectionRequest& request,std::uint64_t ticket,std::size_t slot) noexcept {
    const auto& source=endpoint(request);ReadyTaskIdentity identity;
    identity.output_port=source.port;
    identity.ticket=ticket;identity.stamp=frames::detail::wire_stamp(source.frame.stamp);
    identity.delivery_revision=source.delivery.graph_revision;identity.delivery_epoch=source.delivery.epoch;
    identity.causal_ticket=source.causal_ticket;identity.causal_frame=frames::detail::wire_stamp(source.causal_frame);
    identity.workspace=(UINT64_C(1)<<63)|(slot+1);return identity;
}
const DataFrameView& captured_frame(const GraphTask& parent,const frames::PublicationToken& token) noexcept {
    return token.kind==frames::PublicationKind::Sink?parent.sinks[token.index].frame:
        parent.outputs[parent.output_order[token.index]].frame.view();
}
void own_projection_source(GraphProjection& projection,const GraphTask& parent,frames::PublicationToken token) noexcept {
    auto* row=std::get_if<frames::HistoryRow>(&projection.request.source);
    projection.reads_publication=projection.borrows_input=false;
    if(!row) {
        // Synchronous callbacks can see the caller's original layout. The
        // worker receives only the canonical, leased frame behind the token.
        auto& frame=std::get<frames::PortFrame>(projection.request.source);
        const auto& captured=captured_frame(parent,token);
        const auto* numeric=std::get_if<NumericView>(&captured.payload);
        projection.reads_publication=captured.stamp.available && numeric && numeric->ring.capacity;
        frame.frame=frames::detail::own_view(captured);
        projection.borrows_input=token.kind==frames::PublicationKind::Sink && parent.sink_borrows_input(token.index);
        return;
    }
    // The endpoint identifies the History and its stamp. Only the compact
    // record is transferred to a projector; the endpoint ring is live.
    const auto& record=parent.histories[token.index].event;
    row->history_contract=frames::detail::own_contract(record.history_contract);
    row->endpoint.frame={frames::detail::own_stamp(record.endpoint.frame.stamp),frames::NumericView{}};
    row->compact=frames::detail::own_view(record.compact.frame);
    row->time_coordinate=record.compact.row.time_coordinate;
    row->selected_mask=record.compact.row.selected_mask;
    row->storage=record.storage;
}
}
TaskResult GraphProjection::compute(void* raw) noexcept {
    auto& projection=*static_cast<GraphProjection*>(raw);auto& request=projection.request;
    const auto status=std::holds_alternative<frames::PortFrame>(request.source)?
        request.frame(request.user,std::get<frames::PortFrame>(request.source)):
        request.history(request.user,std::get<frames::HistoryRow>(request.source));
    return {status==frames::Status::ok?TaskTerminal::Succeeded:TaskTerminal::Failed,Status(status)};
}
void GraphTasks::begin_publication(GraphTask& task,std::size_t index,frames::PublicationKind kind) noexcept {
    publication_={task.slot,index,task.execution_ticket,kind,work_};
    publication_scope_=PublicationScope::Port;
}
void GraphTasks::end_publication() noexcept {publication_={};publication_scope_=PublicationScope::None;}
frames::Status GraphTasks::defer_projection(const frames::ProjectionRequest& request) noexcept {
    const auto& source=endpoint(request);const auto token=source.publication;
    if(!servicing_ || publication_scope_!=PublicationScope::Port || !token.generation || token!=publication_ || token.slot>=work_->tasks.size() || !valid_projector(request))return frames::Status::invalid_argument;
    const auto free=events_->projection_actions.front(FreeProjection);
    if(free==absent)return frames::Status::would_block;
    if(invocation_==UINT64_MAX)return frames::Status::exhausted;
    return submit_projection(work_->projections[free],request,free);
}
void GraphTasks::reserve_projection_parent(GraphProjection& projection,const frames::ProjectionRequest& request) noexcept {
    const auto token=endpoint(request).publication;
    auto& parent=work_->tasks[token.slot];
    projection.request=request;projection.parent=token.slot;capture_projection_origin(projection,parent);
    own_projection_source(projection,parent,token);
    projection.parent_output=token.kind==frames::PublicationKind::Output?
        retain_output_read(parent,parent.outputs[parent.output_order[token.index]]):absent;
    link_reader(parent);
    if(projection.reads_publication)++parent.pending_inputs;
    if(projection.borrows_input)++parent.deferred_input_readers;
    ++active_projections_;
}
frames::Status GraphTasks::submit_projection(GraphProjection& projection,const frames::ProjectionRequest& request,std::size_t slot) noexcept {
    events_->projection_actions.erase(slot);projection.slot=slot;
    reserve_projection_parent(projection,request);
    projection.endpoint_group=projection_endpoint(projection);
    events_->projection_ports.push(projection.endpoint_group,slot);
    const auto identity=projection_identity(request,++invocation_,slot);
    projection.order=identity.ticket;
    const auto submitted=scheduler_->submit({identity,nodes_.size()*3+writer_count_+slot,GraphProjection::compute,&projection,work_,{}});
    if(submitted.admission==TaskAdmission::Accepted){projection.ticket=submitted.ticket;stats_.peak_projections=std::max(stats_.peak_projections,active_projections_);return frames::Status::ok;}
    projection.request={};release_projection_parent(projection);recycle_projection(projection);
    return submitted.admission==TaskAdmission::Rejected?frames::Status::exhausted:frames::Status::would_block;
}
void GraphTasks::capture_projection_origin(GraphProjection& projection,const GraphTask& parent) noexcept {
    projection.active=true;projection.acknowledged=projection.cancelled=false;
    const auto& root=ingress_roots_[parent.root];
    projection.source=root.node;projection.source_port=root.ingress_port;
    projection.lineage=root.lineage;projection.lineage_known=root.lineage_known;projection.clock_lineage=root.clock_lineage;
    const auto& event=endpoint(projection.request);
    projection.graph_id=event.graph_id;projection.node=event.node;projection.port=event.port;projection.direction=event.direction;
    projection.delivery={event.delivery.graph_revision,event.delivery.epoch};
}
bool GraphTasks::projection_lineage_current(const GraphProjection& projection) const noexcept {
    const auto node=projection.source;const auto port=projection.source_port;
    if(node>=nodes_.size())return false;
    const bool known=projection.clock_lineage?clock_valid_[node]!=0:accepted_valid_[node][port]!=0;
    if(projection.lineage_known!=known)return false;
    if(!known)return true;
    const auto& current=projection.clock_lineage?clocks_[node]:accepted_[node][port];const auto& before=projection.lineage;
    return current.producer_epoch==before.producer_epoch && current.generation==before.generation &&
        current.epoch==before.epoch && current.graph_revision==before.graph_revision;
}
bool GraphTasks::discard_projection(const GraphProjection& projection) const noexcept {
    return projection.cancelled || projection.delivery.graph_revision!=current_.graph_revision ||
        projection.delivery.epoch!=current_.epoch || !projection_lineage_current(projection);
}
void GraphTasks::release_projection_parent(const GraphProjection& projection) noexcept {
    auto& parent=work_->tasks[projection.parent];
    if(projection.borrows_input)--parent.deferred_input_readers;
    release_output_read(parent,projection.parent_output);
    release_unused_input(parent);
    release_reader(parent,projection.reads_publication);
}
void GraphTasks::finish_projection(GraphProjection& projection,const TaskAcknowledgement& acknowledgement) noexcept {
    projection.cancelled|=acknowledgement.result.terminal==TaskTerminal::Cancelled;
    projection.status=acknowledgement.result.status;projection.acknowledged=true;
    release_projection_parent(projection);projection.parent=absent;
    projection.request.source=frames::PortFrame{};projection.ticket.reset();
    events_->projection_actions.push(PublishProjection,projection.slot);
}
std::size_t GraphTasks::projection_endpoint(const GraphProjection& projection) noexcept {
    std::size_t free=absent;
    for(std::size_t at=0;at<events_->projection_endpoints.size();++at) {
        if(events_->projection_ports.empty(at)){if(free==absent)free=at;continue;}
        const auto& key=events_->projection_endpoints[at];
        if(key.node==projection.node && key.port==projection.port && key.direction==projection.direction)return at;
    }
    events_->projection_endpoints[free]={projection.node,projection.port,projection.direction};
    return free;
}
std::size_t GraphTasks::projection_blocker(const GraphProjection& projection) const noexcept {
    if(discard_projection(projection))return absent;
    for(auto slot=events_->projection_ports.front(projection.endpoint_group);slot!=projection.slot;slot=events_->projection_ports.next(slot))
        if(!discard_projection(work_->projections[slot]))return slot;
    return absent;
}
bool GraphTasks::ready_projection() const noexcept {
    return !events_->projection_actions.empty(PublishProjection);
}
void GraphTasks::publish_projection(GraphProjection& projection) noexcept {
    auto& request=projection.request;
    const auto result=discard_projection(projection)?frames::ProjectionResult{frames::Status::disconnected,frames::ProjectionDisposition::Discard}:
        frames::ProjectionResult{frames::Status(projection.status),frames::ProjectionDisposition::Publish};
    const auto completed=request.completed;const auto user=request.user;
    auto lifetime=std::move(request.lifetime);
    request={};projection.ticket.reset();
    completed(user,result);
    recycle_projection(projection);
}
void GraphTasks::recycle_projection(GraphProjection& projection) noexcept {
    events_->projection_ports.erase(projection.slot);
    projection.active=false;--active_projections_;
    wake_projection(projection.slot);
    events_->projection_actions.push(FreeProjection,projection.slot);
}
void GraphTasks::wake_projection(std::size_t predecessor) noexcept {
    for(auto slot=events_->projection_actions.pop(ProjectionWait+predecessor);slot!=absent;
        slot=events_->projection_actions.pop(ProjectionWait+predecessor))
        events_->projection_actions.push(PublishProjection,slot);
}
void GraphTasks::wake_projection_lineage(std::size_t source) noexcept {
    for(const auto& projection:work_->projections) {
        if(!projection.active || projection.source!=source || !discard_projection(projection))continue;
        wake_projection(projection.slot);
        if(projection.acknowledged)events_->projection_actions.push(PublishProjection,projection.slot);
    }
}
void GraphTasks::publish_projections() noexcept {
    for(std::size_t budget=32;budget;--budget) {
        const auto slot=events_->projection_actions.pop(PublishProjection);if(slot==absent)break;
        auto& projection=work_->projections[slot];
        const auto before=projection_blocker(projection);
        if(before==absent)publish_projection(projection);
        else events_->projection_actions.push(ProjectionWait+before,slot);
    }
}
void GraphTasks::cancel_projections() noexcept {
    for(auto& projection:work_->projections)if(projection.active) {
        projection.cancelled=true;if(projection.ticket)scheduler_->cancel(*projection.ticket);
        if(projection.acknowledged)events_->projection_actions.push(PublishProjection,projection.slot);
    }
}
}
