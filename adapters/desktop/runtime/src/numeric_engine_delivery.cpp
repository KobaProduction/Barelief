#include <pipeline/session_frame_access.h>
#include "numeric_engine_delivery.h"
#include <QMetaObject>
#include <QPointer>
#include <algorithm>
#include <limits>

namespace pipeline::numeric_engine_detail {
frames::Callbacks DeliveryHub::callbacks() noexcept {
    return {[](void* p,const auto& f){static_cast<DeliveryHub*>(p)->output(f);},
            [](void* p,const auto& f){static_cast<DeliveryHub*>(p)->output(f);},
            [](void* p,const auto& f){static_cast<DeliveryHub*>(p)->history(f);},this};
}
static std::uint64_t milliseconds_now() noexcept {return steady_ns()/1000000;}
DeliveryHub::DeliveryHub(ExecutionBoundary& boundary,NumericEngine::ProjectionHooks hooks):execution(boundary),owner(boundary.owner),mutex(boundary.mutex),state(boundary.state) {
    projections->small=arena;projections->large=history_snapshot_arena;projections->hooks=std::move(hooks);
    for(auto& slot:projections->entries){slot.hub=this;slot.state=projections.get();}
    configure_publication_timers();
}
void DeliveryHub::configure_publication_timers() {
    preview_timer.setTimerType(Qt::PreciseTimer);
    preview_timer.setSingleShot(true);preview_timer.setInterval(16);
    QObject::connect(&preview_timer,&QTimer::timeout,&owner,[this]{
        if(preview_timer_armed_ns)core::perf::duration(core::perf::Stage::NumericPreviewTimerWait,steady_ns()-preview_timer_armed_ns);
        dispatch_previews();
    });
    wled_timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&wled_timer,&QTimer::timeout,&owner,[this]{flush_wled();});
}
bool DeliveryHub::tap_selected(const EndpointIdentity& endpoint) const {
        for(const auto& [id,tap]:taps)if(tap.endpoints.empty() ||
            std::binary_search(tap.endpoints.begin(),tap.endpoints.end(),endpoint))return true;
        return false;
    }
bool DeliveryHub::selected(const EndpointIdentity& endpoint) const {
        return tap_selected(endpoint)||std::binary_search(subscriptions.begin(),subscriptions.end(),endpoint);
    }
void DeliveryHub::record_output_rate(const frames::PortFrame& frame) noexcept {
    if(frame.direction!=frames::Direction::Output || frame.status!=frames::Status::ok || !frame.frame.stamp.available)return;
    if(auto counter=output_rates.find(frame.node);counter!=output_rates.end())++counter->second.published;
}
void DeliveryHub::output(const frames::PortFrame& borrowed) {
        record_output_rate(borrowed);
        auto found=find_context(borrowed);
        if(found==contexts.end() || (!selected(found->first) &&
            !(borrowed.direction==frames::Direction::Input && wled_outputs.contains(borrowed.node))))return;
        core::perf::Scope selected_output_trace(core::perf::Stage::NumericSelectedOutput);
        // Both matrix and vector History publish compact row/lifecycle events through history().
        // Full ring snapshots remain available only through the explicit query boundary.
        // Explicit query_numeric remains the owning full-history snapshot boundary.
        if(const auto* numeric=std::get_if<frames::NumericView>(&borrowed.frame.payload);numeric && numeric->ring.capacity)return;
        auto cached=latest_matrices.find(found->first);
        // Release the prior shared slot before retaining its replacement. Pool
        // exhaustion stays bounded and cannot permanently pin all prior values.
        if(cached!=latest_matrices.end())cached->second={};
        update_wled_input(borrowed);
        if(selected(found->first))publish_frame(found,borrowed);
    }
