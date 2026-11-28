#include "numeric_engine_delivery.h"
#include <pipeline/session_frame_access.h>
#include <algorithm>

namespace pipeline::numeric_engine_detail {
namespace {
std::size_t payload_bytes(const frames::View& view) noexcept {
    const auto* numeric=std::get_if<frames::NumericView>(&view.payload);
    return numeric?numeric->storage.size():std::get<frames::StructuredView>(view.payload).bytes.size();
}
frames::Pool& projection_pool(DeliveryHub::ProjectionSlot& slot,std::size_t bytes) noexcept {
    return bytes>DeliveryArena::payload_bytes?slot.state->large->pool:slot.state->small->pool;
}
void before_projection(DeliveryHub::ProjectionSlot& slot,std::size_t bytes) noexcept {
    const auto& hooks=slot.state->hooks;if(hooks.before_copy)hooks.before_copy(hooks.user,bytes);
    slot.state->copies.fetch_add(1,std::memory_order_relaxed);
}
void after_projection(DeliveryHub::ProjectionSlot& slot,std::size_t bytes,frames::Status status) noexcept {
    const auto& hooks=slot.state->hooks;if(hooks.after_copy)hooks.after_copy(hooks.user,bytes,status);
}
bool compact_copy(const frames::View& frame) noexcept {
    const auto* numeric=std::get_if<frames::NumericView>(&frame.payload);
    if(!numeric || !numeric->contract)return false;
    // Bound both the frame validation and every copy before doing either on the owner.
    constexpr frames::Limits compact_limits{8,256,256,1024,256,256};
    frames::RetentionRequirements required;
    return frames::retention_requirements(frame,compact_limits,required)==frames::Status::ok;
}
DeliveredNumericHistoryRow unavailable_row(const DeliveredNumericHistoryRow& row,frames::Status status) {
    DeliveredNumericHistoryRow marker;
    marker.event=NumericHistoryEvent::Unavailable;
    marker.compact={row.compact.context,row.compact.delivery,{},SessionStatus(status)};
    marker.capacity=row.capacity;marker.filled_count=row.filled_count;marker.accepted_row_ordinal=row.accepted_row_ordinal;
    return marker;
}
}
void DeliveryHub::bind_projection(ProjectionSlot& slot,ContextIterator found,const frames::PortFrame& source,bool row) {
    slot.context=found->second;slot.generation=delivery_generation;slot.row=row;
    slot.delivery={source.delivery.graph_revision,source.delivery.epoch};slot.result=DeliveredNumericFrame{};
    slot.preview=std::binary_search(subscriptions.begin(),subscriptions.end(),found->first);slot.tap=tap_selected(found->first);
    slot.gap_version=delivery_gaps.find(found->first)->second.version;
}
DeliveryHub::ProjectionSlot* DeliveryHub::claim_projection(ContextIterator found,const frames::PortFrame& source,bool row) {
    const auto free=std::find_if(projections->entries.begin(),projections->entries.end(),[](const auto& slot){return !slot.active;});
    if(free==projections->entries.end())return nullptr;
    auto& slot=*free;slot.active=true;bind_projection(slot,found,source,row);return &slot;
}
void DeliveryHub::publish_frame(ContextIterator found,const frames::PortFrame& source) {
    if(!compact_copy(source.frame) || projection_pending(found->first)){defer_frame(found,source);return;}
    ProjectionSlot slot;bind_projection(slot,found,source,false);
    publish_inline_frame(slot,source);
}
void DeliveryHub::publish_inline_frame(ProjectionSlot& slot,const frames::PortFrame& source) {
    DeliveredNumericFrame result;
    if(slot.preview)queue_inline_preview(slot,source,result);
    const auto found=contexts.find(slot.context->endpoint);
    if(slot.tap){
        auto tap=retain_inline_frame(slot,source,arena->pool);
        if(!slot.preview || (tap.frame && !result.frame))result=tap;
        queue_tap_frame(found,std::move(tap));
    }
    const auto cached=latest_matrices.find(found->first);
    if(cached!=latest_matrices.end())cached->second=result;
    acknowledge_projection_gap(slot,result.frame && result.status==SessionStatus::ok);
}
DeliveredNumericFrame DeliveryHub::retain_inline_frame(const ProjectionSlot& slot,const frames::PortFrame& source,frames::Pool& pool) {
    DeliveredNumericFrame result;
    const auto status=retain_numeric_delivery(slot.context,slot.delivery,source.frame,source.status,pool,result);
    if(status!=frames::Status::ok)result={slot.context,slot.delivery,{},SessionStatus(status)};
    else if(result.frame && projection_gap(slot))result.frame=result.frame.with_discontinuity();
    return result;
}
void DeliveryHub::queue_inline_preview(ProjectionSlot& slot,const frames::PortFrame& source,DeliveredNumericFrame& result) {
    auto stamp=source.frame.stamp;stamp.discontinuity|=projection_gap(slot);
    coalesce_preview_frames(slot.context->endpoint,stamp,source.status);
    if(previews.size()==128)previews.pop();
    result=retain_inline_frame(slot,source,preview_arena->pool);
    if(!result.frame)coalesce_preview_frames(slot.context->endpoint,{},frames::Status(result.status));
    previews.push(result);schedule_preview_locked();
}
void DeliveryHub::publish_history(ContextIterator found,const frames::HistoryRow& source) {
    const bool compact=source.event!=frames::HistoryEvent::Row || compact_copy(source.compact);
    if(!compact || projection_pending(found->first)){defer_history(found,source);return;}
    ProjectionSlot slot;bind_projection(slot,found,source.endpoint,true);
    publish_inline_history(slot,source);
}
void DeliveryHub::publish_inline_history(ProjectionSlot& slot,const frames::HistoryRow& source) {
    const auto found=contexts.find(slot.context->endpoint);
    bool retained=false;
    const auto retain=[&](frames::Pool& pool){
        auto row=retain_inline_history(slot,source,pool);
        retained|=row.compact.frame && row.compact.status==SessionStatus::ok;
        return row;
    };
    if(slot.preview)queue_preview_row(retain(preview_arena->pool));
    if(slot.tap)queue_tap_row(found,retain(arena->pool));
    acknowledge_projection_gap(slot,retained);
}
DeliveredNumericHistoryRow DeliveryHub::retain_inline_history(const ProjectionSlot& slot,const frames::HistoryRow& source,frames::Pool& pool) {
    DeliveredNumericHistoryRow row;
    const auto status=retain_numeric_history_row(slot.context,slot.delivery,history_event(source.event),source,pool,row);
    if(status!=frames::Status::ok){
        row.compact={slot.context,slot.delivery,{},SessionStatus(status)};
        row.event=NumericHistoryEvent::Unavailable;
        row.capacity=source.capacity;
        row.filled_count=source.filled_count;
        row.accepted_row_ordinal=source.accepted_row_ordinal;
    }else if(row.compact.frame && projection_gap(slot))row.compact.frame=row.compact.frame.with_discontinuity();
    return row;
}
void DeliveryHub::defer_frame(ContextIterator found,const frames::PortFrame& source) {
    auto* slot=claim_projection(found,source,false);
    if(!slot){projection_drop(found,source,frames::Status::would_block);return;}
    frames::ProjectionRequest request;request.source=source;request.user=slot;request.lifetime=projections;
    request.frame=project_frame;request.completed=projection_finished;
    const auto status=execution.executor.defer_projection(request);
    if(status!=frames::Status::ok){projection_drop(found,source,status);projection_finished(slot,{status,frames::ProjectionDisposition::Discard});}
}
void DeliveryHub::defer_history(ContextIterator found,const frames::HistoryRow& source) {
    auto* slot=claim_projection(found,source.endpoint,true);
    if(!slot){history_projection_drop(found,source);return;}
    slot->capacity=source.capacity;slot->filled=source.filled_count;slot->ordinal=source.accepted_row_ordinal;
    frames::ProjectionRequest request;request.source=source;request.user=slot;request.lifetime=projections;
    request.history=project_history;request.completed=projection_finished;
    const auto status=execution.executor.defer_projection(request);
    if(status!=frames::Status::ok){history_projection_drop(found,source);projection_finished(slot,{status,frames::ProjectionDisposition::Discard});}
}
frames::Status DeliveryHub::project_frame(void* user,const frames::PortFrame& source) noexcept {
    auto& slot=*static_cast<ProjectionSlot*>(user);const auto bytes=payload_bytes(source.frame);before_projection(slot,bytes);
    DeliveredNumericFrame result;
    const auto status=retain_numeric_delivery(slot.context,slot.delivery,source.frame,source.status,projection_pool(slot,bytes),result);
    slot.result=std::move(result);after_projection(slot,bytes,status);return status;
}
frames::Status DeliveryHub::project_history(void* user,const frames::HistoryRow& source) noexcept {
    auto& slot=*static_cast<ProjectionSlot*>(user);const auto bytes=payload_bytes(source.compact);before_projection(slot,bytes);
    DeliveredNumericHistoryRow result;
    const auto status=retain_numeric_history_row(slot.context,slot.delivery,history_event(source.event),source,projection_pool(slot,bytes),result);
    slot.result=std::move(result);after_projection(slot,bytes,status);return status;
}
void DeliveryHub::projection_finished(void* user,frames::ProjectionResult result) noexcept {
    auto& slot=*static_cast<ProjectionSlot*>(user);
    if(result.disposition==frames::ProjectionDisposition::Discard){
        slot.state->completed.fetch_add(1,std::memory_order_relaxed);
        release_projection(slot);return;
    }
    slot.hub->finish_projection(slot,result.status);
}
void DeliveryHub::finish_projection(ProjectionSlot& slot,frames::Status status) {
    projections->completed.fetch_add(1,std::memory_order_relaxed);
    const bool valid=projection_current(slot);
    if(valid && status!=frames::Status::ok)record_projection_drop(contexts.find(slot.context->endpoint));
    if(valid && slot.row)finish_projected_row(slot,status);
    else if(valid){
        auto frame=status==frames::Status::ok?std::move(std::get<DeliveredNumericFrame>(slot.result)):DeliveredNumericFrame{slot.context,slot.delivery,{},SessionStatus(status)};
        share_projected_frame(slot,std::move(frame));
    }
    release_projection(slot);
}
bool DeliveryHub::projection_current(const ProjectionSlot& slot) const {
    const auto current=contexts.find(slot.context->endpoint);const auto gap=delivery_gaps.find(slot.context->endpoint);
    // Admission loss establishes a newer observation barrier even when Core
    // never accepted a projection promise for that publication.
    return slot.generation==delivery_generation && current!=contexts.end() && current->second==slot.context &&
        gap!=delivery_gaps.end() && gap->second.version==slot.gap_version;
}
bool DeliveryHub::projection_gap(const ProjectionSlot& slot) const {
    const auto gap=delivery_gaps.find(slot.context->endpoint);
    return gap!=delivery_gaps.end() && gap->second.pending && gap->second.version==slot.gap_version;
}
void DeliveryHub::release_projection(ProjectionSlot& slot) {
    slot.result=DeliveredNumericFrame{};slot.context.reset();slot.active=false;
}
void DeliveryHub::finish_projected_row(ProjectionSlot& slot,frames::Status status) {
    auto row=status==frames::Status::ok?std::move(std::get<DeliveredNumericHistoryRow>(slot.result)):DeliveredNumericHistoryRow{};
    if(status!=frames::Status::ok){
        row.event=NumericHistoryEvent::Unavailable;row.compact={slot.context,slot.delivery,{},SessionStatus(status)};
        row.capacity=slot.capacity;row.filled_count=slot.filled;row.accepted_row_ordinal=slot.ordinal;
    }
    share_projected_row(slot,std::move(row));
}
void DeliveryHub::acknowledge_projection_gap(const ProjectionSlot& slot,bool successful) {
    const auto gap=delivery_gaps.find(slot.context->endpoint);
    if(successful && gap!=delivery_gaps.end() && gap->second.version==slot.gap_version)gap->second.pending=false;
}
bool DeliveryHub::projection_pending(const EndpointIdentity& endpoint) const {
    return std::any_of(projections->entries.begin(),projections->entries.end(),[&](const auto& slot){return slot.active && slot.context->endpoint==endpoint;});
}
void DeliveryHub::share_projected_frame(ProjectionSlot& slot,DeliveredNumericFrame frame) {
    const auto found=contexts.find(slot.context->endpoint);const auto cached=latest_matrices.find(found->first);
    if(frame.frame && projection_gap(slot))frame.frame=frame.frame.with_discontinuity();
    if(cached!=latest_matrices.end())cached->second=frame;
    if(slot.preview && std::binary_search(subscriptions.begin(),subscriptions.end(),found->first)){
        coalesce_preview_frames(found->first,frame.frame?FrameLeaseAccess::lease(frame.frame).view().stamp:frames::Stamp{},frames::Status(frame.status));
        if(previews.size()==128)previews.pop();previews.push(frame);schedule_preview_locked();
    }
    acknowledge_projection_gap(slot,frame.frame && frame.status==SessionStatus::ok);
    if(slot.tap && tap_selected(found->first))queue_tap_frame(found,std::move(frame));
}
void DeliveryHub::share_projected_row(ProjectionSlot& slot,DeliveredNumericHistoryRow row) {
    const auto found=contexts.find(slot.context->endpoint);
    if(row.compact.frame && projection_gap(slot))row.compact.frame=row.compact.frame.with_discontinuity();
    acknowledge_projection_gap(slot,row.compact.frame && row.compact.status==SessionStatus::ok);
    if(slot.preview && std::binary_search(subscriptions.begin(),subscriptions.end(),found->first))queue_preview_row(row);
    if(slot.tap && tap_selected(found->first))queue_tap_row(found,std::move(row));
}
void DeliveryHub::queue_tap_frame(ContextIterator found,DeliveredNumericFrame frame) {
    auto& gap=delivery_gaps.find(found->first)->second.tap_pending;
    const bool recovered=frame.frame && frame.status==SessionStatus::ok;
    const bool pool_loss=frame.status==SessionStatus::exhausted;
    if(recovered && gap)frame.frame=frame.frame.with_discontinuity();
    const bool queued=frames.size()<128 && queued_tap_frames(found->first)<tap_queue_depth && frames.push(std::move(frame));
    if(!queued || pool_loss)record_transport_drop(found);
    else if(recovered)gap=false;
}
void DeliveryHub::queue_tap_row(ContextIterator found,DeliveredNumericHistoryRow row) {
    auto& gap=delivery_gaps.find(found->first)->second.tap_pending;
    const bool recovered=row.compact.frame && row.compact.status==SessionStatus::ok;
    const bool pool_loss=row.compact.status==SessionStatus::exhausted;
    if(recovered && gap)row.compact.frame=row.compact.frame.with_discontinuity();
    if(!rows.push(std::move(row)) || pool_loss){++transport_row_drops;gap=true;}
    else if(recovered)gap=false;
}
void DeliveryHub::queue_preview_row(const DeliveredNumericHistoryRow& row) {
    if(preview_rows.size()<128)preview_rows.push(row);
    else{
        ++preview_row_drops;preview_rows.pop();
        preview_rows.push(unavailable_row(row,frames::Status::exhausted));
    }
    schedule_preview_locked();
}
void DeliveryHub::record_projection_drop(ContextIterator found) {
    projections->dropped.fetch_add(1,std::memory_order_relaxed);
    auto& gap=delivery_gaps.find(found->first)->second;
    gap.pending=true;++gap.version;
}
void DeliveryHub::projection_drop(ContextIterator found,const frames::PortFrame& source,frames::Status) {
    record_projection_drop(found);
    ProjectionSlot slot;bind_projection(slot,found,source,false);
    share_projected_frame(slot,{found->second,slot.delivery,{},SessionStatus::unavailable});
}
void DeliveryHub::history_projection_drop(ContextIterator found,const frames::HistoryRow& source) {
    record_projection_drop(found);
    ProjectionSlot slot;bind_projection(slot,found,source.endpoint,true);
    DeliveredNumericHistoryRow marker;marker.event=NumericHistoryEvent::Unavailable;
    marker.compact={found->second,slot.delivery,{},SessionStatus::unavailable};
    marker.capacity=source.capacity;marker.filled_count=source.filled_count;marker.accepted_row_ordinal=source.accepted_row_ordinal;
    share_projected_row(slot,std::move(marker));
}
}
