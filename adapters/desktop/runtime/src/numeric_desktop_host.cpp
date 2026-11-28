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
struct NumericDesktopHost::Impl {
 desktop::ProcessingTimerPolicy timer_policy;
 NumericDesktopHost& owner;QThread thread;QPointer<QObject> worker=new QObject;QSemaphore started;
 std::unique_ptr<EnginePort> endpoint;NumericEngine* local=nullptr;
 NumericRoutingAdapter* routing=nullptr;std::unique_ptr<AggregatorClient> registry;
 std::unique_ptr<NumericControlServer> server;
 mutable std::mutex mutex;EngineSnapshot cache;QString cached_network_warning;bool pending=false,retired=false,snapshot_dirty=true;
 struct SubmittedRequest {quint64 endpoint_id=0,public_id=0;};
 std::size_t outstanding=0;std::array<SubmittedRequest,128> submitted{};quint64 next_public_id=0;
 struct ComputeCompletion {quint64 id=0;std::function<void(const EngineReply&)> callback;};
 std::array<ComputeCompletion,128> compute_completions;
 std::uint64_t data_generation=0;
 std::atomic<PortDeliveryMode> delivery_mode{PortDeliveryMode::Unsupported};
 NumericDeliveryMailbox<EngineReply,128> replies;
 // GUI leases cannot exhaust the engine's128-slot arena and starve network
 // peers while drawing is paused. Preserve newest data and terminal markers.
 NumericDeliveryMailbox<DeliveredNumericFrame,32> frames;
 // Only endpoint service ages grow with subscription metadata, never frame
 // ownership. Prefer endpoints least recently offered to the GUI when a
 // producing cohort exceeds the fixed 32 owning slots.
 std::vector<std::uint64_t> preview_service_age;std::uint64_t preview_service_serial=0;
 NumericDeliveryMailbox<DeliveredNumericHistoryRow,8> histories;
 struct HistorySnapshot {DeliveredNumericFrame frame;std::uint64_t ordinal,filled_count;bool explicit_history=true;};
 NumericDeliveryMailbox<HistorySnapshot,8> history_snapshots;
 std::vector<EndpointIdentity> selected;
 struct ResumeBaseline {EndpointIdentity endpoint;std::uint64_t ordinal,producer_epoch,generation;};
 std::vector<ResumeBaseline> resumed_ordinals;
 bool history_resync=false,resync_inflight=false,resync_all=false;quint64 resync_request=0;
 std::vector<EndpointIdentity> resync_endpoints;
 struct LocalSnapshotQuery {std::vector<EndpointIdentity> endpoints;std::uint64_t generation;NumericEngine::QueryIdentity identity;std::size_t next=0;bool waiting_for_compute=false;};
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
 void schedule_locked(){if(pending||retired)return;pending=true;QMetaObject::invokeMethod(&owner,[this]{drain();},Qt::QueuedConnection);}
 void fence_pending_graph() {
  ++data_generation;frames.clear();histories.clear();history_snapshots.clear();
  history_resync=!selected.empty();resync_all=history_resync;resync_endpoints.clear();
  if(history_resync)schedule_locked();
 }
 void update_cache_locked(EngineSnapshot value,QString warning){
  const auto analyzer=value.statuses.value("analyzer").state;
  const bool graph_changed=value.epoch!=cache.epoch||value.graph_revision!=cache.graph_revision;
  const bool stopped=analyzer==State::Stopped&&cache.statuses.value("analyzer").state!=State::Stopped;
  if(graph_changed||stopped){
   ++data_generation;frames.clear();histories.clear();history_snapshots.clear();
   history_resync=graph_changed&&analyzer!=State::Stopped&&!selected.empty();
   resync_all=history_resync;resync_endpoints.clear();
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
  value.request_id=id->public_id;*id={};
  // Every admitted request retains its reserved, correlated completion.
  replies.push(std::move(value));schedule_locked();
 }
 void dispatch(quint64 request_id,EngineCommand command) {
  const auto endpoint_id=endpoint->submit(std::move(command));
  if(endpoint_id){
   const auto slot=std::find_if(submitted.begin(),submitted.end(),[](const auto& entry){return !entry.endpoint_id;});
   *slot={endpoint_id,request_id};
   return;
  }
  std::lock_guard lock(mutex);
  replies.push({request_id,false,QStringLiteral("Application endpoint rejected dispatch"),cache});
  schedule_locked();
 }
 std::size_t selected_index(const EndpointIdentity& id) const {
  const auto at=std::lower_bound(selected.begin(),selected.end(),id);
  return at!=selected.end()&&*at==id?std::size_t(at-selected.begin()):selected.size();
 }
 void coalesce_preview(const EndpointIdentity& endpoint) {
  const auto count=frames.size();
  for(std::size_t i=0;i<count;++i){auto previous=frames.pop();
   if(previous&&(!previous->context||previous->context->endpoint!=endpoint))frames.push(std::move(*previous));}
 }
 std::pair<std::size_t,std::uint64_t> preview_eviction_candidate() {
  std::size_t victim=0;std::uint64_t newest=0;
  for(std::size_t i=0;i<32;++i){auto previous=frames.pop();
   const auto index=previous&&previous->context?selected_index(previous->context->endpoint):selected.size();
   const auto age=index<preview_service_age.size()?preview_service_age[index]:UINT64_MAX;
   if(age>=newest){newest=age;victim=i;}if(previous)frames.push(std::move(*previous));}
  return {victim,newest};
 }
 bool reserve_preview_slot(std::size_t incoming) {
  if(frames.size()!=32)return true;
  const auto [victim,newest]=preview_eviction_candidate();
  if(preview_service_age[incoming]>=newest)return false;
  for(std::size_t i=0;i<32;++i){auto previous=frames.pop();if(previous&&i!=victim)frames.push(std::move(*previous));}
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
 void publish(DeliveredNumericHistoryRow value){std::lock_guard lock(mutex);if(histories.size()==8){histories.pop();history_resync=true;resync_all=true;resync_endpoints.clear();}histories.push(std::move(value));schedule_locked();}
 void publish_history_snapshot(DeliveredNumericFrame value,std::uint64_t ordinal,std::uint64_t filled_count){std::lock_guard lock(mutex);if(history_snapshots.size()==8)history_snapshots.pop();history_snapshots.push({std::move(value),ordinal,filled_count});schedule_locked();}
 // One worker job and one coalesced pending resync, irrespective of GUI rate.
 // Only owning frames cross back; borrowed processing views stay in query_numeric.
 void query_local_snapshots(std::shared_ptr<LocalSnapshotQuery> query){
  QMetaObject::invokeMethod(worker,[this,query=std::move(query)]{run_local_snapshot_batch(query);},Qt::QueuedConnection);
 }
 bool collect_local_snapshot(LocalSnapshotQuery& query) {
    const auto& selectedEndpoint=query.endpoints[query.next];
    DeliveredNumericFrame full;std::uint64_t ordinal=0,filled_count=0;bool explicit_history=false;
    const auto status=local->query_numeric(selectedEndpoint,full,&ordinal,&filled_count,&explicit_history,query.identity);
    query.waiting_for_compute=status==SessionStatus::would_block;
    if(query.waiting_for_compute)return false;
    if(status!=SessionStatus::ok&&status!=SessionStatus::unavailable)return true;
    return publish_local_snapshot(query,{std::move(full),ordinal,filled_count,explicit_history});
 }
 bool publish_local_snapshot(const LocalSnapshotQuery& query,HistorySnapshot snapshot) {
    std::lock_guard lock(mutex);
    if(retired||query.generation!=data_generation)return false;
    if(!history_snapshots.push(std::move(snapshot)))return false;
    schedule_locked();
    return true;
 }
 void finish_local_snapshot_batch(std::shared_ptr<LocalSnapshotQuery> query,bool cancelled) {
   if(cancelled && local)local->cancel_numeric_queries(query->identity);
   std::lock_guard lock(mutex);
   if(cancelled)query->next=query->endpoints.size();
   local_query=query;local_query_ready=true;
   if(!retired)schedule_locked();
 }
 enum class SnapshotTurn {Ready,Full,Cancelled};
 SnapshotTurn local_snapshot_turn(const LocalSnapshotQuery& query) {
   std::lock_guard lock(mutex);
   if(retired||query.generation!=data_generation)return SnapshotTurn::Cancelled;
   return history_snapshots.size()==8?SnapshotTurn::Full:SnapshotTurn::Ready;
 }
 void retry_local_snapshot(const std::shared_ptr<LocalSnapshotQuery>& query) {
   QTimer::singleShot(8,worker,[this,query]{run_local_snapshot_batch(query);});
 }
 void run_local_snapshot_batch(std::shared_ptr<LocalSnapshotQuery> query) {
   bool cancelled=false;
   for(std::size_t batch=0;batch<8&&query->next<query->endpoints.size();++batch){
    const auto turn=local_snapshot_turn(*query);
    if(turn!=SnapshotTurn::Ready){cancelled=turn==SnapshotTurn::Cancelled;break;}
    if(collect_local_snapshot(*query)){++query->next;continue;}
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
 bool current_delivery(std::uint64_t generation,DeliveryStamp delivery) const {
  std::lock_guard lock(mutex);
  return generation==data_generation&&delivery.epoch==cache.epoch&&
         delivery.graph_revision==cache.graph_revision&&cache.statuses.value("analyzer").state!=State::Stopped;
 }
 bool current_history_snapshot(std::uint64_t generation,const HistorySnapshot& snapshot) const {
  std::lock_guard lock(mutex);
  return generation==data_generation&&snapshot.frame.delivery.epoch==cache.epoch&&
         snapshot.frame.delivery.graph_revision==cache.graph_revision&&cache.statuses.value("analyzer").state!=State::Stopped;
 }
 bool accept_history_resume_baseline(const HistorySnapshot& snapshot,const SessionFrameStamp& stamp) {
  auto found=std::find_if(resumed_ordinals.begin(),resumed_ordinals.end(),[&](const auto& item){return item.endpoint==snapshot.frame.context->endpoint;});
  if(found!=resumed_ordinals.end()&&found->producer_epoch==stamp.producer_epoch&&found->generation==stamp.generation&&
     !stamp.discontinuity&&snapshot.ordinal<found->ordinal)return false;
  ResumeBaseline baseline{snapshot.frame.context->endpoint,snapshot.ordinal,stamp.producer_epoch,stamp.generation};
  if(found==resumed_ordinals.end())resumed_ordinals.push_back(std::move(baseline));else *found=std::move(baseline);
  return true;
 }
 void restore_history_snapshot(HistorySnapshot snapshot,std::uint64_t generation,const DrainHandlers& handlers) {
  if(!current_history_snapshot(generation,snapshot)||!snapshot.frame.context||!snapshot.frame.frame)return;
  const auto numeric=snapshot.frame.frame.description();
  if(!snapshot.explicit_history && (!numeric || !numeric->ring_history)){
   if(handlers.frame&&handlers.frame_version==frame_generation)handlers.frame(std::move(snapshot.frame));
   return;
  }
  if(!accept_history_resume_baseline(snapshot,snapshot.frame.frame.stamp()))return;
  if(handlers.history_snapshot&&handlers.history_snapshot_version==history_snapshot_generation)
   handlers.history_snapshot(std::move(snapshot.frame),snapshot.ordinal,snapshot.filled_count);
 }
 void begin_history_resync(std::uint64_t& generation,bool& resume,std::vector<EndpointIdentity>& endpoints) {
  std::lock_guard lock(mutex);generation=data_generation;
  if(history_resync&&!resync_inflight){resume=true;history_resync=false;resync_inflight=true;
   // A full recovery covers discarded notices. Selective recovery must keep
   // notices for other endpoints, including their final isolated update.
   if(resync_all)histories.clear();
   if(resync_all&&local)endpoints=selected;
   else if(!resync_all)endpoints=std::move(resync_endpoints);
   resync_all=false;resync_endpoints.clear();}
 }
 void request_history_resync(bool resume,std::vector<EndpointIdentity> endpoints,std::uint64_t generation) {
  if(resume&&local)query_local_snapshots(std::make_shared<LocalSnapshotQuery>(LocalSnapshotQuery{std::move(endpoints),generation,{{},++next_local_snapshot}}));
  else if(resume)QMetaObject::invokeMethod(worker,[this,endpoints=std::move(endpoints)]() mutable {
   EngineCommand command;command.snapshot_endpoints=std::move(endpoints);
   const auto id=endpoint->submit(std::move(command));std::lock_guard lock(mutex);
   resync_request=id;if(!id)resync_inflight=false;
  },Qt::QueuedConnection);
 }
 struct DeliveryBatch {
  std::optional<EngineReply> reply;
  std::optional<DeliveredNumericFrame> frame;
  std::optional<DeliveredNumericHistoryRow> history;
  std::uint64_t generation=0;
 };
 void mark_preview_serviced(const DeliveredNumericFrame& frame) {
  if(!frame.context||frame.delivery.epoch!=cache.epoch||frame.delivery.graph_revision!=cache.graph_revision)return;
  const auto at=std::lower_bound(selected.begin(),selected.end(),frame.context->endpoint);
  if(at==selected.end()||*at!=frame.context->endpoint)return;
  if(preview_service_serial==UINT64_MAX){std::fill(preview_service_age.begin(),preview_service_age.end(),0);preview_service_serial=0;}
  preview_service_age[std::size_t(at-selected.begin())]=++preview_service_serial;
 }
 DeliveryBatch pop_delivery_batch() {
  std::lock_guard lock(mutex);DeliveryBatch batch;
  batch.reply=replies.pop();batch.frame=frames.pop();batch.history=histories.pop();batch.generation=data_generation;
  if(batch.reply){--outstanding;batch.reply->snapshot=cache;}
  if(batch.frame)mark_preview_serviced(*batch.frame);
  return batch;
 }
 void deliver_compute_reply(const EngineReply& reply) {
  const auto found=std::find_if(compute_completions.begin(),compute_completions.end(),[&](const auto& value){return value.id==reply.request_id;});
  if(found==compute_completions.end())return;
  auto callback=std::move(found->callback);*found={};if(callback)callback(reply);
 }
 void deliver_history_row(DeliveredNumericHistoryRow history,const DrainHandlers& handlers) {
  auto prior=std::find_if(resumed_ordinals.begin(),resumed_ordinals.end(),[&](const auto& item){return history.compact.context&&item.endpoint==history.compact.context->endpoint;});
  bool changed=history.event!=NumericHistoryEvent::Row;
  if(prior!=resumed_ordinals.end()&&history.compact.frame){const auto stamp=history.compact.frame.stamp();
   changed|=stamp.producer_epoch!=prior->producer_epoch||stamp.generation!=prior->generation||stamp.discontinuity;}
  if(changed&&prior!=resumed_ordinals.end()){resumed_ordinals.erase(prior);prior=resumed_ordinals.end();}
  if(history.event!=NumericHistoryEvent::Row||prior==resumed_ordinals.end()||history.accepted_row_ordinal>prior->ordinal)
   handlers.history(std::move(history));
 }
 bool deliver_batch(DeliveryBatch batch,const DrainHandlers& handlers,QPointer<NumericDesktopHost> guard) {
  deliver_batch_reply(batch,handlers,guard);
  if(!guard)return false;
  if(batch.frame&&handlers.frame&&handlers.frame_version==frame_generation&&current_delivery(batch.generation,batch.frame->delivery))
   handlers.frame(std::move(*batch.frame));
  if(!guard)return false;
  if(batch.history&&handlers.history&&handlers.history_version==history_generation&&
     current_delivery(batch.generation,batch.history->compact.delivery))deliver_history_row(std::move(*batch.history),handlers);
  return bool(guard);
 }
 void deliver_batch_reply(DeliveryBatch& batch,const DrainHandlers& handlers,const QPointer<NumericDesktopHost>& guard) {
  if(!batch.reply)return;
  deliver_compute_reply(*batch.reply);
  if(guard&&handlers.reply&&handlers.reply_version==reply_generation)handlers.reply(std::move(*batch.reply));
 }
 void continue_local_query() {
  std::shared_ptr<LocalSnapshotQuery> continuation;
  {std::lock_guard lock(mutex);if(local_query_ready){local_query_ready=false;
    if(local_query->next==local_query->endpoints.size()){local_query.reset();resync_inflight=false;if(history_resync)schedule_locked();}
    else continuation=local_query;}}
  if(continuation)query_local_snapshots(std::move(continuation));
 }
 bool drain_history_deliveries(const DrainHandlers& handlers,QPointer<NumericDesktopHost> guard,std::uint64_t resumeGeneration,const QElapsedTimer& budget) {
  for(std::size_t i=0;i<8&&!budget.hasExpired(2);++i){std::optional<HistorySnapshot> full;{std::lock_guard lock(mutex);full=history_snapshots.pop();}
   if(!full)break;restore_history_snapshot(std::move(*full),resumeGeneration,handlers);if(!guard)return false;}
  return true;
 }
 bool drain_owning_deliveries(const DrainHandlers& handlers,QPointer<NumericDesktopHost> guard,std::uint64_t resumeGeneration,const QElapsedTimer& budget) {
  if(!drain_history_deliveries(handlers,guard,resumeGeneration,budget))return false;
  for(std::size_t i=0;i<128&&!budget.hasExpired(2);++i){auto batch=pop_delivery_batch();
   if(!batch.reply&&!batch.frame&&!batch.history)break;
   if(!deliver_batch(std::move(batch),handlers,guard))return false;}
  return true;
 }
 std::uint64_t prepare_history_resync() {
  std::uint64_t resumeGeneration;bool resume=false;std::vector<EndpointIdentity> endpoints;
  begin_history_resync(resumeGeneration,resume,endpoints);
  if(resumed_generation!=resumeGeneration){resumed_generation=resumeGeneration;resumed_ordinals.clear();}
  request_history_resync(resume,std::move(endpoints),resumeGeneration);
  return resumeGeneration;
 }
 std::optional<EngineSnapshot> take_pending_snapshot() {
  std::lock_guard lock(mutex);pending=false;
  if(!snapshot_dirty)return std::nullopt;
  snapshot_dirty=false;return cache;
 }
 void finish_drain() {
  bool snapshots_empty;
  {std::lock_guard lock(mutex);snapshots_empty=history_snapshots.size()==0;
   if(replies.size()||frames.size()||histories.size()||!snapshots_empty||snapshot_dirty)schedule_locked();}
  if(snapshots_empty){
   continue_local_query();
   // Releasing the owning batch may unblock a coalesced local request.
   // Start it in this drain instead of waiting for another GUI event turn.
   if(local)prepare_history_resync();
  }
 }
 void drain(){QPointer<NumericDesktopHost> guard(&owner);const auto handlers=capture_handlers();
  core::perf::Scope profile(core::perf::Stage::GuiDeliveryDrain);
  const auto state=take_pending_snapshot();
  if(state&&handlers.snapshot&&handlers.snapshot_version==snapshot_generation)handlers.snapshot(*state);if(!guard)return;
  QElapsedTimer budget;budget.start();
  const auto resumeGeneration=prepare_history_resync();
  if(!drain_owning_deliveries(handlers,guard,resumeGeneration,budget))return;
  // A worker batch cannot overwrite other selected endpoints while the GUI is
  // paused. Advance only after this bounded owning batch has been consumed.
  finish_drain();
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
  local=engine.get();
  registry=std::make_unique<AggregatorClient>(AggregatorClientConfig{QUuid::createUuid(),ComponentType::data_sink,0});
  auto next_routing=std::make_unique<NumericRoutingAdapter>(*engine,registry.get());
  routing=next_routing.get();auto* routes=routing;
  engine->set_adapter_handlers(std::move(next_routing),
   {[routes](const QJsonObject& graph,QString* error){return routes->validate_graph_routes(graph,error);},
    [routes](const QJsonObject& graph){routes->configure_graph_routes(graph);},
    [routes](const QJsonObject& config,QString* error){return routes->configure(config,error);},
    [routes]{return routes->diagnostics().value("error").toString();}});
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
  {std::lock_guard lock(mutex);if(selected==endpoints)return true;}
  if(!endpoint->subscribe_numeric_frames(endpoints,&error))return false;
  std::lock_guard lock(mutex);
  selected=std::move(endpoints);preview_service_age.assign(selected.size(),0);preview_service_serial=0;
  ++data_generation;frames.clear();histories.clear();history_snapshots.clear();history_resync=!selected.empty();
  resync_all=history_resync;resync_endpoints.clear();
  schedule_locked();return true;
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

quint64 NumericDesktopHost::submit(EngineCommand command){
 std::lock_guard lock(impl_->mutex);
 if(impl_->outstanding==impl_->submitted.size()||impl_->retired)return 0;
 const auto id=++impl_->next_public_id;
 const bool changes_graph=command.kind==EngineCommand::ApplyGraph || command.kind==EngineCommand::ApplyPrepared;
 ++impl_->outstanding;
 if(QMetaObject::invokeMethod(impl_->worker,[state=impl_.get(),id,command=std::move(command)]() mutable {
   state->dispatch(id,std::move(command));
  },Qt::QueuedConnection)){
  if(changes_graph)impl_->fence_pending_graph();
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
void NumericDesktopHost::set_reply_handler(std::function<void(EngineReply)> f){++impl_->reply_generation;impl_->reply_handler=std::move(f);}
void NumericDesktopHost::set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> f){++impl_->frame_generation;impl_->frame_handler=std::move(f);}
void NumericDesktopHost::set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> f){++impl_->history_generation;impl_->history_handler=std::move(f);}
void NumericDesktopHost::set_numeric_history_snapshot_handler(std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> f){++impl_->history_snapshot_generation;impl_->history_snapshot_handler=std::move(f);}
void NumericDesktopHost::request_numeric_snapshots(){std::lock_guard lock(impl_->mutex);impl_->history_resync=true;impl_->resync_all=true;impl_->resync_endpoints.clear();impl_->schedule_locked();}
void NumericDesktopHost::request_numeric_snapshot(const EndpointIdentity& endpoint){
 std::lock_guard lock(impl_->mutex);
 if(std::find(impl_->selected.begin(),impl_->selected.end(),endpoint)==impl_->selected.end())return;
 impl_->history_resync=true;
 if(!impl_->resync_all && std::find(impl_->resync_endpoints.begin(),impl_->resync_endpoints.end(),endpoint)==impl_->resync_endpoints.end())
  impl_->resync_endpoints.push_back(endpoint);
 impl_->schedule_locked();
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
 std::sort(endpoints.begin(),endpoints.end());endpoints.erase(std::unique(endpoints.begin(),endpoints.end()),endpoints.end());
 {
  std::lock_guard lock(impl_->mutex);
  if(impl_->selected==endpoints){if(error)error->clear();return true;}
 }
 bool ok=false;QString e;impl_->call([&]{ok=impl_->subscribe_frames(std::move(endpoints),e);});
 if(error)*error=e;return ok;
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