DeliveryHub::ContextIterator DeliveryHub::find_context(const frames::PortFrame& borrowed) {
    return contexts.find(EndpointView{borrowed.graph_id,borrowed.node,pipeline::PortDirection(borrowed.direction),borrowed.port});
}
void DeliveryHub::update_wled_input(const frames::PortFrame& borrowed) {
    if(borrowed.direction!=frames::Direction::Input)return;
    const auto target=wled_outputs.find(borrowed.node);
    if(target==wled_outputs.end())return;
    if(borrowed.frame.stamp.available)target->second.policy.update_frame(borrowed.frame,milliseconds_now());
    else target->second.policy.unavailable();
}
std::size_t DeliveryHub::count_preview_matches(const EndpointIdentity& endpoint) {
    std::size_t matching=0;
    for(std::size_t i=0;i<previews.size();++i)
        if(const auto& old=previews[i];old.context && old.context->endpoint==endpoint)++matching;
    return matching;
}
bool DeliveryHub::discard_preview(const DeliveredNumericFrame& old,const EndpointIdentity& endpoint,
    const frames::Stamp& stamp,bool reset,std::size_t& matching,std::size_t depth) const {
    if(!old.context)return true;
    if(old.context->endpoint!=endpoint)return false;
    const auto prior=old.frame?FrameLeaseAccess::lease(old.frame).view().stamp:frames::Stamp{};
    const bool discard=reset || matching>=depth || prior.producer_epoch!=stamp.producer_epoch || prior.generation!=stamp.generation;
    --matching;
    return discard;
}
void DeliveryHub::coalesce_preview_frames(const EndpointIdentity& endpoint,const frames::Stamp& stamp,frames::Status status) {
    const auto depth=preview_depth_locked();
    auto matching=count_preview_matches(endpoint);
    const bool reset=status!=frames::Status::ok || !stamp.available || stamp.discontinuity;
    preview_coalesced+=previews.erase_if([&](const auto& old){return discard_preview(old,endpoint,stamp,reset,matching,depth);});
}
void DeliveryHub::record_transport_drop(ContextIterator found) {
    ++transport_frame_drops;
    delivery_gaps.find(found->first)->second.tap_pending=true;
}
void DeliveryHub::update_tap_budget() {
    std::size_t demanded=0;
    for(const auto& [endpoint,context]:contexts)if(tap_selected(endpoint))++demanded;
    // Keep half the bounded pool available for consumer-held frames and cached
    // outputs, including newly selected endpoints while the old FIFO drains.
    tap_queue_depth=std::max(std::size_t{1},(DeliveryArena::slot_count/2)/std::max(std::size_t{1},demanded));
}
std::size_t DeliveryHub::queued_tap_frames(const EndpointIdentity& endpoint) {
    std::size_t matching=0;
    const auto count=frames.size();
    for(std::size_t index=0;index<count;++index){
        auto queued=frames.pop();
        if(!queued)continue;
        if(queued->context && queued->context->endpoint==endpoint)++matching;
        frames.push(std::move(*queued));
    }
    return matching;
}
NumericHistoryEvent DeliveryHub::history_event(frames::HistoryEvent event) {
    switch(event){
    case frames::HistoryEvent::Row:return NumericHistoryEvent::Row;
    case frames::HistoryEvent::Empty:return NumericHistoryEvent::Empty;
    case frames::HistoryEvent::Reset:return NumericHistoryEvent::Reset;
    case frames::HistoryEvent::Unavailable:return NumericHistoryEvent::Unavailable;
    }
    return NumericHistoryEvent::Unavailable;
}
DeliveryHub::ContextIterator DeliveryHub::history_context(const frames::HistoryRow& borrowed) {
    return find_context(borrowed.endpoint);
}
void DeliveryHub::history(const frames::HistoryRow& borrowed) {
        auto found=history_context(borrowed);
        if(found==contexts.end())return;
        if(auto ordinal=history_ordinals.find(found->first);ordinal!=history_ordinals.end())ordinal->second=borrowed.accepted_row_ordinal;
        if(!selected(found->first))return;
        publish_history(found,borrowed);
    }
std::size_t DeliveryHub::preview_depth_locked() const {
        if(subscriptions.empty())return 1;
        return std::max(std::size_t{1},std::min({std::size_t{4},
            std::size_t(16/preview_interval_ms),std::size_t{64}/subscriptions.size()}));
    }
