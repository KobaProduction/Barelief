#include <control/numeric_desktop_host.h>
#include <desktop/processing_timer_policy.h>
#include <control/numeric_routing_adapter.h>
#include <control/numeric_remote_endpoint.h>
#include <control/numeric_control_server.h>
#include <pipeline/numeric_engine.h>
#include <aggregator/aggregator_client.h>
#include <core/performance.h>
#include <QThread>
#include <QPointer>
#include <QElapsedTimer>
#include <QTimer>
#include <QSemaphore>
#include <QUuid>
#include <mutex>
#include <algorithm>
#include <atomic>
#include <stdexcept>
namespace pipeline {
namespace {
void normalize_subscription(std::vector<EndpointIdentity>& endpoints) {
 std::sort(endpoints.begin(),endpoints.end());
 endpoints.erase(std::unique(endpoints.begin(),endpoints.end()),endpoints.end());
}
}
struct NumericDesktopHost::Impl {
 desktop::ProcessingTimerPolicy timer_policy;
 NumericDesktopHost& owner;QThread thread;QPointer<QObject> worker=new QObject;QSemaphore started;
 std::unique_ptr<EnginePort> endpoint;NumericEngine* local=nullptr;
 NumericRoutingAdapter* routing=nullptr;std::unique_ptr<AggregatorClient> registry;
 std::unique_ptr<NumericControlServer> server;
 mutable std::mutex mutex;EngineSnapshot cache;QString cached_network_warning;
 bool pending=false,draining=false,retired=false,snapshot_dirty=true;
 struct SubmittedRequest {quint64 endpoint_id=0,public_id=0;std::uint64_t handler_version=0;bool changes_graph=false;};
 std::size_t outstanding=0,pending_applies=0;
 std::array<SubmittedRequest,128> submitted{};quint64 next_public_id=0;
 struct ComputeCompletion {quint64 id=0;std::function<void(const EngineReply&)> callback;};
 std::array<ComputeCompletion,128> compute_completions;
 std::uint64_t data_generation=0;
 std::atomic<PortDeliveryMode> delivery_mode{PortDeliveryMode::Unsupported};
 struct QueuedReply {EngineReply reply;std::uint64_t handler_version;bool changes_graph;};
 NumericDeliveryMailbox<QueuedReply,128> replies;
 // GUI leases cannot exhaust the engine's128-slot arena and starve network
 // peers while drawing is paused. Preserve newest data and terminal markers.
 NumericDeliveryMailbox<DeliveredNumericFrame,32> frames;
 // Only endpoint service ages grow with subscription metadata, never frame
 // ownership. Prefer endpoints least recently offered to the GUI when a
 // producing cohort exceeds the fixed 32 owning slots.
 std::vector<std::uint64_t> preview_service_age;std::uint64_t preview_service_serial=0;
 struct HistoryNotice {DeliveredNumericHistoryRow row;std::uint64_t serial=0;};
 NumericDeliveryMailbox<HistoryNotice,8> histories;
 struct HistoryReadAge {std::uint64_t loss=0,notices=0;};
 struct HistorySnapshot {
  DeliveredNumericFrame frame;std::uint64_t ordinal,filled_count;bool explicit_history=true;
  bool latest=false;HistoryReadAge age;
 };
 NumericDeliveryMailbox<HistorySnapshot,8> history_snapshots;
 std::vector<EndpointIdentity> selected;
 bool selection_initialized=false;
 struct SubscriptionRequest {std::vector<EndpointIdentity> endpoints;SubscriptionRejection rejected;};
 struct SubscriptionFailure {SubscriptionRejection rejected;QString error;};
 struct RetiredSubscription {
  std::shared_ptr<SubscriptionRequest> request;
  std::optional<SubscriptionFailure> failure;
 };
 std::shared_ptr<SubscriptionRequest> requested_subscription;
 std::optional<SubscriptionFailure> subscription_failure;
 bool subscription_posted=false;
 struct ResumeBaseline {
  EndpointIdentity endpoint;std::uint64_t ordinal,producer_epoch,generation;
  std::optional<HistoryStorageRevision> storage;
 };
 std::vector<ResumeBaseline> resumed_ordinals;
 bool history_resync=false,resync_inflight=false,resync_all=false;quint64 resync_request=0;
 std::vector<EndpointIdentity> resync_endpoints;
 std::vector<EndpointIdentity> preview_snapshot_endpoints;
 struct HistoryRecovery {
  EndpointIdentity endpoint;DeliveryStamp delivery;
  std::uint64_t producer,generation,source_sequence,ordinal,serial,last_notice;
  std::optional<HistoryStorageRevision> storage;
  bool wait_for_row=false,ordered=false;
 };
 using RecoveryIterator=std::vector<HistoryRecovery>::iterator;
 std::vector<HistoryRecovery> history_recoveries;
 std::vector<std::optional<HistoryStorageRevision>> history_storage_frontiers;
 std::uint64_t history_notice_serial=0;
 struct LocalSnapshotQuery {
  std::vector<EndpointIdentity> endpoints;std::uint64_t generation;NumericEngine::QueryIdentity identity;
  bool latest=false;std::size_t next=0;bool waiting_for_compute=false;std::optional<HistoryReadAge> age;
 };
 std::uint64_t next_local_snapshot=0;
 std::shared_ptr<LocalSnapshotQuery> local_query;bool local_query_ready=false;
 std::uint64_t resumed_generation=0;
 std::uint64_t snapshot_generation=0,reply_generation=0,frame_generation=0,history_generation=0;
 std::function<void(EngineSnapshot)> snapshot_handler;std::function<void(EngineReply)> reply_handler;
 std::function<void(DeliveredNumericFrame)> frame_handler;std::function<void(DeliveredNumericHistoryRow)> history_handler;
 std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> history_snapshot_handler;std::uint64_t history_snapshot_generation=0;
 explicit Impl(NumericDesktopHost& target):owner(target){
  worker->moveToThread(&thread);
  QObject::connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
  QObject::connect(&thread,&QThread::started,worker,[this]{started.release();},Qt::DirectConnection);
  thread.setStackSize(2*1024*1024);thread.start();
  if(!started.tryAcquire(1,5000)){thread.quit();thread.wait();if(worker)delete worker.data();throw std::runtime_error("Coordinator startup timed out");}
 }
 template<class F> void call(F&& f)const{if(QThread::currentThread()==&thread)f();else QMetaObject::invokeMethod(worker,std::forward<F>(f),Qt::BlockingQueuedConnection);}
 void schedule_locked(){if(pending||draining||retired)return;pending=true;QMetaObject::invokeMethod(&owner,[this]{drain();},Qt::QueuedConnection);}
 void invalidate_queued_deliveries() {
  ++data_generation;frames.clear();histories.clear();history_snapshots.clear();
  history_recoveries.clear();
  std::ranges::fill(history_storage_frontiers,std::nullopt);
 }
 void bootstrap_history(bool requested) {
  preview_snapshot_endpoints.clear();
  if(local&&requested&&!selected.empty()){bootstrap_local_history();return;}
  history_resync=requested&&!selected.empty();resync_all=history_resync;resync_endpoints.clear();
 }
 void bootstrap_local_history() {
  std::erase_if(resync_endpoints,[this](const auto& endpoint){return !std::binary_search(selected.begin(),selected.end(),endpoint);});
  if(!resync_all&&resync_endpoints.empty())history_resync=false;
  preview_snapshot_endpoints=selected;
 }
 void update_cache_locked(EngineSnapshot value,QString warning){
  const auto analyzer=value.statuses.value("analyzer").state;
  const bool graph_changed=value.epoch!=cache.epoch||value.graph_revision!=cache.graph_revision;
  const bool stopped=analyzer==State::Stopped&&cache.statuses.value("analyzer").state!=State::Stopped;
  if(graph_changed||stopped){
   invalidate_queued_deliveries();
   bootstrap_history(graph_changed&&analyzer!=State::Stopped);
   std::fill(preview_service_age.begin(),preview_service_age.end(),0);preview_service_serial=0;
  }cache=std::move(value);cached_network_warning=std::move(warning);snapshot_dirty=true;
 }
 void publish(EngineSnapshot value){
  delivery_mode=endpoint->port_delivery_mode();auto warning=endpoint->network_warning();
  std::lock_guard lock(mutex);update_cache_locked(std::move(value),std::move(warning));schedule_locked();
 }
 void publish(EngineReply value){auto live=endpoint->snapshot();auto warning=endpoint->network_warning();
  std::lock_guard lock(mutex);update_cache_locked(std::move(live),std::move(warning));
  if(value.request_id==resync_request){resync_request=0;resync_inflight=false;schedule_locked();return;}
  const auto id=std::find_if(submitted.begin(),submitted.end(),[&](const auto& entry){return entry.endpoint_id==value.request_id;});
  if(id==submitted.end())return;
  value.request_id=id->public_id;
  enqueue_reply_locked(std::move(value),*id);
  *id={};
 }
 void enqueue_reply_locked(EngineReply reply,const SubmittedRequest& request) {
  // The mailbox reserves one correlated completion for every admitted request.
  reply.snapshot={};
  replies.push({std::move(reply),request.handler_version,request.changes_graph});
  schedule_locked();
 }
 void dispatch(SubmittedRequest request,EngineCommand command) {
  const auto endpoint_id=endpoint->submit(std::move(command));
  if(endpoint_id){
   const auto slot=std::find_if(submitted.begin(),submitted.end(),[](const auto& entry){return !entry.endpoint_id;});
   request.endpoint_id=endpoint_id;*slot=request;
   return;
  }
  std::lock_guard lock(mutex);
  enqueue_reply_locked({request.public_id,false,QStringLiteral("Application endpoint rejected dispatch")},request);
 }
 std::size_t selected_index(const EndpointIdentity& id) const {
  const auto at=std::lower_bound(selected.begin(),selected.end(),id);
  return at!=selected.end()&&*at==id?std::size_t(at-selected.begin()):selected.size();
 }
 void coalesce_preview(const EndpointIdentity& endpoint) {
  frames.erase_if([&](const auto& previous){return previous.context && previous.context->endpoint==endpoint;});
 }
 std::pair<std::size_t,std::uint64_t> preview_eviction_candidate() {
  std::size_t victim=0;std::uint64_t newest=0;
  for(std::size_t i=0;i<frames.size();++i){const auto& previous=frames[i];
   const auto index=previous.context?selected_index(previous.context->endpoint):selected.size();
   const auto age=index<preview_service_age.size()?preview_service_age[index]:UINT64_MAX;
   if(age>=newest){newest=age;victim=i;}}
  return {victim,newest};
 }
 bool reserve_preview_slot(std::size_t incoming) {
  if(frames.size()!=32)return true;
  const auto [victim,newest]=preview_eviction_candidate();
  if(preview_service_age[incoming]>=newest)return false;
  frames.erase_if([index=std::size_t{0},victim](const auto&) mutable {return index++==victim;});
  return true;
 }
 void publish(DeliveredNumericFrame value){std::lock_guard lock(mutex);
  if(!value.context)return;
  const auto incoming=selected_index(value.context->endpoint);if(incoming==selected.size())return;
  // Coalesce a represented endpoint to its newest value. Wider cohorts share
  // the same 32 leases: replace the most recently serviced queued endpoint
  // only for one which has waited longer. Fixed topology order cannot starve
  // the first or last ports across successive GUI drains.
  coalesce_preview(value.context->endpoint);
  if(!reserve_preview_slot(incoming))return;
  frames.push(std::move(value));schedule_locked();}
 void mark_history_gap(const EndpointIdentity& endpoint) {
  if(!std::binary_search(selected.begin(),selected.end(),endpoint))return;
  history_resync=true;
  if(!resync_all && std::find(resync_endpoints.begin(),resync_endpoints.end(),endpoint)==resync_endpoints.end())
   resync_endpoints.push_back(endpoint);
 }
 bool ordered_covers(const EndpointIdentity& endpoint) const {
  return history_resync && (resync_all || std::ranges::find(resync_endpoints,endpoint)!=resync_endpoints.end());
 }
 void mark_preview_snapshot(const EndpointIdentity& endpoint) {
  const auto floor=recovery_for(endpoint);
  if(floor!=history_recoveries.end()&&floor->ordered){mark_history_gap(endpoint);return;}
  if(ordered_covers(endpoint) || !std::binary_search(selected.begin(),selected.end(),endpoint))return;
  if(std::ranges::find(preview_snapshot_endpoints,endpoint)==preview_snapshot_endpoints.end())
   preview_snapshot_endpoints.push_back(endpoint);
 }
 bool resync_pending_locked() const {return history_resync || !preview_snapshot_endpoints.empty();}
 RecoveryIterator recovery_for(const EndpointIdentity& endpoint) {
  return std::ranges::find(history_recoveries,endpoint,&HistoryRecovery::endpoint);
 }
 bool current_history_notice(const DeliveredNumericFrame& frame) const {
  return frame.delivery.epoch==cache.epoch && frame.delivery.graph_revision==cache.graph_revision;
 }
 enum class StorageOrder {Unknown,Same,Older,Newer};
 static StorageOrder history_storage_order(const std::optional<HistoryStorageRevision>& current,
                                          const std::optional<HistoryStorageRevision>& previous) {
  if(!current||!previous||current->owner_node!=previous->owner_node||current->owner_port!=previous->owner_port)
   return StorageOrder::Unknown;
  if(current->reset_generation==previous->reset_generation)return StorageOrder::Same;
  return current->reset_generation<previous->reset_generation?StorageOrder::Older:StorageOrder::Newer;
 }
 std::optional<HistoryStorageRevision>* history_storage_frontier(const DeliveredNumericFrame& frame) {
  if(!local||!frame.context||!frame.history_storage_revision||!current_history_notice(frame))return nullptr;
  const auto found=std::lower_bound(selected.begin(),selected.end(),frame.context->endpoint);
  if(found==selected.end()||*found!=frame.context->endpoint)return nullptr;
  return &history_storage_frontiers[std::size_t(found-selected.begin())];
 }
 StorageOrder observe_history_storage(const DeliveredNumericFrame& frame) {
  auto* frontier=history_storage_frontier(frame);
  if(!frontier)return StorageOrder::Unknown;
  const auto observed=history_storage_order(frame.history_storage_revision,*frontier);
  if(!*frontier||observed==StorageOrder::Newer)*frontier=frame.history_storage_revision;
  return observed;
 }
 StorageOrder current_history_storage(const DeliveredNumericFrame& frame) {
  const auto* frontier=history_storage_frontier(frame);
  return frontier?history_storage_order(frame.history_storage_revision,*frontier):StorageOrder::Unknown;
 }
 static bool stamped_history_row(const DeliveredNumericHistoryRow& row,const SessionFrameStamp& stamp) noexcept {
  return row.event==NumericHistoryEvent::Row && row.compact.context && row.compact.frame &&
   row.compact.status==SessionStatus::ok && stamp.available && row.accepted_row_ordinal && stamp.source_sequence &&
   stamp.producer_epoch && stamp.generation && stamp.epoch==row.compact.delivery.epoch &&
   stamp.graph_revision==row.compact.delivery.graph_revision;
 }
 std::optional<SessionFrameStamp> local_history_stamp(const HistoryNotice& notice,bool allow_discontinuity=false) const {
  const auto& row=notice.row;
  if(!local||!current_history_notice(row.compact))return {};
  const auto stamp=row.compact.frame.stamp();
  if(!stamped_history_row(row,stamp)||(stamp.discontinuity&&!allow_discontinuity))return {};
  return stamp;
 }
 bool observe_local_history(const HistoryNotice& notice,bool missing,StorageOrder storage=StorageOrder::Unknown) {
  const auto stamp=local_history_stamp(notice,storage==StorageOrder::Same||storage==StorageOrder::Newer);
  if(!stamp)return false;
  if(storage==StorageOrder::Newer){
   replace_recovery(recovery_for(notice.row.compact.context->endpoint),notice,*stamp);return true;
  }
  return observe_stamped_history(notice,*stamp,missing||stamp->discontinuity);
 }
 bool observe_stamped_history(const HistoryNotice& notice,const SessionFrameStamp& stamp,bool missing) {
  const auto& row=notice.row;
  const auto& endpoint=row.compact.context->endpoint;
  const auto prior=recovery_for(endpoint);
  if(prior!=history_recoveries.end()&&notice.serial<=prior->serial)return true;
  if(changed_recovery_position(prior,row,stamp)||(missing&&has_later_history_boundary(notice,stamp))){
   if(prior!=history_recoveries.end())retire_recovery(prior);
   return false;
  }
  if(missing)replace_recovery(prior,notice,stamp);
  else if(prior!=history_recoveries.end())notice_after_recovery(*prior,notice.serial);
  return true;
 }
 void notice_after_recovery(HistoryRecovery& prior,std::uint64_t serial) {
  prior.last_notice=std::max(prior.last_notice,serial);
  if(prior.wait_for_row){prior.wait_for_row=false;queue_recovery(prior);}
 }
 bool changed_recovery_position(RecoveryIterator prior,const DeliveredNumericHistoryRow& row,const SessionFrameStamp& stamp) const {
  return prior!=history_recoveries.end() && (different_recovery_storage(prior->storage,row.compact.history_storage_revision) ||
   prior->producer!=stamp.producer_epoch || prior->generation!=stamp.generation ||
   stamp.source_sequence<prior->source_sequence || row.accepted_row_ordinal<prior->ordinal);
 }
 static bool different_recovery_storage(const std::optional<HistoryStorageRevision>& prior,
                                        const std::optional<HistoryStorageRevision>& next) {
  return (prior||next)&&history_storage_order(next,prior)!=StorageOrder::Same;
 }
 void replace_recovery(RecoveryIterator prior,const HistoryNotice& notice,const SessionFrameStamp& stamp) {
  const auto& row=notice.row;
  HistoryRecovery floor{row.compact.context->endpoint,row.compact.delivery,stamp.producer_epoch,stamp.generation,
   stamp.source_sequence,row.accepted_row_ordinal,notice.serial,notice.serial,row.compact.history_storage_revision};
  if(prior!=history_recoveries.end()){floor.ordered=prior->ordered;floor.last_notice=std::max(floor.last_notice,prior->last_notice);}
  queue_recovery(floor);
  if(prior==history_recoveries.end())history_recoveries.push_back(std::move(floor));else *prior=std::move(floor);
 }
 void queue_recovery(const HistoryRecovery& floor) {
  if(floor.ordered)mark_history_gap(floor.endpoint);else mark_preview_snapshot(floor.endpoint);
 }
 bool has_later_history_boundary(const HistoryNotice& lost,const SessionFrameStamp& stamp) const {
  for(std::size_t i=0;i<histories.size();++i){
   const auto& next=histories[i];
   if(!later_history_for(lost,next))continue;
   const auto current=local_history_stamp(next);
   if(!current||changed_history_position(lost,stamp,next,*current))return true;
  }
  return false;
 }
 static bool later_history_for(const HistoryNotice& lost,const HistoryNotice& next) {
  const auto& frame=next.row.compact;
  return next.serial>lost.serial && frame.context && frame.delivery==lost.row.compact.delivery &&
   frame.context->endpoint==lost.row.compact.context->endpoint;
 }
 static bool changed_history_position(const HistoryNotice& lost,const SessionFrameStamp& before,
                                      const HistoryNotice& next,const SessionFrameStamp& after) {
  return different_recovery_storage(lost.row.compact.history_storage_revision,next.row.compact.history_storage_revision)||
   after.producer_epoch!=before.producer_epoch||after.generation!=before.generation||
   after.source_sequence<before.source_sequence||next.row.accepted_row_ordinal<lost.row.accepted_row_ordinal;
 }
 void observe_local_boundary(const HistoryNotice& notice) {
  const auto& frame=notice.row.compact;
  if(!local||!frame.context||!current_history_notice(frame))return;
  const auto prior=recovery_for(frame.context->endpoint);
  if(prior!=history_recoveries.end()&&notice.serial>prior->serial)retire_recovery(prior);
  else if(frame.history_storage_revision&&frame.frame&&frame.frame.stamp().discontinuity)
   mark_history_gap(frame.context->endpoint);
 }
 void retire_recovery(RecoveryIterator prior) {
  mark_history_gap(prior->endpoint);
  history_recoveries.erase(prior);
 }
 void recover_discarded_history_row(const HistoryNotice& notice) {
  if(local&&!current_history_notice(notice.row.compact))return;
  const auto storage=current_history_storage(notice.row.compact);
  if(storage==StorageOrder::Older||observe_local_history(notice,true,storage))return;
  if(notice.row.compact.context){mark_history_gap(notice.row.compact.context->endpoint);return;}
  history_resync=true;resync_all=true;resync_endpoints.clear();
 }
 bool selected_frame_locked(const DeliveredNumericFrame& frame) const {
  return !frame.context||std::binary_search(selected.begin(),selected.end(),frame.context->endpoint);
 }
 void publish(DeliveredNumericHistoryRow value) {
  std::lock_guard lock(mutex);
  if(!selected_frame_locked(value.compact))return;
  const auto storage=observe_history_storage(value.compact);
  if(storage==StorageOrder::Older)return;
  if(histories.size()==8)recover_discarded_history_row(*histories.pop());
  HistoryNotice notice{std::move(value),++history_notice_serial};
  if(!observe_local_history(notice,false,storage))observe_local_boundary(notice);
  histories.push(std::move(notice));
  schedule_locked();
 }
 void publish_history_snapshot(DeliveredNumericFrame value,std::uint64_t ordinal,std::uint64_t filled_count) {
  std::lock_guard lock(mutex);
  if(!selected_frame_locked(value))return;
  if(history_snapshots.size()==8)history_snapshots.pop();
  history_snapshots.push({std::move(value),ordinal,filled_count});schedule_locked();
 }
 // One worker job and one coalesced pending resync, irrespective of GUI rate.
 // Only owning frames cross back; borrowed processing views stay in query_numeric.
 void query_local_snapshots(std::shared_ptr<LocalSnapshotQuery> query){
  QMetaObject::invokeMethod(worker,[this,query=std::move(query)]{run_local_snapshot_batch(query);},Qt::QueuedConnection);
 }
 void bind_history_read_age(LocalSnapshotQuery& query,const EndpointIdentity& endpoint) {
    if(query.age)return;
    std::lock_guard lock(mutex);
    const auto floor=recovery_for(endpoint);
    // The engine commits History before sending its notice. A read with this
    // identity starts after the notice, and retries must keep that same age.
    query.age=HistoryReadAge{floor==history_recoveries.end()?0:floor->serial,history_notice_serial};
 }
 void defer_unavailable_recovery(const EndpointIdentity& endpoint,HistoryReadAge age,bool latest) {
    const auto floor=recovery_for(endpoint);
    if(floor==history_recoveries.end()||floor->serial!=age.loss)return;
    floor->ordered|=!latest;
    floor->wait_for_row=floor->last_notice<=age.notices;
    if(!floor->wait_for_row){queue_recovery(*floor);schedule_locked();}
 }
 static bool covers_recovery(const HistorySnapshot& snapshot,const HistoryRecovery& floor) {
    const auto stamp=snapshot.frame.frame.stamp();
    return snapshot.explicit_history && snapshot.frame.status==SessionStatus::ok && stamp.available &&
      snapshot.frame.delivery==floor.delivery && stamp.producer_epoch==floor.producer && stamp.generation==floor.generation &&
      stamp.epoch==floor.delivery.epoch && stamp.graph_revision==floor.delivery.graph_revision &&
      stamp.source_sequence>=floor.source_sequence && snapshot.ordinal>=floor.ordinal &&
      (!floor.storage||history_storage_order(snapshot.frame.history_storage_revision,floor.storage)==StorageOrder::Same);
 }
 bool current_local_snapshot(const EndpointIdentity& endpoint,const HistorySnapshot& snapshot) {
    const auto floor=recovery_for(endpoint);
    const bool recovering=floor!=history_recoveries.end();
    if(snapshot.latest&&(ordered_covers(endpoint)||(recovering&&floor->ordered)))return false;
    const auto loss=recovering?floor->serial:0;
    // A row evicted since the request may already have been committed and
    // observed before the read; its notice and owning payload can prove coverage.
    if(recovering&&loss<=snapshot.age.notices&&covers_recovery(snapshot,*floor))return true;
    if(loss!=snapshot.age.loss){retry_changed_recovery(endpoint,snapshot.latest);return false;}
    if(!loss)return current_history_storage(snapshot.frame)!=StorageOrder::Older;
    defer_unavailable_recovery(endpoint,snapshot.age,snapshot.latest);return false;
 }
 void retry_changed_recovery(const EndpointIdentity& endpoint,bool latest) {
    if(latest)mark_preview_snapshot(endpoint);else mark_history_gap(endpoint);
    schedule_locked();
 }
 bool collect_local_snapshot(LocalSnapshotQuery& query) {
    const auto& selectedEndpoint=query.endpoints[query.next];
    bind_history_read_age(query,selectedEndpoint);
    DeliveredNumericFrame full;std::uint64_t ordinal=0,filled_count=0;bool explicit_history=false;
    const auto status=query.latest?local->query_preview_numeric(selectedEndpoint,full,&ordinal,&filled_count,&explicit_history,query.identity):
        local->query_numeric(selectedEndpoint,full,&ordinal,&filled_count,&explicit_history,query.identity);
    query.waiting_for_compute=status==SessionStatus::would_block;
    if(query.waiting_for_compute)return false;
    if(status!=SessionStatus::ok&&status!=SessionStatus::unavailable){
     finish_unavailable_query(query,selectedEndpoint);return true;
    }
    return publish_local_snapshot(query,{std::move(full),ordinal,filled_count,explicit_history,query.latest,*query.age});
 }
 void finish_unavailable_query(const LocalSnapshotQuery& query,const EndpointIdentity& endpoint) {
    std::lock_guard lock(mutex);
    if(query.generation==data_generation)defer_unavailable_recovery(endpoint,*query.age,query.latest);
 }
 bool publish_local_snapshot(const LocalSnapshotQuery& query,HistorySnapshot snapshot) {
    std::lock_guard lock(mutex);
    if(retired||query.generation!=data_generation)return false;
    if(!current_local_snapshot(query.endpoints[query.next],snapshot))return true;
    if(!history_snapshots.push(std::move(snapshot)))return false;
    schedule_locked();
    return true;
 }
 void finish_local_snapshot_batch(std::shared_ptr<LocalSnapshotQuery> query,bool cancelled) {
   if(cancelled && local){
    if(query->latest)local->cancel_preview_numeric_query(query->identity);
    else local->cancel_numeric_queries(query->identity);
   }
   std::lock_guard lock(mutex);
   if(cancelled)query->next=query->endpoints.size();
   local_query=query;local_query_ready=true;
   if(!retired)schedule_locked();
 }
 enum class SnapshotTurn {Ready,Full,Cancelled};
 void requeue_preempted_previews(const LocalSnapshotQuery& query) {
   for(std::size_t i=query.next;i<query.endpoints.size();++i)mark_preview_snapshot(query.endpoints[i]);
 }
 SnapshotTurn local_snapshot_turn(const LocalSnapshotQuery& query) {
   std::lock_guard lock(mutex);
   if(retired||query.generation!=data_generation)return SnapshotTurn::Cancelled;
   if(query.latest&&history_resync){requeue_preempted_previews(query);return SnapshotTurn::Cancelled;}
   return history_snapshots.size()==8?SnapshotTurn::Full:SnapshotTurn::Ready;
 }
 void retry_local_snapshot(const std::shared_ptr<LocalSnapshotQuery>& query) {
   QTimer::singleShot(8,worker,[this,query]{run_local_snapshot_batch(query);});
 }
 void advance_local_snapshot(LocalSnapshotQuery& query) {
   ++query.next;query.age.reset();
 }
 void run_local_snapshot_batch(std::shared_ptr<LocalSnapshotQuery> query) {
   bool cancelled=false;
   for(std::size_t batch=0;batch<8&&query->next<query->endpoints.size();++batch){
    const auto turn=local_snapshot_turn(*query);
    if(turn!=SnapshotTurn::Ready){cancelled=turn==SnapshotTurn::Cancelled;break;}
    if(collect_local_snapshot(*query)){advance_local_snapshot(*query);continue;}
    if(query->waiting_for_compute)return retry_local_snapshot(query);
    cancelled=local_snapshot_turn(*query)==SnapshotTurn::Cancelled;
    break;
   }
   finish_local_snapshot_batch(std::move(query),cancelled);
 }
 struct DrainHandlers {
  std::function<void(EngineSnapshot)> snapshot;
  std::function<void(EngineReply)> reply;
  std::function<void(DeliveredNumericFrame)> frame;
  std::function<void(DeliveredNumericHistoryRow)> history;
  std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> history_snapshot;
  std::uint64_t snapshot_version,reply_version,frame_version,history_version,history_snapshot_version;
 };
 DrainHandlers capture_handlers() const {
  return {snapshot_handler,reply_handler,frame_handler,history_handler,history_snapshot_handler,
          snapshot_generation,reply_generation,frame_generation,history_generation,history_snapshot_generation};
 }
 struct DrainCutoff {DeliveryStamp delivery;std::uint64_t generation,snapshot_version;};
 DrainCutoff cutoff_locked() const {return {{cache.graph_revision,cache.epoch},data_generation,snapshot_generation};}
 bool at_cutoff_locked(const DrainCutoff& cutoff) const {
  return cutoff.generation==data_generation && cutoff.snapshot_version==snapshot_generation &&
     cutoff.delivery==DeliveryStamp{cache.graph_revision,cache.epoch};
 }
 bool data_ready_locked(const DrainCutoff& cutoff) const {return !pending_applies&&at_cutoff_locked(cutoff);}
 bool current_delivery(const DrainCutoff& cutoff,const DeliveredNumericFrame& frame) {
  std::lock_guard lock(mutex);
  if(!data_ready_locked(cutoff)||frame.delivery!=cutoff.delivery||
     cache.statuses.value("analyzer").state==State::Stopped||!selected_frame_locked(frame))return false;
  if(!requested_subscription||!frame.context||std::binary_search(requested_subscription->endpoints.begin(),
     requested_subscription->endpoints.end(),frame.context->endpoint))return true;
  // A later request or a rejection can keep the old binding alive. The cold
  // query restores both the latest ordinary preview and an owning History.
  mark_history_gap(frame.context->endpoint);
  return false;
 }
 bool accept_history_resume_baseline(const HistorySnapshot& snapshot,const SessionFrameStamp& stamp) {
  auto found=std::find_if(resumed_ordinals.begin(),resumed_ordinals.end(),[&](const auto& item){return item.endpoint==snapshot.frame.context->endpoint;});
  if(found!=resumed_ordinals.end()&&!accept_resume_position(snapshot,stamp,*found))return false;
  ResumeBaseline baseline{snapshot.frame.context->endpoint,snapshot.ordinal,stamp.producer_epoch,stamp.generation,
   snapshot.frame.history_storage_revision};
  if(found==resumed_ordinals.end())resumed_ordinals.push_back(std::move(baseline));else *found=std::move(baseline);
  return true;
 }
 static bool accept_resume_position(const HistorySnapshot& snapshot,const SessionFrameStamp& stamp,const ResumeBaseline& prior) {
  const auto order=history_storage_order(snapshot.frame.history_storage_revision,prior.storage);
  if(order==StorageOrder::Older)return false;
  return order==StorageOrder::Newer||prior.producer_epoch!=stamp.producer_epoch||prior.generation!=stamp.generation||
   (order==StorageOrder::Unknown&&stamp.discontinuity)||snapshot.ordinal>=prior.ordinal;
 }
 bool accept_snapshot(const HistorySnapshot& snapshot,std::uint64_t generation,bool history) {
  const auto stamp=snapshot.frame.frame.stamp();
  if(!local)return !history||accept_history_resume_baseline(snapshot,stamp);
  std::lock_guard lock(mutex);
  if(generation!=data_generation)return false;
  const auto& endpoint=snapshot.frame.context->endpoint;
  if(!current_local_snapshot(endpoint,snapshot))return false;
  if(history&&!adopt_local_history_baseline(snapshot,stamp,endpoint))return false;
  finish_history_recovery(endpoint,snapshot.age.notices);
  return true;
 }
 bool adopt_local_history_baseline(const HistorySnapshot& snapshot,const SessionFrameStamp& stamp,const EndpointIdentity& endpoint) {
  if(!accept_history_resume_baseline(snapshot,stamp)){
   defer_unavailable_recovery(endpoint,snapshot.age,snapshot.latest);return false;
  }
  observe_history_storage(snapshot.frame);
  return true;
 }
 void finish_history_recovery(const EndpointIdentity& endpoint,std::uint64_t through) {
  // These notices were sent before the snapshot's read. Keep later notices
  // for the resumed endpoint and every notice for other endpoints.
  const auto floor=recovery_for(endpoint);
  if(floor==history_recoveries.end())return;
  erase_recovered_notices(endpoint,through);
  history_recoveries.erase(floor);
 }
 void erase_recovered_notices(const EndpointIdentity& endpoint,std::uint64_t through) {
  histories.erase_if([&](const HistoryNotice& notice){
   const auto& context=notice.row.compact.context;
   return context&&context->endpoint==endpoint&&notice.serial<=through;
  });
 }
 void restore_history_snapshot(HistorySnapshot snapshot,const DrainCutoff& cutoff,const DrainHandlers& handlers) {
  if(!current_delivery(cutoff,snapshot.frame)||!snapshot.frame.context||!snapshot.frame.frame)return;
  const auto numeric=snapshot.frame.frame.description();
  const bool history=snapshot.explicit_history||(numeric&&numeric->ring_history);
  if(!accept_snapshot(snapshot,cutoff.generation,history))return;
  if(!history){
   if(handlers.frame&&handlers.frame_version==frame_generation)handlers.frame(std::move(snapshot.frame));
   return;
  }
  if(handlers.history_snapshot&&handlers.history_snapshot_version==history_snapshot_generation)
   handlers.history_snapshot(std::move(snapshot.frame),snapshot.ordinal,snapshot.filled_count);
 }
 void take_ordered_resync(std::vector<EndpointIdentity>& endpoints) {
   std::erase_if(preview_snapshot_endpoints,[this](const auto& endpoint){return ordered_covers(endpoint);});
   // A full recovery covers discarded notices. Selective recovery must keep
   // notices for other endpoints, including their final isolated update.
   if(resync_all)histories.clear();
   if(resync_all&&local)endpoints=selected;
   else if(!resync_all)endpoints=std::move(resync_endpoints);
   history_resync=false;resync_all=false;resync_endpoints.clear();
 }
 void begin_history_resync(const DrainCutoff& cutoff,bool& resume,bool& latest,std::vector<EndpointIdentity>& endpoints) {
   std::lock_guard lock(mutex);
   if(!at_cutoff_locked(cutoff)||!resync_ready_locked())return;
  resume=true;resync_inflight=true;latest=!history_resync;
  if(latest)endpoints=std::exchange(preview_snapshot_endpoints,{});
  else take_ordered_resync(endpoints);
 }
 void request_history_resync(bool resume,bool latest,std::vector<EndpointIdentity> endpoints,std::uint64_t generation) {
  if(resume&&local)query_local_snapshots(std::make_shared<LocalSnapshotQuery>(LocalSnapshotQuery{std::move(endpoints),generation,{{},++next_local_snapshot},latest}));
  else if(resume)QMetaObject::invokeMethod(worker,[this,endpoints=std::move(endpoints)]() mutable {
   EngineCommand command;command.snapshot_endpoints=std::move(endpoints);
   const auto id=endpoint->submit(std::move(command));std::lock_guard lock(mutex);
   resync_request=id;if(!id)resync_inflight=false;
  },Qt::QueuedConnection);
 }
 void mark_preview_serviced(const DeliveredNumericFrame& frame) {
  if(!frame.context||frame.delivery.epoch!=cache.epoch||frame.delivery.graph_revision!=cache.graph_revision)return;
  const auto at=std::lower_bound(selected.begin(),selected.end(),frame.context->endpoint);
  if(at==selected.end()||*at!=frame.context->endpoint)return;
  if(preview_service_serial==UINT64_MAX){std::fill(preview_service_age.begin(),preview_service_age.end(),0);preview_service_serial=0;}
  preview_service_age[std::size_t(at-selected.begin())]=++preview_service_serial;
 }
 std::optional<QueuedReply> pop_reply(const DrainCutoff& cutoff) {
   std::lock_guard lock(mutex);
   if(!at_cutoff_locked(cutoff))return {};
   auto next=replies.pop();
   if(next){
    --outstanding;
    if(next->changes_graph)--pending_applies;
    next->reply.snapshot=cache;
   }
   return next;
 }
 std::optional<DeliveredNumericFrame> pop_preview(const DrainCutoff& cutoff) {
   std::lock_guard lock(mutex);
   if(!data_ready_locked(cutoff))return {};
   auto frame=frames.pop();
   if(frame)mark_preview_serviced(*frame);
   return frame;
 }
 std::optional<HistoryNotice> pop_history(const DrainCutoff& cutoff) {
   std::lock_guard lock(mutex);
   return data_ready_locked(cutoff)?pop_deliverable_history():std::nullopt;
 }
 std::optional<HistorySnapshot> pop_history_snapshot(const DrainCutoff& cutoff) {
   std::lock_guard lock(mutex);
   return data_ready_locked(cutoff)?history_snapshots.pop():std::nullopt;
 }
 bool history_deliverable(const HistoryNotice& notice) {
  const auto& context=notice.row.compact.context;
  if(!local||!context)return true;
  return recovery_for(context->endpoint)==history_recoveries.end();
 }
 std::optional<HistoryNotice> pop_deliverable_history() {
  if(history_recoveries.empty())return histories.pop();
  std::optional<HistoryNotice> result;
  histories.erase_if([&](HistoryNotice& notice){
   if(result||!history_deliverable(notice))return false;
   result=std::move(notice);return true;
  });
  return result;
 }
 bool has_deliverable_history() {
  for(std::size_t i=0;i<histories.size();++i)if(history_deliverable(histories[i]))return true;
  return false;
 }
 bool prepare_history_notice(const HistoryNotice& notice,const DrainCutoff& cutoff) {
   if(!current_delivery(cutoff,notice.row.compact))return false;
  std::lock_guard lock(mutex);
   if(!data_ready_locked(cutoff)||current_history_storage(notice.row.compact)==StorageOrder::Older)return false;
  if(history_deliverable(notice))return true;
  recover_discarded_history_row(notice);return false;
 }
 void deliver_compute_reply(const EngineReply& reply) {
  const auto found=std::find_if(compute_completions.begin(),compute_completions.end(),[&](const auto& value){return value.id==reply.request_id;});
  if(found==compute_completions.end())return;
  auto callback=std::move(found->callback);*found={};if(callback)callback(reply);
 }
 void deliver_history_row(DeliveredNumericHistoryRow history,const DrainHandlers& handlers) {
  auto prior=std::find_if(resumed_ordinals.begin(),resumed_ordinals.end(),[&](const auto& item){return history.compact.context&&item.endpoint==history.compact.context->endpoint;});
  bool changed=history.event!=NumericHistoryEvent::Row;
  if(prior!=resumed_ordinals.end()&&history.compact.frame){
   const auto order=history_storage_order(history.compact.history_storage_revision,prior->storage);
   if(order==StorageOrder::Older)return;
   changed|=new_history_baseline(history.compact.frame.stamp(),*prior,order);
  }
  if(changed&&prior!=resumed_ordinals.end()){resumed_ordinals.erase(prior);prior=resumed_ordinals.end();}
  if(history.event!=NumericHistoryEvent::Row||prior==resumed_ordinals.end()||history.accepted_row_ordinal>prior->ordinal)
   handlers.history(std::move(history));
 }
 static bool new_history_baseline(const SessionFrameStamp& stamp,const ResumeBaseline& prior,StorageOrder order) {
  return order==StorageOrder::Newer||(order==StorageOrder::Unknown&&stamp.discontinuity)||
   stamp.producer_epoch!=prior.producer_epoch||stamp.generation!=prior.generation;
 }
 bool drain_preview(const DrainCutoff& cutoff,const DrainHandlers& handlers) {
   auto frame=pop_preview(cutoff);
   if(frame&&handlers.frame&&handlers.frame_version==frame_generation&&current_delivery(cutoff,*frame))
    handlers.frame(std::move(*frame));
   return bool(frame);
 }
 bool drain_history_row(const DrainCutoff& cutoff,const DrainHandlers& handlers) {
   auto notice=pop_history(cutoff);
   if(notice&&handlers.history&&handlers.history_version==history_generation&&prepare_history_notice(*notice,cutoff))
    deliver_history_row(std::move(notice->row),handlers);
   return bool(notice);
 }
 bool drain_reply(const DrainCutoff& cutoff,const DrainHandlers& handlers,const QPointer<NumericDesktopHost>& guard) {
   auto next=pop_reply(cutoff);
   if(!next)return false;
   deliver_compute_reply(next->reply);
   if(guard&&handlers.reply&&next->handler_version==handlers.reply_version&&handlers.reply_version==reply_generation)
    handlers.reply(std::move(next->reply));
   return true;
 }
 void continue_local_query() {
  std::shared_ptr<LocalSnapshotQuery> continuation;
  {std::lock_guard lock(mutex);if(local_query_ready){local_query_ready=false;
    if(local_query->next==local_query->endpoints.size()){local_query.reset();resync_inflight=false;if(resync_pending_locked())schedule_locked();}
    else continuation=local_query;}}
  if(continuation)query_local_snapshots(std::move(continuation));
 }
 bool drain_history_deliveries(const DrainHandlers& handlers,const QPointer<NumericDesktopHost>& guard,const DrainCutoff& cutoff,const QElapsedTimer& budget) {
   for(std::size_t i=0;i<8&&!budget.hasExpired(2);++i){
    auto full=pop_history_snapshot(cutoff);
    if(!full)break;
    restore_history_snapshot(std::move(*full),cutoff,handlers);
    if(!guard)return false;
   }
  return true;
 }
 bool drain_delivery_turn(const DrainHandlers& handlers,const QPointer<NumericDesktopHost>& guard,const DrainCutoff& cutoff) {
   const bool reply=drain_reply(cutoff,handlers,guard);
   if(!guard)return false;
   const bool preview=drain_preview(cutoff,handlers);
   if(!guard)return false;
   const bool history=drain_history_row(cutoff,handlers);
   return guard && (reply || preview || history);
 }
 bool drain_owning_deliveries(const DrainHandlers& handlers,const QPointer<NumericDesktopHost>& guard,const DrainCutoff& cutoff,const QElapsedTimer& budget) {
   if(!drain_history_deliveries(handlers,guard,cutoff,budget))return false;
   for(std::size_t i=0;i<128&&!budget.hasExpired(2);++i)
    if(!drain_delivery_turn(handlers,guard,cutoff))break;
   return bool(guard);
 }
 void prepare_history_resync(const DrainCutoff& cutoff) {
   bool resume=false,latest=false;std::vector<EndpointIdentity> endpoints;
   begin_history_resync(cutoff,resume,latest,endpoints);
   if(resumed_generation!=cutoff.generation){resumed_generation=cutoff.generation;resumed_ordinals.clear();}
   request_history_resync(resume,latest,std::move(endpoints),cutoff.generation);
 }
 struct DrainControl {std::optional<EngineSnapshot> snapshot;DrainCutoff cutoff;};
 DrainControl begin_drain() {
   std::lock_guard lock(mutex);
   pending=false;draining=true;
   const auto dirty=std::exchange(snapshot_dirty,false);
   return {dirty?std::optional{cache}:std::nullopt,cutoff_locked()};
 }
 void deliver_subscription_failure() {
  std::optional<SubscriptionFailure> failure;
  {std::lock_guard lock(mutex);failure=std::exchange(subscription_failure,std::nullopt);}
  if(failure)failure->rejected(std::move(failure->error));
 }
 bool deliver_pending_control(const std::optional<EngineSnapshot>& state,const DrainHandlers& handlers,
                              const QPointer<NumericDesktopHost>& guard) {
  if(state&&handlers.snapshot&&handlers.snapshot_version==snapshot_generation)handlers.snapshot(*state);
  if(!guard)return false;
  deliver_subscription_failure();
  return bool(guard);
 }
 bool drain_needed_locked(bool snapshots_empty) {
   const bool data_waiting=frames.size()||has_deliverable_history()||!snapshots_empty;
   return replies.size()||snapshot_dirty||subscription_failure||(!pending_applies&&data_waiting)||resync_ready_locked();
 }
 bool resync_ready_locked() const {
   return !pending_applies&&!resync_inflight&&!requested_subscription&&resync_pending_locked();
 }
 void finish_drain(const DrainCutoff& cutoff) {
  bool snapshots_empty;
   {
    std::lock_guard lock(mutex);
    draining=false;snapshots_empty=history_snapshots.size()==0;
    if(drain_needed_locked(snapshots_empty))schedule_locked();
   }
  if(snapshots_empty){
   continue_local_query();
   // Releasing the owning batch may unblock a coalesced local request.
   // Start it in this drain instead of waiting for another GUI event turn.
    prepare_history_resync(cutoff);
  }
 }
 void drain(){QPointer<NumericDesktopHost> guard(&owner);const auto handlers=capture_handlers();
  core::perf::Scope profile(core::perf::Stage::GuiDeliveryDrain);
   const auto control=begin_drain();
   if(!deliver_pending_control(control.snapshot,handlers,guard))return;
  QElapsedTimer budget;budget.start();
   prepare_history_resync(control.cutoff);
   if(!drain_owning_deliveries(handlers,guard,control.cutoff,budget))return;
  // A worker batch cannot overwrite other selected endpoints while the GUI is
  // paused. Advance only after this bounded owning batch has been consumed.
   finish_drain(control.cutoff);
 }
 void initialize_remote(QString host,quint16 port,const std::optional<desktop::SerialEndpoint>& serial) {
  if(serial)endpoint=std::make_unique<NumericRemoteEndpoint>(*serial);
  else endpoint=std::make_unique<NumericRemoteEndpoint>(std::move(host),port);
  static_cast<NumericRemoteEndpoint*>(endpoint.get())->set_numeric_history_snapshot_handler(
   [this](auto frame,std::uint64_t ordinal,std::uint64_t filled_count){publish_history_snapshot(std::move(frame),ordinal,filled_count);});
 }
 void initialize_local(AudioSourceFactory factory,LocalEngineFactory local_engine_factory,unsigned workers) {
  auto engine=local_engine_factory?local_engine_factory(std::move(factory),workers):
      std::make_unique<NumericEngine>(std::move(factory),nullptr,NumericEngine::ProfileDecorator{},4*1024*1024,workers);
  local=engine.get();selection_initialized=true;
  registry=std::make_unique<AggregatorClient>(AggregatorClientConfig{QUuid::createUuid(),ComponentType::data_sink,0});
  auto next_routing=std::make_unique<NumericRoutingAdapter>(*engine,registry.get());
  routing=next_routing.get();auto* routes=routing;
  engine->set_adapter_handlers(std::move(next_routing),
   {[routes](const QJsonObject& graph,QString* error){return routes->validate_graph_routes(graph,error);},
    [routes](const QJsonObject& graph){routes->configure_graph_routes(graph);},
    [routes](const QJsonObject& config,QString* error){return routes->configure(config,error);},
    [routes]{return routes->warning();}});
  endpoint=std::move(engine);
 }
 void bind_endpoint_handlers() {
  endpoint->set_snapshot_handler([this](auto value){publish(std::move(value));});
  endpoint->set_reply_handler([this](auto value){publish(std::move(value));});
  endpoint->set_numeric_frame_handler([this](auto value){publish(std::move(value));});
  endpoint->set_numeric_history_handler([this](auto value){publish(std::move(value));});
  publish(endpoint->snapshot());
 }
 bool subscribe_frames(std::vector<EndpointIdentity> endpoints,QString& error) {
  {std::lock_guard lock(mutex);if(selection_matches(endpoints))return true;}
  if(!endpoint->subscribe_numeric_frames(endpoints,&error))return false;
  std::lock_guard lock(mutex);
  selected=std::move(endpoints);selection_initialized=true;
  preview_service_age.assign(selected.size(),0);preview_service_serial=0;
  history_recoveries.reserve(selected.size());preview_snapshot_endpoints.reserve(selected.size());
  history_storage_frontiers.resize(selected.size());
  invalidate_queued_deliveries();bootstrap_history(true);
  schedule_locked();return true;
 }
 bool selection_matches(const std::vector<EndpointIdentity>& endpoints) const {
  return selection_initialized&&selected==endpoints;
 }
 void post_subscription_locked() {
  if(retired||subscription_posted||!requested_subscription)return;
  subscription_posted=QMetaObject::invokeMethod(worker,[this]{apply_requested_subscription();},Qt::QueuedConnection);
 }
 void request_subscription(std::vector<EndpointIdentity> endpoints,SubscriptionRejection rejected) {
  RetiredSubscription superseded;
  std::lock_guard lock(mutex);
  superseded.failure.swap(subscription_failure);
  if(retired||(!requested_subscription&&selection_matches(endpoints)))return;
  if(requested_subscription&&requested_subscription->endpoints==endpoints){
   requested_subscription->rejected.swap(rejected);return;
  }
  auto next=std::make_shared<SubscriptionRequest>();
  next->endpoints=std::move(endpoints);
  next->rejected.swap(rejected);
  superseded.request.swap(requested_subscription);
  requested_subscription=std::move(next);
  post_subscription_locked();
 }
 bool use_current_subscription(const std::vector<EndpointIdentity>& endpoints,RetiredSubscription& superseded) {
  std::lock_guard lock(mutex);
  superseded.failure.swap(subscription_failure);
  if(!requested_subscription&&selection_matches(endpoints))return true;
  superseded.request.swap(requested_subscription);
  if(resync_pending_locked())schedule_locked();
  return false;
 }
 void apply_requested_subscription() {
  std::shared_ptr<SubscriptionRequest> request;
  {std::lock_guard lock(mutex);if(retired||!requested_subscription){subscription_posted=false;return;}request=requested_subscription;}
  QString error;
  const bool accepted=subscribe_frames(request->endpoints,error);
  finish_requested_subscription(request,accepted,std::move(error));
 }
 void finish_requested_subscription(const std::shared_ptr<SubscriptionRequest>& request,bool accepted,QString error) {
  std::lock_guard lock(mutex);
  subscription_posted=false;
  if(requested_subscription==request){
   requested_subscription.reset();
   if(!accepted&&request->rejected)subscription_failure=SubscriptionFailure{std::move(request->rejected),std::move(error)};
   if(resync_pending_locked()||subscription_failure)schedule_locked();
  }
  post_subscription_locked();
 }
 ~Impl(){ {std::lock_guard lock(mutex);retired=true;}call([this]{server.reset();endpoint.reset();registry.reset();routing=nullptr;local=nullptr;});thread.quit();thread.wait();}
};
NumericDesktopHost::NumericDesktopHost(AudioSourceFactory factory,QString host,quint16 port,
 std::optional<desktop::SerialEndpoint> serial,QObject* parent,LocalEngineFactory local_engine_factory,unsigned compute_workers)
 :QObject(parent),impl_(std::make_unique<Impl>(*this)){
 impl_->call([&,factory=std::move(factory),host=std::move(host),serial=std::move(serial)]()mutable{
  if(!host.isEmpty())impl_->initialize_remote(std::move(host),port,serial);
  else impl_->initialize_local(std::move(factory),local_engine_factory,compute_workers);
  impl_->bind_endpoint_handlers();
 });
}
NumericDesktopHost::~NumericDesktopHost()=default;
NumericEngine* NumericDesktopHost::local_engine()const{return impl_->local;}
std::optional<SessionAdmissionLimits> NumericDesktopHost::admission_limits() const {
 return impl_->local?impl_->local->admission_limits():std::nullopt;
}
std::optional<EngineDiagnostic> NumericDesktopHost::check_node(SessionNodeView node) const {
 return impl_->local?impl_->local->check_node(node):std::nullopt;
}
std::vector<AudioCaptureDevice> NumericDesktopHost::capture_devices(int kind,QString* error) const {
 return impl_->local?impl_->local->capture_devices(kind,error):EnginePort::capture_devices(kind,error);
}
std::optional<AudioCaptureDevice> NumericDesktopHost::capture_device(int kind,const QString& id,QString* error) const {
 return impl_->local?impl_->local->capture_device(kind,id,error):EnginePort::capture_device(kind,id,error);
}

quint64 NumericDesktopHost::submit(EngineCommand command){
 std::lock_guard lock(impl_->mutex);
 if(impl_->outstanding==impl_->submitted.size()||impl_->retired)return 0;
 const auto id=++impl_->next_public_id;
 const bool changes_graph=command.kind==EngineCommand::ApplyGraph || command.kind==EngineCommand::ApplyPrepared;
 const Impl::SubmittedRequest request{0,id,impl_->reply_generation,changes_graph};
 ++impl_->outstanding;
 if(QMetaObject::invokeMethod(impl_->worker,[state=impl_.get(),request,command=std::move(command)]() mutable {
    state->dispatch(request,std::move(command));
  },Qt::QueuedConnection)){
   if(changes_graph)++impl_->pending_applies;
  return id;
 }
 --impl_->outstanding;
 return 0;
}
void NumericDesktopHost::set_snapshot_handler(std::function<void(EngineSnapshot)> f){
 ++impl_->snapshot_generation;impl_->snapshot_handler=std::move(f);
 std::lock_guard lock(impl_->mutex);impl_->snapshot_dirty=true;impl_->schedule_locked();
}
quint64 NumericDesktopHost::request_compute_workers(unsigned count,std::function<void(const EngineReply&)> completion){
 const auto slot=std::find_if(impl_->compute_completions.begin(),impl_->compute_completions.end(),[](const auto& value){return !value.id;});
 if(slot==impl_->compute_completions.end())return 0;
 EngineCommand command;command.kind=EngineCommand::ConfigureComputeWorkers;command.compute_workers=count;
 const auto id=submit(std::move(command));if(id)*slot={id,std::move(completion)};return id;
}
void NumericDesktopHost::set_reply_handler(std::function<void(EngineReply)> f){
 std::lock_guard lock(impl_->mutex);
 ++impl_->reply_generation;impl_->reply_handler.swap(f);
}
void NumericDesktopHost::set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> f){++impl_->frame_generation;impl_->frame_handler=std::move(f);}
void NumericDesktopHost::set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> f){++impl_->history_generation;impl_->history_handler=std::move(f);}
void NumericDesktopHost::set_numeric_history_snapshot_handler(std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> f){++impl_->history_snapshot_generation;impl_->history_snapshot_handler=std::move(f);}
void NumericDesktopHost::request_numeric_snapshots(){std::lock_guard lock(impl_->mutex);impl_->history_resync=true;impl_->resync_all=true;impl_->resync_endpoints.clear();impl_->schedule_locked();}
void NumericDesktopHost::request_numeric_snapshot(const EndpointIdentity& endpoint){
 std::lock_guard lock(impl_->mutex);
 impl_->mark_history_gap(endpoint);
 if(impl_->history_resync)impl_->schedule_locked();
}
void NumericDesktopHost::request_numeric_preview_snapshot(const EndpointIdentity& endpoint){
 std::lock_guard lock(impl_->mutex);
 if(impl_->local)impl_->mark_preview_snapshot(endpoint);
 else impl_->mark_history_gap(endpoint);
 if(impl_->resync_pending_locked())impl_->schedule_locked();
}
void NumericDesktopHost::set_numeric_preview_cadence_hz(int hz){
 impl_->call([this,hz]{if(impl_->local)impl_->local->set_numeric_preview_cadence_hz(hz);});
}
EngineSnapshot NumericDesktopHost::snapshot()const{std::lock_guard lock(impl_->mutex);return impl_->cache;}
bool NumericDesktopHost::configure_network(QJsonObject config,QString* error){
 bool ok=false;QString e;
 impl_->call([&]{
  ok=impl_->endpoint->configure_network(std::move(config),&e);
  auto warning=impl_->endpoint->network_warning();
  std::lock_guard lock(impl_->mutex);impl_->cached_network_warning=std::move(warning);
 });
 if(error)*error=e;return ok;
}
QString NumericDesktopHost::network_warning()const{
 std::lock_guard lock(impl_->mutex);return impl_->cached_network_warning;
}
void NumericDesktopHost::connect_remote(){impl_->call([&]{impl_->endpoint->connect_remote();});}
void NumericDesktopHost::disconnect_remote(){impl_->call([&]{impl_->endpoint->disconnect_remote();impl_->publish(impl_->endpoint->snapshot());});}
EnginePort::PortDeliveryMode NumericDesktopHost::port_delivery_mode()const noexcept{return impl_->delivery_mode.load();}
bool NumericDesktopHost::subscribe_numeric_frames(std::vector<EndpointIdentity> endpoints,QString* error){
 normalize_subscription(endpoints);
 Impl::RetiredSubscription superseded;
 if(impl_->use_current_subscription(endpoints,superseded)){if(error)error->clear();return true;}
 bool ok=false;QString e;impl_->call([&]{ok=impl_->subscribe_frames(std::move(endpoints),e);});
 if(error)*error=e;return ok;
}
void NumericDesktopHost::request_numeric_frame_subscription(std::vector<EndpointIdentity> endpoints,SubscriptionRejection rejected) {
 normalize_subscription(endpoints);
 impl_->request_subscription(std::move(endpoints),std::move(rejected));
}
void NumericDesktopHost::configure_registry(QHostAddress address,quint16 port,int timeout){impl_->call([&]{if(impl_->registry)impl_->registry->connect_to_aggregator_server(address,port,timeout);});}
void NumericDesktopHost::disconnect_registry(){impl_->call([&]{if(impl_->registry)impl_->registry->disconnect_from_aggregator_server();});}
void NumericDesktopHost::set_registry_capabilities(QJsonObject capabilities){impl_->call([&]{if(impl_->registry)impl_->registry->set_capabilities(std::move(capabilities));});}
void NumericDesktopHost::set_registry_identity(QUuid uuid){impl_->call([&]{if(!impl_->local||uuid.isNull())return;auto old=std::move(impl_->registry);impl_->registry=std::make_unique<AggregatorClient>(AggregatorClientConfig{uuid,ComponentType::core,impl_->server?impl_->server->port():quint16(0)});impl_->routing->set_registry(impl_->registry.get());});}
graph_core::frames::Status NumericDesktopHost::feed_frame(std::int32_t node,const graph_core::frames::View& frame,std::uint16_t port){
 return impl_->local?impl_->local->feed_frame(node,frame,port):graph_core::frames::Status::unavailable;
}
graph_core::frames::Status NumericDesktopHost::feed_owned_frame(std::int32_t node,const graph_core::frames::OwnedFrame& frame,
 std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> owner,std::optional<std::uint64_t> filled_count,std::uint16_t port){
 return impl_->local?impl_->local->feed_owned_frame(node,frame,ordinal,std::move(owner),filled_count,port):graph_core::frames::Status::unavailable;
}
SessionStatus NumericDesktopHost::query_numeric(const EndpointIdentity& endpoint,DeliveredNumericFrame& frame,std::uint64_t* ordinal,std::uint64_t* filled_count){
 auto status=SessionStatus::unavailable;
 impl_->call([&]{if(impl_->local)status=impl_->local->query_numeric(endpoint,frame,ordinal,filled_count);});
 return status;
}
bool NumericDesktopHost::listen(QHostAddress address,quint16 port,bool mutations){bool ok=false;impl_->call([&]{if(impl_->local){if(!impl_->server)impl_->server=std::make_unique<NumericControlServer>(*impl_->local);ok=impl_->server->listen(address,port,mutations);}});return ok;}
quint16 NumericDesktopHost::server_port()const{quint16 port=0;impl_->call([&]{if(impl_->server)port=impl_->server->port();});return port;}
void NumericDesktopHost::close_server(){impl_->call([&]{if(impl_->server)impl_->server->close();});}
QJsonObject NumericDesktopHost::routing_diagnostics()const{QJsonObject result;impl_->call([&]{if(impl_->routing)result=impl_->routing->diagnostics();});return result;}
QJsonObject NumericDesktopHost::control_diagnostics()const{QJsonObject result;impl_->call([&]{if(impl_->server)result=impl_->server->diagnostics();});return result;}
}