void DeliveryHub::normalize_previews_locked() {
        PreviewSlots queued;
        std::array<bool,128> keep{};
        const auto count=previews.size(),depth=preview_depth_locked();
        for(std::size_t i=0;i<count;++i)queued[i]=previews.pop();
        mark_latest_previews(queued,keep,count,depth,subscriptions);
        restore_previews(queued,keep,count);
    }
void DeliveryHub::mark_latest_previews(const PreviewSlots& queued,std::array<bool,128>& keep,
                                       std::size_t count,std::size_t depth,
                                       const std::vector<EndpointIdentity>& subscriptions) {
        for(std::size_t i=count;i-->0;){
            const auto& frame=queued[i];
            if(!frame || !frame->context)continue;
            const auto& endpoint=frame->context->endpoint;
            if(std::find(subscriptions.begin(),subscriptions.end(),endpoint)==subscriptions.end())continue;
            std::size_t later=0;
            for(std::size_t j=i+1;j<count;++j)
                if(keep[j] && queued[j]->context->endpoint==endpoint)++later;
            keep[i]=later<depth;
        }
    }
void DeliveryHub::restore_previews(PreviewSlots& queued,const std::array<bool,128>& keep,std::size_t count) {
        for(std::size_t i=0;i<count;++i){
            if(keep[i])previews.push(std::move(*queued[i]));else if(queued[i])++preview_coalesced;
        }
    }
void DeliveryHub::schedule_preview_locked() {
        if(preview_scheduled)return;
        preview_scheduled=true;
        const auto queued=steady_ns();
        QMetaObject::invokeMethod(&owner,[this,queued]{
            core::perf::duration(core::perf::Stage::NumericPreviewWake,steady_ns()-queued);
            dispatch_previews();
        },Qt::QueuedConnection);
    }
void DeliveryHub::dispatch_previews() {
        if(!begin_preview_flush())return;
        QPointer<NumericEngine> lifetime(&owner);
        drain_previews();
        if(!lifetime)return;
        std::lock_guard lock(mutex);
        preview_flushing=false;preview_scheduled=false;
        if(previews.size()||preview_rows.size())schedule_preview_locked();
    }
bool DeliveryHub::begin_preview_flush() {
    std::lock_guard lock(mutex);
    if(!preview_scheduled||preview_flushing)return false;
    if(!previews.size()&&!preview_rows.size()){preview_scheduled=false;return false;}
    const auto& hooks=projections->hooks;
    if(hooks.preview_ready && !hooks.preview_ready(hooks.user))return false;
    if(!preview_cadence_ready())return false;
    preview_flushing=true;
    return true;
}
bool DeliveryHub::preview_cadence_ready() {
    const auto now=steady_ns();
    const auto interval=std::uint64_t(preview_interval_ms)*1000000;
    const auto deadline=preview_last_flush_ns+interval;
    if(now<deadline){preview_timer_armed_ns=now;preview_timer.start(int((deadline-now+999999)/1000000));return false;}
    preview_last_flush_ns=preview_last_flush_ns && now<deadline+interval?deadline:now;
    return true;
}
void DeliveryHub::drain_previews() {
        core::perf::Scope preview_tick(core::perf::Stage::NumericPreviewTick);
        // Copies carry cancellation identity; unsubscribe invalidates already copied work.
        QPointer<NumericEngine> lifetime(&owner);
        drain_preview_frames(lifetime);
        if(lifetime)drain_preview_rows(lifetime);
    }
bool DeliveryHub::preview_subscribed(const NumericDeliveryContext* context,const DeliveryStamp& delivery) const {
    return context && delivery.epoch==state.epoch && delivery.graph_revision==state.graph_revision &&
        std::binary_search(subscriptions.begin(),subscriptions.end(),context->endpoint);
}
DeliveryHub::PreviewFrameDispatch DeliveryHub::pop_preview_frame(PreviewContexts& delivered,std::size_t& count) {
    std::lock_guard lock(mutex);
    PreviewFrameDispatch dispatch;
    dispatch.next=previews.pop();dispatch.generation=delivery_generation;
    if(!dispatch.next || !dispatch.next->context)return dispatch;
    const auto& endpoint=dispatch.next->context->endpoint;
    if(std::any_of(delivered.begin(),delivered.begin()+count,[&](const auto& context){return context->endpoint==endpoint;})){
        previews.push(std::move(*dispatch.next));dispatch.duplicate=true;return dispatch;
    }
    delivered[count++]=dispatch.next->context;
    if(preview_subscribed(dispatch.next->context.get(),dispatch.next->delivery))dispatch.handler={frame_handler,frame_active};
    return dispatch;
}
DeliveryHub::PreviewRowDispatch DeliveryHub::pop_preview_row() {
    std::lock_guard lock(mutex);
    PreviewRowDispatch dispatch;
    dispatch.next=preview_rows.pop();dispatch.generation=delivery_generation;
    if(dispatch.next && preview_subscribed(dispatch.next->compact.context.get(),dispatch.next->compact.delivery))
        dispatch.handler={history_handler,history_active};
    return dispatch;
}
bool DeliveryHub::dispatch_preview_frame(const PreviewFrameDispatch& dispatch,QPointer<NumericEngine> lifetime) {
        if(!delivery_current(dispatch.generation,dispatch.next->delivery))return false;
        if(dispatch.handler.callback && dispatch.handler.active->load(std::memory_order_acquire))(*dispatch.handler.callback)(*dispatch.next);
        if(!lifetime)return false;
        if(!generation_current(dispatch.generation))return false;
    return true;
}
void DeliveryHub::drain_preview_frames(QPointer<NumericEngine> lifetime) {
    PreviewContexts delivered;
    std::size_t delivered_count=0,frame_count=0;
    {std::lock_guard lock(mutex);frame_count=previews.size();}
    for(std::size_t index=0;index<frame_count;++index){
        auto dispatch=pop_preview_frame(delivered,delivered_count);
        if(dispatch.duplicate)continue;
        if(!dispatch.next)break;
        if(!dispatch_preview_frame(dispatch,lifetime))return;
    }
}
void DeliveryHub::drain_preview_rows(QPointer<NumericEngine> lifetime) {
    for(std::size_t index=0;index<128;++index){
        auto dispatch=pop_preview_row();
        if(!dispatch.next)break;
        if(!generation_current(dispatch.generation))break;
        if(dispatch.handler.callback && dispatch.handler.active->load(std::memory_order_acquire))(*dispatch.handler.callback)(*dispatch.next);
        if(!lifetime)return;
    }
}
void DeliveryHub::drain() {
        QPointer<NumericEngine> lifetime(&owner);
        drain_frames(lifetime);
        if(lifetime)drain_rows(lifetime);
    }
bool DeliveryHub::delivery_current(std::uint64_t generation,const DeliveryStamp& stamp) const {
    std::lock_guard lock(mutex);
    return generation==delivery_generation && stamp.epoch==state.epoch && stamp.graph_revision==state.graph_revision;
}
bool DeliveryHub::generation_current(std::uint64_t generation) const {
    std::lock_guard lock(mutex);
    return generation==delivery_generation;
}
std::size_t DeliveryHub::select_frame_callbacks(const DeliveredNumericFrame& next,FrameCallbacks& handlers) const {
    if(!next.context || next.delivery.epoch!=state.epoch || next.delivery.graph_revision!=state.graph_revision)return 0;
    std::size_t count=0;
    const auto& endpoint=next.context->endpoint;
    for(const auto& [id,tap]:taps)
        if(tap.frame && (tap.endpoints.empty() || std::binary_search(tap.endpoints.begin(),tap.endpoints.end(),endpoint)))
            handlers[count++]={tap.frame,tap.active};
    return count;
}
bool DeliveryHub::dispatch_frame_callbacks(const DeliveredNumericFrame& next,const FrameCallbacks& handlers,std::size_t count,std::uint64_t generation,QPointer<NumericEngine> lifetime) {
    for(std::size_t index=0;index<count;++index){
        if(!delivery_current(generation,next.delivery))break;
        if(handlers[index].active->load(std::memory_order_acquire))(*handlers[index].callback)(next);
        if(!lifetime)return false;
    }
    return true;
}
void DeliveryHub::drain_frames(QPointer<NumericEngine> lifetime) {
    for(std::size_t i=0;i<128;++i){
        std::optional<DeliveredNumericFrame> next;
        FrameCallbacks handlers;
        std::uint64_t generation=0;
        std::size_t count=0;
        {std::lock_guard lock(mutex);next=frames.pop();generation=delivery_generation;
            if(next)count=select_frame_callbacks(*next,handlers);
        }
        if(!next)break;
        if(!dispatch_frame_callbacks(*next,handlers,count,generation,lifetime))return;
    }
}
std::size_t DeliveryHub::select_row_callbacks(const DeliveredNumericHistoryRow& next,RowCallbacks& handlers) const {
    if(!next.compact.context || next.compact.delivery.epoch!=state.epoch || next.compact.delivery.graph_revision!=state.graph_revision)return 0;
    std::size_t count=0;
    const auto& endpoint=next.compact.context->endpoint;
    for(const auto& [id,tap]:taps)
        if(tap.history && (tap.endpoints.empty() || std::binary_search(tap.endpoints.begin(),tap.endpoints.end(),endpoint)))
            handlers[count++]={tap.history,tap.active};
    return count;
}
bool DeliveryHub::dispatch_row_callbacks(const DeliveredNumericHistoryRow& next,const RowCallbacks& handlers,std::size_t count,std::uint64_t generation,QPointer<NumericEngine> lifetime) {
    for(std::size_t index=0;index<count;++index){
        if(!delivery_current(generation,next.compact.delivery))break;
        if(handlers[index].active->load(std::memory_order_acquire))(*handlers[index].callback)(next);
        if(!lifetime)return false;
    }
    return true;
}
void DeliveryHub::drain_rows(QPointer<NumericEngine> lifetime) {
    for(std::size_t i=0;i<128;++i){
        std::optional<DeliveredNumericHistoryRow> next;
        RowCallbacks handlers;
        std::uint64_t generation=0;
        std::size_t count=0;
        {std::lock_guard lock(mutex);next=rows.pop();generation=delivery_generation;
            if(next)count=select_row_callbacks(*next,handlers);
        }
        if(!next)break;
        if(!dispatch_row_callbacks(*next,handlers,count,generation,lifetime))return;
    }
}
void DeliveryHub::flush_wled() {
        std::array<WledSend,512> pending;
        const auto count=collect_due_wled(pending);
        for(std::size_t i=0;i<count;++i)send_wled_packet(pending[i]);
    }
std::size_t DeliveryHub::collect_due_wled(std::array<WledSend,512>& pending) {
        std::size_t count=0;
        std::lock_guard lock(mutex);
        for(auto& [node,output]:wled_outputs) {
            if(count==pending.size())break;
            graph_core::WledDatagram packet;
            if(output.policy.take_due_packet(milliseconds_now(),packet)!=frames::Status::ok)continue;
            pending[count++]={node,output.socket,output.destination,output.interface,output.port,packet};
        }
        return count;
    }
void DeliveryHub::send_wled_packet(WledSend& output) {
        const bool bound=output.socket->state()!=QAbstractSocket::UnconnectedState ||
                         output.socket->bind(output.interface,quint16(0));
        const auto& bytes=output.packet.bytes;
        const bool sent=bound && output.socket->writeDatagram(reinterpret_cast<const char*>(bytes.data()),
            bytes.size(),output.destination,output.port)==qint64(bytes.size());
        std::lock_guard lock(mutex);const auto current=wled_outputs.find(output.node);
        if(current==wled_outputs.end() || current->second.socket!=output.socket)return;
        current->second.policy.note_send_result(sent);
        if(!sent)state.statuses[QStringLiteral("wled")]={State::Failed,output.socket->errorString(),state.revision};
    }
}
