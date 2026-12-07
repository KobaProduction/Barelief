#include <pipeline/session_frame_access.h>
#include <pipeline/graph_editor_access.h>
#include <desktop/numeric_source_format.h>
#include <desktop/numeric_graph_budget.h>
#include "numeric_engine_ingress.h"
#include "numeric_ready_workers.h"
#if BARELIEF_DEV_TELEMETRY && defined(_WIN32)
#include "numeric_ready_phase_trace.h"
#endif
#include <pipeline/numeric_engine.h>
#include <desktop/numeric_project_document.h>
#include <control/numeric_remote_support.h>
#include <dataflow_runtime/runtime.h>
#include <desktop/numeric_dsp_profile.h>
#include <QJsonDocument>
#include <QDebug>
#include <QJsonArray>
#include <QTimer>
#include <core/performance.h>
#include <QMetaObject>
#include <QUdpSocket>
#include <graph_core/frame_contract.h>
#include <graph_core/frame_exchange.h>
#include <graph_core/processing_values.h>
#include <chrono>
#include <array>
#include <map>
#include <mutex>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <QPointer>
#include <limits>
#include <cmath>
#include <stdexcept>
#include "numeric_cold_thread.h"
#include "numeric_cold_reaper.h"

namespace pipeline {
namespace frames=graph_core::frames;
namespace {
using namespace numeric_engine_detail;
std::size_t delivery_reservation(std::size_t slot_count,std::size_t payload,std::size_t metadata) {
    auto limits=desktop::numeric_profile::frame_limits;
    limits.max_payload_bytes=payload;limits.max_metadata_bytes=metadata;
    const auto bytes=frames::Pool::reservation_bytes(slot_count,limits);
    if(!bytes)throw std::length_error("Desktop delivery reservation overflow");
    return *bytes;
}
dataflow_runtime::NumericRuntimeProfile desktop_profile() {
    // Process admission charges bounded delivery and control ownership ceilings
    // separately from the graph's plan/payload/scratch. These are reservations,
    // not an assertion that each ceiling is allocated at startup.
    const std::size_t fixed=2*delivery_reservation(DeliveryArena::slot_count,DeliveryArena::payload_bytes,DeliveryArena::metadata_bytes)
        +delivery_reservation(HistorySnapshotArena::slot_count,HistorySnapshotArena::payload_bytes,HistorySnapshotArena::metadata_bytes)
        +(384+48)*1024*1024+remote_numeric::ControlTransportReservationBytes+sizeof(DeliveryHub::ProjectionState);
    auto profile=dataflow_runtime::NumericRuntimeProfile{{desktop::NumericGraphBudget::nodes,desktop::NumericGraphBudget::edges,desktop::NumericGraphBudget::ports_per_node,32,1024*1024,4*1024*1024,{}},
        {{desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::payload_bytes,1024*1024},fixed,desktop::NumericFrameBudget::payload_bytes},
        {32768,8,262144,262144,16*1024*1024},{true,true,true},true};
    graph_core::processing_values::set_frame_limits(profile.admission,frame_limits);
    profile.owned_history_ingress_budget=dataflow_runtime::OwnedHistoryIngressBudget{4*1024*1024,64*1024};
    profile.shared_silence_bytes=0;
    profile.captured_loopback_phase=true;
    profile.monotonic_nanoseconds=[](void*) noexcept -> std::uint64_t {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    return desktop::with_numeric_dsp(std::move(profile));
}
void reserve_desktop_resources(dataflow_runtime::NumericRuntimeProfile& profile,std::size_t envelope) {
    constexpr auto ordinary=remote_numeric::DesktopControlEnvelopeBytes;
    constexpr auto worker_reservation=(MaximumComputeWorkers+2)*(NumericReadyWorkers::stack_bytes+64*1024);
    if(worker_reservation>SIZE_MAX-profile.resources.retained_working_bytes)throw std::invalid_argument("Worker reservation overflow");
    profile.resources.retained_working_bytes+=worker_reservation;
    // Conservative cold ownership for graph/capability projection and the two
    // codec workspaces; ordinary transport reservations remain unchanged.
    const auto extra=4*(envelope-ordinary);
    if(extra>SIZE_MAX-profile.resources.retained_working_bytes)throw std::invalid_argument("Local CONTROL reservation overflow");
    profile.resources.retained_working_bytes+=extra;
    if(profile.resources.retained_working_bytes>profile.resources.max_peak_bytes)throw std::invalid_argument("Local CONTROL reservation exceeds process budget");
}
dataflow_runtime::NumericRuntimeProfile selected_profile(NumericEngine::ProfileDecorator decorate,std::size_t envelope,
    dataflow_runtime::ReadyTaskExecutor* workers,unsigned worker_budget) {
    if(envelope<remote_numeric::DesktopControlEnvelopeBytes || envelope>16*1024*1024)
        throw std::invalid_argument("Local CONTROL envelope must be4..16MiB");
    auto profile=decorate?decorate(desktop_profile()):desktop_profile();
    if(!valid_compute_workers(worker_budget))throw std::invalid_argument("Compute worker count must be1..16");
    profile.ready_task_executor=workers;
    profile.projection_slots=DeliveryHub::projection_slots;
    // Reserve the reconfiguration ceiling. The coordinator consumes no permit.
    profile.ready_task_workers=MaximumComputeWorkers;
    profile.ready_task_slots=std::max(profile.ready_task_slots,std::size_t(MaximumComputeWorkers));
    if(!profile.source_terminal_slots)profile.source_terminal_slots=MaximumComputeWorkers;
    reserve_desktop_resources(profile,envelope);
    return profile;
}

}

namespace {
std::optional<AudioSourceKind> physical_capture_kind(const domain::ConfiguredProcessingNode& source) {
    const auto kind=domain::audio_capture_source_kind(source);
    if(!kind)return {};
    return *kind==0?AudioSourceKind::SystemOutput:AudioSourceKind::Microphone;
}
std::optional<EngineDiagnostic> invalid_capture_kind(const domain::NumericProcessingGraph& graph) {
    for(const auto& source:graph.nodes)if(source.kind=="AudioSource" && !physical_capture_kind(source))
        return EngineDiagnostic{GraphError::InvalidParameters,source.id,0,{},GraphReason::None,"source"};
    return {};
}
std::optional<AudioCaptureDevice> native_capture_device(AudioSourceKind kind,domain::NodeId id,
    const std::map<domain::NodeId,QString>& devices) {
    const auto configured=devices.find(id);
    auto endpoint=query_audio_capture_device(kind,configured==devices.end()?QString{}:configured->second);
    if(!endpoint || !endpoint->native_channels || !endpoint->native_sample_rate)return {};
    return endpoint;
}
bool capture_failure(QString* error,const QString& message) {
    if(error)*error=message;
    return false;
}
QJsonObject scheduler_json(const dataflow_runtime::SchedulerDiagnostics& d) {
    const auto count=[](std::uint64_t value){return QString::number(qulonglong(value));};
    return {{"accepted",count(d.accepted)},{"not_accepted",count(d.not_accepted)},{"rejected",count(d.rejected)},
        {"terminal",count(d.terminal)},{"failed",count(d.failed)},{"cancelled",count(d.cancelled)},{"stale",count(d.stale)},
        {"dropped_packets",count(d.dropped_packets)},{"dropped_samples",count(d.dropped_samples)},
        {"active_tasks",count(d.active_tasks)},{"peak_tasks",count(d.peak_tasks)},{"task_capacity",count(d.task_capacity)},
        {"active_ingress",count(d.active_ingress)},{"peak_ingress",count(d.peak_ingress)},{"ingress_capacity",count(d.ingress_capacity)},
        {"ready",count(d.ready)},{"finished",count(d.finished)},{"ready_capacity",count(d.ready_capacity)},
        {"peak_ready",count(d.peak_ready)},{"peak_finished",count(d.peak_finished)},
        {"prepared_reserved_bytes",count(d.prepared_reserved_bytes)},{"active_output_leases",count(d.active_output_leases)},
        {"peak_output_leases",count(d.peak_output_leases)},{"active_projections",count(d.active_projections)},
        {"peak_projections",count(d.peak_projections)},{"projection_capacity",count(d.projection_capacity)},
        {"active_result_records",count(d.active_result_records)},{"result_record_capacity",count(d.result_record_capacity)},
        {"waiting_result_routes",count(d.waiting_result_routes)},{"peak_waiting_result_routes",count(d.peak_waiting_result_routes)},
        {"dispatcher_passes",count(d.dispatcher_passes)},{"dispatcher_candidates",count(d.dispatcher_candidates)}};
}
bool output_uses_native_rate(const domain::ProcessingPort& port,std::uint32_t rate) {
    const auto contract=frames::describe(port.contract);
    const auto* numeric=std::get_if<frames::NumericContract>(&contract);
    return numeric && numeric->clock.sample_rate==rate;
}
bool resolve_capture_source(domain::NumericProcessingGraph& graph,const domain::ConfiguredProcessingNode& source,
    const domain::ProcessingAdmissionLimits& admission,const std::map<domain::NodeId,QString>& devices,QString* error) {
    const auto kind=physical_capture_kind(source);
    if(!kind)return capture_failure(error,QStringLiteral("Invalid physical source kind"));
    const auto endpoint=native_capture_device(*kind,source.id,devices);
    if(!endpoint)return true;
    return desktop::resolve_numeric_source_format(graph,source.id,endpoint->native_sample_rate,
        endpoint->native_channels,admission,error);
}
bool copy_capture_candidate(const domain::NumericProcessingGraph& graph,domain::NumericProcessingGraph& out,
    const domain::ProcessingAdmissionLimits& admission,QString* error) {
    if(graph_core::processing_values::copy_admitted_execution_graph(graph,admission,out)==Status::ok)return true;
    return capture_failure(error,QStringLiteral("Processing graph exceeds execution admission limits"));
}
}
bool resolve_native_capture_graph(const domain::NumericProcessingGraph& graph,domain::NumericProcessingGraph& out,
    const domain::ProcessingAdmissionLimits& admission,
    const std::map<domain::NodeId,QString>& devices,QString* error) {
    if(error)error->clear();
    if(invalid_capture_kind(graph))return capture_failure(error,QStringLiteral("Invalid physical source kind"));
    domain::NumericProcessingGraph candidate;
    if(!copy_capture_candidate(graph,candidate,admission,error))return false;
    for(const auto& source:graph.nodes) {
        if(source.kind=="AudioSource" && !resolve_capture_source(candidate,source,admission,devices,error))return false;
    }
    out=std::move(candidate);
    return true;
}

struct NumericEngine::Impl final : graph_core::PlatformGraphRuntime,graph_core::ControlClock {
    NumericEngine& owner;
    const std::size_t local_control_envelope_bytes;
    std::atomic_bool ready_commit_posted=false;
#if BARELIEF_DEV_TELEMETRY && defined(_WIN32)
    // Keep diagnostic storage alive until after the workers and owner are done.
    std::unique_ptr<NumericReadyPhaseTrace> ready_phase_trace;
#endif
    NumericReadyWorkers workers;
    NumericColdThread cold_thread;
    std::atomic_uint64_t retirement_epoch=0;
    NumericColdReaper cold_reaper{cold_thread,[this]{retirement_epoch.fetch_add(1,std::memory_order_release);post_ready_commit();}};
    const dataflow_runtime::NumericRuntimeProfile profile;
    ExecutionBoundary execution;
    std::mutex& mutex;
    EngineSnapshot& state;
    bool analyzer_run_requested=false;
    QString worker_start_error;
    dataflow_runtime::GraphExecutor& executor;
    DeliveryHub delivery;
    SourceIngress ingress;
    static bool transport_supported(const domain::ResolvedProcessingNode& node) noexcept {
        if(node.kind!="NetworkInput" && node.kind!="NetworkOutput")return true;
        for(const auto& port:node.kind=="NetworkInput"?node.outputs:node.inputs) {
            if(!transport_port_supported(node.id,port))return false;
        }
        return true;
    }
    static bool transport_port_supported(domain::NodeId node,const domain::ProcessingPort& port) noexcept {
        namespace nd=graph_core::frame_exchange;
        nd::Message marker;marker.kind=nd::Kind::Unavailable;marker.endpoint={"transport",node,nd::Direction::Input,port.id};
        marker.delivery={1,1,1,1,1,1,0};marker.frame.stamp.available=false;marker.frame.stamp.stream_id="transport";
        marker.contract=frames::describe(port.contract);
        if(auto* numeric=std::get_if<frames::NumericContract>(&marker.contract)) {
            if(numeric->representation.encoding==frames::StorageEncoding::Native)
                numeric->representation.encoding=frames::StorageEncoding::FixedLittleEndian;
        }
        return bool(nd::measure(marker,nd::desktop_limits()));
    }
    domain::NumericDeviceCapabilities device_capabilities() const noexcept {
        return {this,[](const void* context,const domain::ResolvedProcessingNode& node,const domain::ProcessingResourceProfile& resources) noexcept {
            const auto& impl=*static_cast<const Impl*>(context);
            if(!SourceIngress::physical_supported(node) || !transport_supported(node))return domain::ProcessingSupport{};
            const auto actual=dataflow_runtime::PreparedGraph::numeric_capabilities(impl.profile);
            return actual.query(actual.context,node,resources);
        },dataflow_runtime::PreparedGraph::numeric_capabilities(profile).profile};
    }
    graph_core::GraphLifecycle lifecycle{*this,*this,device_capabilities(),{profile.admission,profile.resources}};
    graph_core::GraphLifecycleControlPort runtime{lifecycle};
    graph_core::ProcessingCapabilities caps;
    std::array<graph_core::ControlSessionSlot,8> sessions{};
    std::unique_ptr<graph_core::ProcessingControlService> service;
    graph_core::SessionIdentity local{};
    struct PublicPreparation {
        std::uint64_t token=0;
        std::string graph;
        std::map<domain::NodeId,QString> devices;
        QJsonObject adapters;
    };
    std::optional<PublicPreparation> public_preparation;
    const std::map<domain::NodeId,QString>* preparing_capture_devices=nullptr;
    std::mutex control_mutex;
    std::uint64_t next_reply_check=0,next_diagnostics_ns=0,rate_graph_revision=0;
    struct RateInterval {
        double seconds=0.;
        std::uint64_t published=0;
        double hz() const noexcept {return seconds>0.?double(published)/seconds:0.;}
    };
    struct RateWindow {
        std::array<RateInterval,4> intervals{};
        std::size_t next=0;
        void add(RateInterval interval) noexcept {
            intervals[next]=interval;
            next=(next+1)%intervals.size();
        }
        QJsonObject diagnostics() const {
            RateInterval total;
            for(const auto& interval:intervals){
                total.seconds+=interval.seconds;
                total.published+=interval.published;
            }
            return {{"processing_hz",total.hz()},{"measurement_seconds",total.seconds},
                    {"published",QString::number(total.published)}};
        }
    };
    struct RateReference {
        domain::NodeId node=-1;int priority=0;
        RateInterval interval;QString basis;
        std::uint64_t measured_ns=0;
    };
    RateReference rate_reference;
    RateWindow rate_window;
    std::uint64_t last_output_rate_sample=0;
    struct RateBaseline {dataflow_runtime::NodeStats stats;std::uint64_t sampled_ns=0;};
    using RateBaselines=std::map<domain::NodeId,RateBaseline>;
    RateBaselines rate_baselines;
    std::map<std::uint64_t,std::function<bool(const domain::NumericProcessingGraph&)>> control_reply_checks;
    std::unique_lock<std::mutex> pending_commit;
    std::uint64_t control_request=0,public_request=0;
    struct PendingCommand {
        quint64 id=0;EngineCommand request;
        bool credit_wait=false;std::uint64_t credit_epoch=0;
        graph_core::CommandHeader preparation;
        std::uint64_t apply_token=0;
    };
    graph_core::CommandHeader public_prepare_request;
    std::uint64_t public_apply_token=0;
    quint64 dispatching_public_request=0;
    using AdmissionHold=ExecutionBoundary::Hold;
    struct HistoryReadPinTiming {
        std::uint64_t started=0,total=0,longest=0,count=0;
        void begin() noexcept {
            if(started)return;
            started=steady_ns();++count;
        }
        void end() noexcept {
            if(!started)return;
            const auto elapsed=steady_ns()-std::exchange(started,0);
            total+=elapsed;longest=std::max(longest,elapsed);
        }
        QJsonObject diagnostics() const {
            const auto elapsed=started?steady_ns()-started:0;
            return {{"count",QString::number(count)},{"total_ns",QString::number(total+elapsed)},
                {"max_ns",QString::number(std::max(longest,elapsed))},{"active",started!=0}};
        }
    } history_read_pin;
    struct ColdQuery {
        EndpointIdentity endpoint;
        std::shared_ptr<const NumericDeliveryContext> context;
        DeliveredNumericFrame frame;
        frames::View borrowed;
        DeliveryStamp delivery;
        std::optional<NumericEngine::QueryIdentity> identity;
        std::uint64_t generation=0,ordinal=0,filled=0;
        std::size_t extra_budget=0;
        Status status=Status::would_block;
        bool latest=false;
        ColdQuery(const EndpointIdentity& target,const std::optional<NumericEngine::QueryIdentity>& owner,bool preview)
            :endpoint(target),identity(owner),latest(preview){}
    };
    struct ColdWork {
        std::size_t reaper_slot=NumericColdReaper::capacity;
        quint64 public_request=0;
        std::shared_ptr<const graph_core::PreparedPlan> retained_plan;
        std::shared_ptr<graph_core::RuntimeContext> retained_context;
        std::optional<domain::NumericProcessingGraph> requested;
        std::optional<graph_core::PreparationRequest> requester;
        graph_core::ProcessingPreparationDefinition definition;
        graph_core::NumericRuntimeLimits limits,baseline;
        domain::NumericDeviceCapabilities configured;
        graph_core::LifecycleResult result;
        std::map<domain::NodeId,QString> devices;
        std::map<std::uint64_t,std::function<bool(const domain::NumericProcessingGraph&)>> reply_checks;
        dataflow_runtime::GraphExecutor::PreparationBase base;
        graph_core::PreparedExecution prepared;
        std::optional<graph_core::PreparedExecution> refresh_candidate;
        std::optional<dataflow_runtime::GraphExecutor::PreparedRefreshLease> refresh;
        std::optional<ColdQuery> query;
        std::mutex publication;
        Status status=Status::would_block;
        bool waiting_for_drain=false,finished=false;
        std::atomic_bool cancelled=false;
    };
    std::shared_ptr<ColdWork> cold_work;
    std::shared_ptr<ColdWork> prepared_retention;
    std::optional<ColdQuery> ready_query;
    std::optional<ColdQuery> reading_query;
    dataflow_runtime::GraphExecutor::PreparationBase shutdown_base;
    std::optional<PendingCommand> cold_command;
    bool awaiting_cold=false;
    bool awaiting_credit=false;
    std::uint64_t credit_wait_epoch=0;
    std::array<std::optional<PendingCommand>,128> commands;
    std::size_t command_head=0,command_count=0;
    bool command_posted=false,closing=false;
    QTimer timer;
    std::function<void(EngineSnapshot)> snapshot_handler;
    std::function<void(EngineReply)> reply_handler;
    QString network_error;
    std::uint64_t snapshot_generation=0,reply_generation=0;
    Impl(NumericEngine& target,AudioSourceFactory source,NumericEngine::ProfileDecorator decorate,std::size_t envelope,unsigned worker_budget,
        NumericEngine::ProjectionHooks hooks,NumericEngine::ComputeWorkerSetup setup):owner(target),local_control_envelope_bytes(envelope),
        workers([this]{post_ready_commit();},std::move(setup)),
        profile(selected_profile(std::move(decorate),envelope,configure_ready_executor(),worker_budget)),execution(target,profile),
        mutex(execution.mutex),state(execution.state),executor(execution.executor),delivery(execution,std::move(hooks)),ingress(execution,delivery,std::move(source)) {
        initialize_engine(worker_budget);
    }
    dataflow_runtime::ReadyTaskExecutor* configure_ready_executor() {
#if BARELIEF_DEV_TELEMETRY && defined(_WIN32)
        ready_phase_trace=NumericReadyPhaseTrace::prepare(workers);
        if(ready_phase_trace)return ready_phase_trace.get();
#endif
        return &workers;
    }
    void initialize_engine(unsigned worker_budget) {
        workers.start(worker_budget);
        state.compute_workers=worker_budget;
        ingress.snapshot_changed=[this]{if(snapshot_handler)snapshot_handler(owner.snapshot());};
        initialize_control_service();
        auto reply=command(graph_core::GetState{});project(reply);
        initialize_diagnostics_timer();
    }
    void commit_ready_locked() noexcept {
        executor.commit_frames({state.graph_revision,state.epoch},delivery.callbacks());
    }
    void release_admission_locked(AdmissionHold reason) noexcept {
        execution.release(reason);
        if(!execution.admission_closed())ingress.resume_capture_after_ready();
    }
    void post_ready_commit() noexcept {
        if(ready_commit_posted.exchange(true,std::memory_order_acq_rel))return;
        QMetaObject::invokeMethod(&owner,[this]{
            bool drained=false;
            {
                std::lock_guard lock(mutex);
                commit_ready_locked();
                // Recheck the queues after taking the notifications coalesced
                // during commit. Later completions can post their own turn.
                ready_commit_posted.exchange(false,std::memory_order_acq_rel);
                if(executor.has_ready_completions())post_ready_commit();
                drained=!executor.has_pending_tasks();
                ingress.resume_capture_after_ready();
            }
            if(drained)resume_cold_admission();
            schedule_commands();
        },Qt::QueuedConnection);
    }
    void schedule_commands() {
        if(closing || command_posted || (!command_count && !cold_command))return;
        command_posted=true;
        QMetaObject::invokeMethod(&owner,[this]{dispatch_next_command();},Qt::QueuedConnection);
    }
    static bool needs_quiescence(EngineCommand::Kind kind) noexcept {
        return kind==EngineCommand::ApplyGraph || kind==EngineCommand::ApplyPrepared ||
            kind==EngineCommand::PrepareGraph || kind==EngineCommand::ValidateGraph || kind==EngineCommand::ConfigureComputeWorkers;
    }
    bool command_ready(const EngineCommand& request) {
        if(!needs_quiescence(request.kind))return true;
        if(cold_work && (cold_work->query || !cold_ready()))return false;
        std::lock_guard lock(mutex);
        execution.hold(AdmissionHold::Command);
        discard_waiting_queries_locked();
        commit_ready_locked();
        return !executor.has_pending_tasks();
    }
    void dispatch_next_command() {
        command_posted=false;
        if(closing)return;
        auto pending=next_command();
        if(!pending)return;
        const auto quiescent=needs_quiescence(pending->request.kind);
        dispatch_request(std::move(*pending));
        if(quiescent && !cold_command){std::lock_guard lock(mutex);release_admission_locked(AdmissionHold::Command);}
        schedule_commands();
    }
    std::optional<PendingCommand> next_command() {
        if(cold_command && (cold_ready() || (cold_command->credit_wait && retirement_epoch.load(std::memory_order_acquire)!=cold_command->credit_epoch)))
            return std::exchange(cold_command,{});
        if(!command_count)return {};
        for(std::size_t offset=0;offset<commands.size();++offset){
            const auto index=(command_head+offset)%commands.size();
            if(!commands[index])continue;
            if(needs_quiescence(commands[index]->request.kind) && (cold_command || !command_ready(commands[index]->request)))continue;
            return remove_command(index);
        }
        return {};
    }
    std::optional<PendingCommand> remove_command(std::size_t index) {
        auto result=std::exchange(commands[index],{});
        --command_count;
        if(index==command_head)command_head=(index+1)%commands.size();
        return result;
    }
    quint64 enqueue_command(EngineCommand request) {
        if(closing || command_count+std::size_t(bool(cold_command))==commands.size())return 0;
        const auto id=++public_request;
        std::size_t index=command_head;
        while(commands[index])index=(index+1)%commands.size();
        commands[index]=PendingCommand{id,std::move(request)};
        ++command_count;schedule_commands();return id;
    }
    void begin_public_dispatch(const PendingCommand& pending) {
        public_prepare_request=pending.preparation;
        public_apply_token=pending.apply_token;
        awaiting_cold=false;
        awaiting_credit=false;
        dispatching_public_request=pending.id;
    }
    void dispatch_request(PendingCommand pending) {
        begin_public_dispatch(pending);
        const auto& request=pending.request;
        EngineReply reply;reply.request_id=pending.id;bool reconcile=false;
        QString adapter_error;std::map<domain::NodeId,QString> capture_devices;
        const auto valid=preflight_public_adapters(request,capture_devices,adapter_error);
        QJsonObject committed_adapters;
        dispatch_public_command(request,reply,reconcile,committed_adapters,std::move(capture_devices),valid,adapter_error);
        dispatching_public_request=0;
        if(awaiting_cold){retain_public_command(std::move(pending));return;}
        if(reconcile)reconcile_public_apply(committed_adapters);
        queue_public_reply(std::move(reply));
    }
    void retain_public_command(PendingCommand pending) {
        pending.credit_wait=awaiting_credit;pending.credit_epoch=credit_wait_epoch;
        pending.preparation=public_prepare_request;pending.apply_token=public_apply_token;
        cold_command=std::move(pending);
    }
    bool try_start_workers(unsigned count,QString& error) {
        try {workers.start(count);return true;}
        catch(const std::exception& failure){error=QString::fromUtf8(failure.what());}
        catch(...){error=QStringLiteral("Compute worker startup failed");}
        return false;
    }
    void publish_compute_pool(QString error={}) {
        std::lock_guard lock(mutex);
        state.compute_workers=workers.count();worker_start_error=std::move(error);
        if(state.compute_workers)release_admission_locked(AdmissionHold::ComputeUnavailable);
        else execution.hold(AdmissionHold::ComputeUnavailable);
        project_analyzer_status();
    }
    void configure_compute_workers(unsigned count,EngineReply& reply) {
        if(!valid_compute_workers(count)){reply.error=QStringLiteral("Compute worker count must be1..16");return;}
        const auto previous=workers.count();
        if(count==previous){reply.accepted=true;return;}
        // Command admission remains held across startup and any restoration.
        workers.stop();
        reply.accepted=try_start_workers(count,reply.error);
        QString restore_error;
        if(!reply.accepted && previous && !try_start_workers(previous,restore_error))
            reply.error+=QStringLiteral("; previous compute pool could not be restored: ")+restore_error;
        publish_compute_pool(workers.count()?QString{}:reply.error);
    }
    // Freeze new work while the owner waits. Core acquires publication leases
    // under serialization; compute participants copy, then owning callbacks fan out.
    void drain_ready(std::unique_lock<std::mutex>& lock) {
        while(executor.has_pending_tasks()) {
            const auto prior=workers.completions();
            commit_ready_locked();
            if(!executor.has_pending_tasks())return;
            lock.unlock();
            workers.wait_after(prior);
            lock.lock();
        }
    }
    void initialize_control_service() {
        caps.numeric=graph_core::NumericProcessingCapabilities{
            device_capabilities(),{profile.admission,profile.resources}};
        const auto& resources=profile.resources;
        state.capabilities=SessionCapabilities{true,resources.maximum.plan_bytes,resources.maximum.payload_bytes,
            resources.maximum.scratch_bytes,resources.maximum.stack_bytes,resources.max_peak_bytes,true,{}};
        caps.control.max_sessions=sessions.size();
        caps.control.max_field_string_bytes=remote_numeric::control_limits().string_bytes;
        caps.control.max_prepared_bytes=profile.resources.max_peak_bytes;
        caps.control.max_replay_bytes_per_session=48*1024*1024;
        caps.control.max_replay_bytes_total=384*1024*1024;
        caps.control.max_control_scratch_bytes=48*1024*1024;
        auto epoch=std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
        service=std::make_unique<graph_core::ProcessingControlService>(runtime,*this,caps,sessions,epoch?epoch:1);
        local=service->open_session(1).identity;
    }
    ~Impl(){lifecycle.shutdown_transactional();cold_thread.synchronize([this]{shutdown_base={};delivery.projections.reset();delivery.retention_arenas.reset();delivery.arena.reset();delivery.preview_arena.reset();delivery.history_snapshot_arena.reset();});cold_reaper.finish();cold_thread.stop();workers.stop();}
    std::uint64_t now_ms() const noexcept override {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    graph_core::ProcessingReply command(const graph_core::ProcessingCommand& value) {
        if(std::holds_alternative<graph_core::PrepareProcessing>(value)){
            if(!public_prepare_request.request_id)public_prepare_request={++control_request,state.revision};
            return service->submit(local,public_prepare_request,value);
        }
        return service->submit(local,{++control_request,state.revision},value);
    }
    void project(const graph_core::ProcessingReply& reply) {
        // Runtime replacement and its public revision become visible atomically.
        const bool installed=pending_commit.owns_lock();
        auto lock=installed?std::move(pending_commit):std::unique_lock<std::mutex>(mutex);
        const bool graph_changed=state.graph_revision!=reply.state.graph_revision || !state.processing;
        state.epoch=reply.state.epoch;state.revision=reply.state.revision;state.graph_revision=reply.state.graph_revision;
        if(graph_changed)project_graph(reply.state.applied_numeric!=nullptr);
        analyzer_run_requested=reply.state.run_requested;project_analyzer_status();
        if(installed){ready_query.reset();release_admission_locked(AdmissionHold::Graph);}
    }
    void project_analyzer_status() {
        const bool unavailable=analyzer_run_requested && !state.compute_workers;
        const auto current=unavailable?State::Failed:analyzer_run_requested?State::Running:State::Stopped;
        state.statuses[QStringLiteral("analyzer")]={current,unavailable?worker_start_error:QString{},state.revision};
    }
    void project_graph(bool applied) {
        state.processing=applied&&executor.plan()?CoreGraphAccess::snapshot(executor.plan()->numeric_snapshot()):SessionGraph{};
        state.capture_devices.clear();
        if(state.processing)for(const auto& [node,device]:ingress.capture_devices)state.capture_devices.insert(node,device);
    }
    void project_public_capabilities() {
        if(!state.capabilities)return;
        const auto* graph=CoreGraphAccess::definition(state.processing);
        if(!graph)return;
        remote_numeric::CapabilitySnapshot advertised;
        if(advertised.assign(*graph,caps)!=Status::ok)return;
        auto rows=remote_numeric::application_capability_rows(advertised.rows);
        std::lock_guard lock(mutex);state.capabilities->advertised_combinations=std::move(rows);
    }
    bool retained_replies_fit(const domain::NumericProcessingGraph& graph) const {
        for(const auto& [id,check]:control_reply_checks)if(!check(graph))return false;return true;
    }
    void initialize_diagnostics_timer() {
        QObject::connect(&timer,&QTimer::timeout,&owner,[this]{
            cold_reaper.activate_all();cold_reaper.kick();QPointer<NumericEngine> lifetime(&owner);refresh_diagnostics();if(lifetime)delivery.drain();
        });
        timer.start(16);
    }
    Status prepare_platform_graph(const graph_core::ProcessingPreparationDefinition& definition,const graph_core::NumericRuntimeLimits& limits,graph_core::PreparedExecution& out) {
        if(const auto cached=cached_cold_preparation(definition,out))return *cached;
        const auto& graph=definition.configured();
        auto work=new_cold_work();if(!work)return Status::would_block;
        work->definition=definition;work->limits=limits;
        const auto capture_status=prepare_capture_limits(graph,work->base,work->limits);
        if(capture_status!=Status::ok)return retire_graph_attempt(work,capture_status);
        if(launch_cold_graph_work(work))return Status::would_block;
        return retire_graph_attempt(work,Status::exhausted);
    }
    Status retire_graph_attempt(std::shared_ptr<ColdWork>& work,Status status) {
        retire_work(work);
        std::lock_guard lock(mutex);
        return finish_admission_attempt(status);
    }
    bool launch_cold_graph_work(const std::shared_ptr<ColdWork>& work) {
        cold_work=work;
        awaiting_cold=true;
        if(cold_thread.post([this,work]{run_cold_preparation(work);}))return true;
        cold_work.reset();
        awaiting_cold=false;
        return false;
    }
    std::optional<Status> cached_cold_preparation(const graph_core::ProcessingPreparationDefinition& definition,graph_core::PreparedExecution& out) {
        if(!cold_work)return {};
        if(cold_work->requester || cold_work->query || cold_work->refresh || cold_work->refresh_candidate || cold_work->cancelled)
            return Status::would_block;
        if(!cold_ready()){awaiting_cold=true;return Status::would_block;}
        if(graph_core::same_numeric_processing_graph(definition.configured(),cold_work->definition.configured()))return take_cold_preparation(out);
        retire_work(cold_work);return {};
    }
    bool cold_ready() const {
        if(!cold_work)return false;
        std::lock_guard lock(cold_work->publication);return cold_work->finished;
    }
    std::shared_ptr<ColdWork> new_cold_work(bool suspend_command=true) {
        const auto before=retirement_epoch.load(std::memory_order_acquire);
        const auto slot=cold_reaper.reserve();
        if(slot==NumericColdReaper::capacity){if(suspend_command)wait_for_retirement(before);return {};}
        ColdWork* work=nullptr;
        try {work=new ColdWork;}
        catch(...){cold_reaper.release(slot);throw;}
        work->reaper_slot=slot;
        if(suspend_command)work->public_request=dispatching_public_request;
        return std::shared_ptr<ColdWork>(work,[this,slot](ColdWork* value){delete value;cold_reaper.release(slot);});
    }
    void wait_for_retirement(std::uint64_t before) {
        awaiting_cold=true;
        awaiting_credit=true;
        credit_wait_epoch=before;
    }
    void retire_work(std::shared_ptr<ColdWork>& work) noexcept {
        if(!work)return;
        const auto slot=work->reaper_slot;cold_reaper.retire(slot,std::move(work));
        try {QMetaObject::invokeMethod(&owner,[this,slot]{cold_reaper.activate(slot);cold_reaper.kick();schedule_commands();},Qt::QueuedConnection);}
        catch(...){/* The bounded payload remains owned; timer/shutdown retries. */}
    }
    void run_cold_preparation(const std::shared_ptr<ColdWork>& work) noexcept {
        Status status=Status::exhausted;
        try {
            if(work->query)status=run_cold_query(*work);
            else if(work->refresh)status=executor.refresh_platform_prepared_detached(*work->refresh);
            else status=prepare_cold_bundle(*work);
        }
        catch(const std::exception&){status=Status::exhausted;}
        {std::lock_guard lock(work->publication);work->status=status;work->finished=true;}
        const std::weak_ptr<ColdWork> identity=work;
        QMetaObject::invokeMethod(&owner,[this,identity]{if(auto work=identity.lock())cold_preparation_finished(work);},Qt::QueuedConnection);
    }
    Status prepare_cold_bundle(ColdWork& work) {
        if(work.requested)work.result=resolve_cold_request(work);
        if(!work.result)return work.result.platform_status();
        const auto status=executor.stage_platform_execution(work.definition,work.limits,work.base,work.prepared);
        return status==Status::ok && !cold_identity_matches(work)?Status::invalid_argument:status;
    }
    void cold_preparation_finished(const std::shared_ptr<ColdWork>& work) {
        cancel_cold_command(settle_cold_completion(work));
        schedule_commands();
    }
    quint64 settle_cold_completion(const std::shared_ptr<ColdWork>& work) {
        std::lock_guard lock(mutex);
        if(closing || work!=cold_work)return 0;
        if(work->cancelled){
            retire_work(cold_work);
            if(work->query)release_history_copy_locked();else release_admission_locked(AdmissionHold::Graph);
            return work->public_request;
        }
        if(work->query)finish_cold_query_locked(work);
        else if(!work->refresh && !work->refresh_candidate)release_admission_locked(AdmissionHold::Graph);
        return 0;
    }
    void cancel_cold_command(quint64 id) {
        if(!id || !cold_command || cold_command->id!=id)return;
        EngineReply reply;reply.request_id=cold_command->id;reply.error=QStringLiteral("Preparation invalidated");reply.snapshot=owner.snapshot();
        cold_command.reset();queue_public_reply(std::move(reply));
        std::lock_guard lock(mutex);release_admission_locked(AdmissionHold::Command);
    }
    void discard_platform_graph() noexcept override {
        std::lock_guard lock(mutex);executor.discard_prepared();
        retire_work(prepared_retention);
        if(cold_work && cold_work->query)return;
        if(!cold_work)return;
        cold_work->cancelled=true;
        if(!cold_work->waiting_for_drain && !cold_ready())return;
        const auto id=cold_work->public_request;
        retire_work(cold_work);release_admission_locked(AdmissionHold::Graph);
        QMetaObject::invokeMethod(&owner,[this,id]{
            cancel_cold_command(id);schedule_commands();
        },Qt::QueuedConnection);
    }
    Status take_cold_preparation(graph_core::PreparedExecution& out) {
        auto work=std::move(cold_work);
        Status status;
        {std::lock_guard publication(work->publication);status=work->status;}
        std::lock_guard lock(mutex);release_admission_locked(AdmissionHold::Graph);
        if(status!=Status::ok){retire_work(work);return status;}
        status=executor.register_platform_execution(work->prepared,work->base);
        if(status==Status::ok){
            work->retained_plan=work->prepared.plan;work->retained_context=work->prepared.context;
            out=std::move(work->prepared);retire_work(prepared_retention);prepared_retention=std::move(work);
        }else retire_work(work);
        return status;
    }
    bool cold_identity_matches(const ColdWork& work) const {
        const auto* graph=work.prepared?work.prepared.plan->numeric_definition():nullptr;
        return graph && graph_core::same_numeric_processing_graph(*graph,work.definition.configured()) &&
            work.prepared.plan->memory_requirements().fits(work.limits.resources.max_peak_bytes);
    }
    graph_core::LifecycleResult resolve_cold_request(ColdWork& work) const {
        domain::NumericDeviceCapabilities capabilities;
        auto result=graph_core::resolve_preparation_capabilities(work.configured,work.limits,work.baseline,capabilities);
        if(result)result=graph_core::resolve_processing_graph(*work.requested,work.limits,work.definition);
        if(result)result=graph_core::validate_processing_graph(work.definition,work.limits,capabilities);
        if(!result)return result;
        return validate_cold_adapter_envelope(work);
    }
    graph_core::LifecycleResult validate_cold_adapter_envelope(const ColdWork& work) const {
        const auto& graph=work.definition.configured();
        if(!graph_nodes_supported(graph) || !native_capture_formats_supported(graph,work.devices))
            return graph_core::LifecycleResult::from_platform_status(Status::incompatible_contract);
        if(!local_reply_fits(graph))return graph_core::LifecycleResult::from_platform_status(Status::exhausted);
        for(const auto& [id,check]:work.reply_checks)
            if(!check(graph))return graph_core::LifecycleResult::from_platform_status(Status::exhausted);
        return {};
    }
    std::optional<graph_core::LifecycleResult> stage_requested_graph(const domain::NumericProcessingGraph& graph,
        const graph_core::NumericRuntimeLimits& limits,const graph_core::NumericRuntimeLimits& baseline,
        domain::NumericDeviceCapabilities configured,graph_core::PreparedExecution& out) override {
        const auto requester=service->active_preparation_request();
        if(!requester)return graph_core::LifecycleResult::from_platform_status(Status::invalid_argument);
        if(cold_work)return resume_requested_graph(*requester,out);
        auto work=new_cold_work();if(!work)return graph_core::LifecycleResult::from_platform_status(Status::would_block);
        work->requester=requester;work->requested=graph;work->limits=limits;work->baseline=baseline;work->configured=configured;
        work->devices=preparing_capture_devices?*preparing_capture_devices:ingress.capture_devices;
        work->reply_checks=control_reply_checks;
        return start_cold_request(work);
    }
    graph_core::LifecycleResult resume_requested_graph(const graph_core::PreparationRequest& requester,graph_core::PreparedExecution& out) {
        if(cold_work->requester!=requester)return graph_core::LifecycleResult::from_platform_status(Status::would_block);
        if(cold_ready())return take_cold_request(out);
        awaiting_cold=true;
        return graph_core::LifecycleResult::deferred_preparation();
    }
    graph_core::LifecycleResult start_cold_request(std::shared_ptr<ColdWork> work) {
        const auto status=prepare_capture_limits(*work->requested,work->base,work->limits);
        if(status==Status::would_block){
            // CONTROL retries may arrive after another producer turn. Keep
            // this exact admitted cold request fenced until accepted work drains.
            hold_cold_for_drain(std::move(work));
            return graph_core::LifecycleResult::deferred_preparation();
        }
        if(status!=Status::ok)return graph_core::LifecycleResult::from_platform_status(retire_graph_attempt(work,status));
        if(launch_cold_graph_work(work))
            return graph_core::LifecycleResult::deferred_preparation();
        return graph_core::LifecycleResult::from_platform_status(retire_graph_attempt(work,Status::exhausted));
    }
    void hold_cold_for_drain(std::shared_ptr<ColdWork> work) noexcept {
        work->waiting_for_drain=true;cold_work=std::move(work);awaiting_cold=true;post_ready_commit();
    }
    Status resume_cold_refresh(ColdWork& work) {
        std::lock_guard lock(mutex);
        auto lease=executor.pin_prepared_refresh(*work.refresh_candidate);
        if(!lease)return Status::invalid_argument;
        work.refresh.emplace(std::move(lease));return Status::ok;
    }
    void resume_cold_admission() {
        if(!cold_work || !cold_work->waiting_for_drain)return;
        const auto work=cold_work;
        const auto status=work->refresh_candidate?resume_cold_refresh(*work):
            prepare_capture_limits(*work->requested,work->base,work->limits);
        if(status==Status::would_block)return;
        work->waiting_for_drain=false;
        if(status==Status::ok && cold_thread.post([this,work]{run_cold_preparation(work);}))return;
        {std::lock_guard lock(work->publication);work->status=status==Status::ok?Status::exhausted:status;work->finished=true;}
        cold_preparation_finished(work);
    }
    graph_core::LifecycleResult take_cold_request(graph_core::PreparedExecution& out) {
        auto result=cold_work->result;
        const auto status=take_cold_preparation(out);
        if(!result)return result;
        return graph_core::LifecycleResult::from_platform_status(status);
    }
    Status stage_platform_graph(const graph_core::ProcessingPreparationDefinition& definition,const graph_core::NumericRuntimeLimits& limits,
        graph_core::PreparedExecution& out) override {
        const auto& graph=definition.configured();
        if(!graph_nodes_supported(graph)||!native_capture_formats_supported(graph))return Status::incompatible_contract;
        if(!local_reply_fits(graph))return Status::exhausted;
        if(!retained_replies_fit(graph)){qWarning("Numeric retained peer reply refused");return Status::exhausted;}
        return prepare_platform_graph(definition,limits,out);
    }
    bool local_reply_fits(const domain::NumericProcessingGraph& graph) const {
        remote_numeric::CapabilitySnapshot candidate;
        const auto status=candidate.assign(graph,caps);
        if(status!=Status::ok){qWarning("Numeric capability projection failed: status=%d",int(status));return false;}
        const auto limits=remote_numeric::control_limits(frames::frame_limits(profile.admission),local_control_envelope_bytes);
        const auto envelope=graph_core::control_exchange::reply_envelope_fits(graph,limits,candidate.value);
        if(!envelope)qWarning("Numeric reply envelope refused: status=%d bound=%zu",int(envelope.status),local_control_envelope_bytes);
        return bool(envelope);
    }
    bool graph_nodes_supported(const domain::NumericProcessingGraph& graph) const {
        for(const auto& node:graph.nodes) {
            domain::ResolvedProcessingNode resolved;
            if(!domain::resolve_processing_node(node,profile.admission,resolved) ||
               !ingress.physical_supported(resolved) || !transport_supported(resolved))return false;
        }
        return true;
    }
    bool native_capture_formats_supported(const domain::NumericProcessingGraph& graph) const {
        const auto& devices=preparing_capture_devices?*preparing_capture_devices:ingress.capture_devices;
        return native_capture_formats_supported(graph,devices);
    }
    bool native_capture_formats_supported(const domain::NumericProcessingGraph& graph,const std::map<domain::NodeId,QString>& devices) const {
        if(!ingress.native_capture_backend)return true;
        for(const auto& node:graph.nodes)
            if(node.kind=="AudioSource"&&!native_capture_format_supported(node,devices))return false;
        return true;
    }
    bool native_capture_format_supported(const domain::ConfiguredProcessingNode& node,const std::map<domain::NodeId,QString>& devices) const {
        const auto kind=physical_capture_kind(node);
        if(!kind)return false;
        const auto endpoint=native_capture_device(*kind,node.id,devices);
        if(!endpoint)return true;
        if(desktop::numeric_source_output_count(node,endpoint->native_channels)!=domain::data_outputs(node).size())return false;
        return std::all_of(node.outputs.begin(),node.outputs.end(),[rate=endpoint->native_sample_rate](const auto& output){
            return output_uses_native_rate(output,rate);
        });
    }
    Status retained_platform_storage(dataflow_runtime::GraphExecutor::PreparationBase& base,std::size_t& bytes) {
        std::lock_guard lock(mutex);
        execution.hold(AdmissionHold::Graph);discard_waiting_queries_locked();
        if(executor.has_pending_tasks()){post_ready_commit();return Status::would_block;}
        base=executor.pin_preparation_base();bytes=ingress.working_capture_bytes;
        const auto snapshots=delivery.history_snapshot_arena->extra_bytes();
        if(snapshots>SIZE_MAX-bytes)return Status::overflow;
        bytes+=snapshots;return Status::ok;
    }
    Status prepare_capture_limits(const domain::NumericProcessingGraph& graph,
        dataflow_runtime::GraphExecutor::PreparationBase& base,graph_core::NumericRuntimeLimits& limits) {
        std::size_t retained_capture_bytes=0;
        const auto retained_status=retained_platform_storage(base,retained_capture_bytes);
        if(retained_status!=Status::ok)return retained_status;
        std::size_t candidate_capture_bytes=0;
        const auto status=ingress.capture_reservation(graph,candidate_capture_bytes);
        if(status!=Status::ok)return status;
        auto& retained=limits.resources.retained_working_bytes;
        if(retained_capture_bytes>SIZE_MAX-retained)return Status::overflow;
        retained+=retained_capture_bytes;
        if(candidate_capture_bytes>SIZE_MAX-retained)return Status::overflow;
        retained+=candidate_capture_bytes;
        return retained>limits.resources.max_peak_bytes?Status::exhausted:Status::ok;
    }
    Status apply_platform_graph(graph_core::PreparedExecution&& prepared) override {
        if(!prepared.plan || !prepared.plan->numeric_definition())return Status::invalid_argument;
        const auto& graph=*prepared.plan->numeric_definition();
        if(!retained_replies_fit(graph))return Status::exhausted;
        std::unique_lock lock(mutex);
        if(cold_work && (cold_work->query || !cold_ready())){awaiting_cold=true;return Status::would_block;}
        try {
            return install_graph_locked(graph,prepared,lock);
        } catch(const std::bad_alloc&) {return finish_admission_attempt(Status::exhausted);}
    }
    Status install_graph_locked(const domain::NumericProcessingGraph& graph,graph_core::PreparedExecution& prepared,
        std::unique_lock<std::mutex>& lock) {
        execution.hold(AdmissionHold::Graph);
        discard_waiting_queries_locked();
        const auto status=apply_drained_graph(graph,prepared);
        if(status!=Status::ok)return finish_admission_attempt(status);
        retire_work(prepared_retention);
        // Keep the same serialization lock until project publishes revision.
        pending_commit=std::move(lock);
        return Status::ok;
    }
    Status finish_admission_attempt(Status status) noexcept {
        if(status!=Status::would_block)release_admission_locked(AdmissionHold::Graph);
        return status;
    }
    Status apply_drained_graph(const domain::NumericProcessingGraph& graph,graph_core::PreparedExecution& prepared) {
        if(!prepared_retention || prepared_retention->retained_context!=prepared.context)return Status::invalid_argument;
        const auto refreshed=register_cold_refresh();
        if(refreshed!=Status::ok)return refreshed;
        if(executor.has_pending_tasks())return start_cold_refresh(prepared);
        const auto status=replace_platform_graph(graph,std::move(prepared));
        return status==Status::would_block?start_cold_refresh(prepared):status;
    }
    Status register_cold_refresh() {
        if(!cold_work || (!cold_work->refresh && !cold_work->refresh_candidate))return Status::ok;
        auto work=std::move(cold_work);
        const auto status=work->status==Status::ok?executor.register_platform_prepared_refresh(*work->refresh):work->status;
        retire_work(work);return status;
    }
    Status start_cold_refresh(const graph_core::PreparedExecution& prepared) {
        auto work=new_cold_work();
        if(!work){release_admission_locked(AdmissionHold::Graph);return Status::would_block;}
        if(executor.has_pending_tasks())return hold_refresh_for_drain(std::move(work),prepared);
        return launch_cold_refresh(work,prepared);
    }
    Status hold_refresh_for_drain(std::shared_ptr<ColdWork> work,const graph_core::PreparedExecution& prepared) {
        auto& candidate=work->refresh_candidate.emplace();
        candidate.plan=prepared.plan;
        candidate.context=prepared.context;
        hold_cold_for_drain(std::move(work));
        return Status::would_block;
    }
    Status launch_cold_refresh(std::shared_ptr<ColdWork>& work,const graph_core::PreparedExecution& prepared) {
        auto lease=executor.pin_prepared_refresh(prepared);
        if(!lease){retire_work(work);return Status::invalid_argument;}
        work->refresh.emplace(std::move(lease));
        if(launch_cold_graph_work(work))return Status::would_block;
        retire_work(work);
        return Status::exhausted;
    }
    Status replace_platform_graph(const domain::NumericProcessingGraph& graph,graph_core::PreparedExecution&& prepared) {
        SourceIngress::Staged sources;
        DeliveryHub::Staged deliveries;
        RateBaselines counters;
        try {counters=prepared_node_counters(prepared,deliveries.output_rates_candidate);}
        catch(const std::bad_alloc&){return Status::exhausted;}
        const auto status=stage_and_apply(graph,std::move(prepared),sources,deliveries);
        if(status!=Status::ok)return status;
        commit_rate_baselines(std::move(counters));
        ingress.commit(std::move(sources));
        delivery.commit(std::move(deliveries));
        return Status::ok;
    }
    void commit_rate_baselines(RateBaselines counters) {
        rate_baselines=std::move(counters);
        reset_output_rate();
        for(auto& [id,counter]:rate_baselines)
            if(const auto stats=executor.node_stats(id))counter.stats=*stats;
    }
    static RateBaselines prepared_node_counters(const graph_core::PreparedExecution& prepared,
                                               DeliveryHub::OutputRateCounters& rates) {
        RateBaselines result;
        const auto* plan=dynamic_cast<const dataflow_runtime::PreparedGraph*>(prepared.plan.get());
        const auto* context=dynamic_cast<const dataflow_runtime::RuntimeContext*>(prepared.context.get());
        if(!plan || !context)return result;
        struct Sample {
            const dataflow_runtime::PreparedGraph& plan;
            const dataflow_runtime::RuntimeContext& context;
            RateBaselines& result;
            DeliveryHub::OutputRateCounters& rates;
        };
        Sample input{*plan,*context,result,rates};
        plan->inspect_numeric_stages([](void* raw,const dataflow_runtime::NumericPreparedStage& stage){
            auto& sample=*static_cast<Sample*>(raw);
            if(const auto stats=sample.plan.node_stats(stage.node,sample.context))sample.result.emplace(stage.node,RateBaseline{*stats});
            const auto rate=processing_rate_role(stage.kind);
            if(rate.priority)sample.rates.emplace(stage.node,rate);
        },&input);
        return result;
    }
    Status stage_and_apply(const domain::NumericProcessingGraph& graph,graph_core::PreparedExecution&& prepared,
                           SourceIngress::Staged& sources,DeliveryHub::Staged& deliveries) {
        auto status=ingress.stage(graph,profile.admission,sources);
        if(status!=Status::ok)return status;
        status=delivery.stage(graph,profile.admission,deliveries);
        if(status!=Status::ok)return status;
        return executor.apply_platform_execution(std::move(prepared));
    }
    Status shutdown_platform_graph() override {
        if(closing && !executor.plan())return Status::ok;
        closing=true;
        stop_platform_producers();
        std::unique_lock lock(mutex);delivery.wled_timer.stop();
        execution.hold(AdmissionHold::Shutdown);
        executor.cancel_ready_tasks();drain_ready(lock);
        shutdown_base=executor.pin_preparation_base();
        const auto status=executor.shutdown_platform_execution();ingress.capture_requested=false;
        ingress.clear();delivery.clear();return status;
    }
    void stop_platform_producers() {
        timer.stop();delivery.preview_timer.stop();ingress.clock_timer.stop();ingress.stop_sources();
        cold_thread.synchronize([]{});
        if(cold_work && cold_work->query){std::lock_guard lock(mutex);release_history_copy_locked();}
        retire_work(cold_work);cold_command.reset();ready_query.reset();reading_query.reset();
        lifecycle.discard_prepared();cold_reaper.finish();
    }
    Status query_cached_matrix(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
                               DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count) {
        if(delivery.projection_pending(endpoint))return Status::would_block;
        const auto gap=delivery.delivery_gaps.find(endpoint);if(gap!=delivery.delivery_gaps.end() && gap->second.pending)return Status::unavailable;
        const auto cached=delivery.latest_matrices.find(endpoint);
        if(cached==delivery.latest_matrices.end() || !cached->second.frame)return Status::unavailable;
        out=cached->second;
        out.context=context;
        out.delivery={state.graph_revision,state.epoch};
        unpack_history_progress(ordinal,filled_count,0,0);
        return Status(out.status);
    }
    static void unpack_history_progress(std::uint64_t* ordinal,std::uint64_t* filled,std::uint64_t current,std::uint64_t count) {
        if(ordinal)*ordinal=current;
        if(filled)*filled=count;
    }
    frames::Status retain_history_query(const frames::View& borrowed,DeliveredNumericFrame& candidate) {
        frames::Status retained;
        {core::perf::Scope copy(core::perf::Stage::NumericQueryCopy);
            retained=delivery.history_snapshot_arena->retain(borrowed,FrameLeaseAccess::lease(candidate.frame));}
        return retained;
    }
    Status retain_history_result(frames::View borrowed,const std::shared_ptr<const NumericDeliveryContext>& context,
        Status result,DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,std::uint64_t accepted_ordinal,std::uint64_t occupancy) {
        borrowed.stamp.graph_revision=state.graph_revision;borrowed.stamp.epoch=state.epoch;
        DeliveredNumericFrame candidate{context,{state.graph_revision,state.epoch},{},SessionStatus(result)};
        const auto retained=retain_history_query(borrowed,candidate);
        if(retained!=frames::Status::ok)return Status(retained);
        out=std::move(candidate);if(ordinal)*ordinal=accepted_ordinal;if(filled_count)*filled_count=occupancy;return result;
    }
    bool cold_query_budget(ColdQuery& query,std::size_t retained) const {
        const auto memory=executor.plan()->memory_requirements();auto remaining=profile.resources.max_peak_bytes;
        for(const auto charge:{profile.resources.retained_working_bytes,ingress.working_capture_bytes,retained,
            memory.state_bytes,memory.buffer_bytes,memory.scratch_bytes}){
            if(charge>remaining)return false;remaining-=charge;
        }
        query.extra_budget=remaining;return true;
    }
    void release_history_copy_locked() noexcept {
        history_read_pin.end();
        executor.release_detached_history_read();
        if(!closing && !execution.admission_closed())ingress.resume_capture_after_ready();
    }
    bool launch_history_copy(ColdQuery&& query) {
        auto work=new_cold_work(false);
        if(!work)return false;
        const auto retained=executor.detach_history_read();
        if(!retained || !cold_query_budget(query,*retained)){retire_work(work);return false;}
        work->query=std::move(query);
        cold_work=work;
        if(!cold_thread.post([this,work]{run_cold_preparation(work);}))return false;
        history_read_pin.begin();
        return true;
    }
    Status run_cold_query(ColdWork& work) {
        auto& query=*work.query;
        const auto borrowed=std::exchange(query.borrowed,{});
        query.frame.context=query.context;query.frame.delivery=query.delivery;query.frame.status=SessionStatus::ok;
        const auto* numeric=std::get_if<frames::NumericView>(&borrowed.payload);
        const auto bytes=numeric?numeric->storage.size():std::get<frames::StructuredView>(borrowed.payload).bytes.size();
        const auto& hooks=delivery.projections->hooks;if(hooks.before_copy)hooks.before_copy(hooks.user,bytes);
        const auto retained=Status(delivery.history_snapshot_arena->retain(borrowed,FrameLeaseAccess::lease(query.frame.frame),query.extra_budget));
        if(hooks.after_copy)hooks.after_copy(hooks.user,bytes,frames::Status(retained));
        return retained;
    }
    void finish_cold_query_locked(const std::shared_ptr<ColdWork>& work) {
        Status status;{std::lock_guard lock(work->publication);status=work->status;}
        ready_query=std::move(work->query);ready_query->status=status;
        retire_work(cold_work);release_history_copy_locked();
    }
    void discard_waiting_queries_locked() {
        reading_query.reset();executor.release_read_barriers();
    }
    std::optional<Status> take_cold_query(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
        DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled,bool* history,const std::optional<NumericEngine::QueryIdentity>& identity,bool latest) {
        if(!ready_query)return {};
        if(ready_query->generation!=delivery.delivery_generation){ready_query.reset();return {};}
        if(ready_query->endpoint!=endpoint || ready_query->identity!=identity || ready_query->latest!=latest)return Status::would_block;
        auto query=std::exchange(ready_query,{});
        return unpack_cold_query(*query,context,out,ordinal,filled,history);
    }
    static Status unpack_cold_query(ColdQuery& query,const std::shared_ptr<const NumericDeliveryContext>& context,
        DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled,bool* history) {
        if(query.context!=context)return Status::unavailable;
        if(query.status!=Status::ok && query.status!=Status::unavailable)return query.status;
        unpack_history_progress(ordinal,filled,query.ordinal,query.filled);
        if(history)*history=true;
        out=query.frame.context?std::move(query.frame):DeliveredNumericFrame{context,query.delivery,{},SessionStatus(query.status)};
        return query.status;
    }
    static bool queries_matrix_cache(Status result,const frames::View& frame) {
        if(result==Status::incompatible_contract)return true;
        const auto* numeric=std::get_if<frames::NumericView>(&frame.payload);
        return result==Status::unavailable && numeric && numeric->contract && !numeric->ring.capacity;
    }
    Status query_history(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
                         DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,bool* is_history,
                         const std::optional<NumericEngine::QueryIdentity>& identity,bool latest) {
        if(const auto completed=take_cold_query(endpoint,context,out,ordinal,filled_count,is_history,identity,latest))return *completed;
        if(execution.admission_closed() || cold_work || cold_command || command_count)return Status::would_block;
        if(latest?reading_query.has_value():!claim_history_read(endpoint,identity))return Status::would_block;
        return read_history(endpoint,context,out,ordinal,filled_count,is_history,identity,latest);
    }
    Status read_history(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
        DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,bool* is_history,
        const std::optional<NumericEngine::QueryIdentity>& identity,bool latest) {
        frames::View borrowed;
        frames::HistoryReadProgress progress;
        const auto result=Status(latest?executor.latest_history_frame(endpoint.node,endpoint.port,borrowed,progress):
            executor.history_frame(endpoint.node,endpoint.port,borrowed,progress));
        if(result==Status::would_block)return Status::would_block;
        if(!latest)reading_query.reset();
        return finish_history_read(endpoint,context,out,ordinal,filled_count,is_history,identity,borrowed,result,progress,latest);
    }
    Status finish_history_read(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
        DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,bool* is_history,
        const std::optional<NumericEngine::QueryIdentity>& identity,const frames::View& borrowed,
        Status result,const frames::HistoryReadProgress& progress,bool latest) {
        if(queries_matrix_cache(result,borrowed))return query_cached_matrix(endpoint,context,out,ordinal,filled_count);
        if(result!=Status::ok && result!=Status::unavailable)return result;
        if(is_history)*is_history=true;
        if(result==Status::unavailable)return retain_history_result(borrowed,context,result,out,ordinal,filled_count,progress.ordinal,progress.filled);
        return schedule_cold_query(endpoint,context,identity,borrowed,progress,latest);
    }
    bool claim_history_read(const EndpointIdentity& endpoint,const std::optional<NumericEngine::QueryIdentity>& identity) {
        if(reading_query)return reading_query->endpoint==endpoint && reading_query->identity==identity;
        reading_query.emplace(endpoint,identity,false);
        return true;
    }
    ColdQuery prepare_history_copy(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
        const std::optional<NumericEngine::QueryIdentity>& identity,frames::View borrowed,const frames::HistoryReadProgress& progress,bool latest) {
        ColdQuery query{endpoint,identity,latest};
        query.context=context;query.delivery={state.graph_revision,state.epoch};query.generation=delivery.delivery_generation;
        borrowed.stamp.graph_revision=state.graph_revision;borrowed.stamp.epoch=state.epoch;
        query.borrowed=borrowed;query.ordinal=progress.ordinal;query.filled=progress.filled;
        const auto& storage=progress.storage;
        if(storage.reset_generation)query.frame.history_storage_revision=HistoryStorageRevision{storage.owner_node,storage.owner_port,storage.reset_generation};
        return query;
    }
    Status schedule_cold_query(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
        const std::optional<NumericEngine::QueryIdentity>& identity,const frames::View& borrowed,const frames::HistoryReadProgress& progress,bool latest) {
        try {
            if(launch_history_copy(prepare_history_copy(endpoint,context,identity,borrowed,progress,latest)))return Status::would_block;
        } catch(const std::bad_alloc&){}
        retire_work(cold_work);release_history_copy_locked();executor.release_read_barriers();
        return Status::exhausted;
    }
    void cancel_queries_locked(const std::optional<NumericEngine::QueryIdentity>& identity,bool latest) {
        if(!latest && reading_query && reading_query->identity==identity){executor.release_read_barriers();reading_query.reset();}
        if(ready_query && ready_query->identity==identity && ready_query->latest==latest)ready_query.reset();
        if(cold_work && cold_work->query && cold_work->query->identity==identity && cold_work->query->latest==latest)cold_work->cancelled=true;
    }
    bool collect_capture_device(const QJsonObject& node,std::map<domain::NodeId,QString>& devices,QString& error) const {
            const auto raw=node.value("adapter");if(raw.isUndefined())return true;
            QJsonObject adapter;
            const auto decoded=desktop::decode_numeric_node_adapter(
                QJsonDocument(raw.toObject()).toJson(QJsonDocument::Compact),adapter);
            if(!raw.isObject() || !decoded){error=QStringLiteral("Invalid capture endpoint adapter");return false;}
            const auto device=adapter.value("device_identity").toString();
            if(!device.isEmpty())devices.emplace(node.value("id").toInt(),device);
        return true;
    }
    bool collect_capture_devices(const QJsonObject& candidate,std::map<domain::NodeId,QString>& devices,QString& error) const {
        const auto nodes=candidate.value("nodes").toArray();
        for(const auto& value:nodes) {
            const auto node=value.toObject();if(node.value("kind").toString()!=QStringLiteral("AudioSource"))continue;
            if(!collect_capture_device(node,devices,error))return false;
        }
        return true;
    }
    graph_core::ProcessingReply prepare_public_graph(const graph_core::ProcessingDTO& dto,
        const std::map<domain::NodeId,QString>& devices) {
        struct CandidateCapture {
            const std::map<domain::NodeId,QString>*& active;
            ~CandidateCapture(){active=nullptr;}
        } scope{preparing_capture_devices};
        preparing_capture_devices=&devices;
        auto result=command(graph_core::PrepareProcessing{&dto});project(result);
        return result;
    }
    static void project_preparation(const graph_core::ProcessingReply& result,EngineReply& reply) {
        if(!result.numeric_resources)return;
        const auto& resource=*result.numeric_resources;
        reply.preparation_resources=SessionResources{resource.resources.plan_bytes,resource.resources.payload_bytes,
            resource.resources.scratch_bytes,resource.resources.stack_bytes,resource.peak_bytes};
    }
    void commit_public_graph(const graph_core::ProcessingDTO& dto,EngineReply& reply,bool& reconcile,std::map<domain::NodeId,QString> capture_devices) {
        if(!public_apply_token && !prepare_public_apply(dto,capture_devices,reply))return;
        auto prior_devices=std::move(ingress.capture_devices);
        ingress.capture_devices=std::move(capture_devices);
        const auto result=command(graph_core::ApplyProcessing{public_apply_token,dto.numeric->graph_id});
        if(!result.accepted)ingress.capture_devices=std::move(prior_devices);
        project(result);reply.accepted=result.accepted;reconcile=result.accepted;
        if(result.accepted)ingress.capture_requested=result.state.run_requested;
        if(!result.accepted)record_public_apply_failure(result,reply);
    }
    bool prepare_public_apply(const graph_core::ProcessingDTO& dto,const std::map<domain::NodeId,QString>& devices,EngineReply& reply) {
        const auto prepared=prepare_public_graph(dto,devices);
        if(!prepared.accepted){record_public_apply_failure(prepared,reply);return false;}
        public_apply_token=prepared.prepared_token;return true;
    }
    void refresh_public_preparation() {
        const auto current=command(graph_core::GetState{});project(current);
        if(public_preparation && current.state.own_prepared_token!=public_preparation->token)public_preparation.reset();
    }
    void dispatch_public_command(const EngineCommand& request,EngineReply& reply,bool& reconcile,QJsonObject& committed_adapters,
        std::map<domain::NodeId,QString> capture_devices,bool adapter_valid,const QString& adapter_error) {
        std::lock_guard control_lock(control_mutex);
        refresh_public_preparation();
        switch(request.kind){
        case EngineCommand::ApplyGraph:case EngineCommand::PrepareGraph:case EngineCommand::ValidateGraph:
            submit_public_graph(request,reply,reconcile,std::move(capture_devices),adapter_valid,adapter_error);
            if(reconcile)committed_adapters=request.processing.node_adapters;
            break;
        case EngineCommand::ApplyPrepared:case EngineCommand::ReleasePrepared:
            submit_public_preparation(request,reply,reconcile,committed_adapters);break;
        case EngineCommand::Capabilities:project_public_capabilities();reply.accepted=true;break;
        case EngineCommand::Snapshot:case EngineCommand::Subscribe:reply.accepted=true;break;
        case EngineCommand::ConfigureComputeWorkers:configure_compute_workers(request.compute_workers,reply);break;
        }
        reply.snapshot=state;
    }
    bool public_revision_matches(const EngineCommand& request,EngineReply& reply) const {
        if(request.expected_revision==std::numeric_limits<quint64>::max() || request.expected_revision==state.graph_revision)return true;
        reply.error=QStringLiteral("Graph revision conflict");
        return false;
    }
    const domain::NumericProcessingGraph* public_graph_definition(const EngineCommand& request,EngineReply& reply) const {
        if(!public_revision_matches(request,reply))return nullptr;
        if(!request.processing.definition){reply.error=QStringLiteral("Missing processing graph");return nullptr;}
        if(public_preparation && request.kind!=EngineCommand::PrepareGraph){
            reply.error=QStringLiteral("A preparation is already pending");return nullptr;
        }
        const auto* graph=CoreGraphAccess::definition(request.processing.definition);
        if(auto diagnostic=invalid_capture_kind(*graph)){
            reply.numeric_diagnostic=std::move(diagnostic);
            reply.error=QStringLiteral("Invalid physical source kind");
            return nullptr;
        }
        return graph;
    }
    void submit_public_graph(const EngineCommand& request,EngineReply& reply,bool& reconcile,
                            std::map<domain::NodeId,QString> capture_devices,bool adapter_valid,const QString& adapter_error) {
        if(!adapter_valid){reply.error=adapter_error;return;}
        const auto* graph=public_graph_definition(request,reply);
        if(!graph)return;
        graph_core::ProcessingDTO dto;
        if(!prepare_capture_candidate(*graph,dto.numeric.emplace(),capture_devices,reply))return;
        if(request.kind==EngineCommand::ApplyGraph)commit_public_graph(dto,reply,reconcile,std::move(capture_devices));
        else complete_graph_probe(request,dto,reply,std::move(capture_devices));
    }
    bool prepare_capture_candidate(const domain::NumericProcessingGraph& graph,domain::NumericProcessingGraph& candidate,
        const std::map<domain::NodeId,QString>& capture_devices,EngineReply& reply) {
        const bool resolved=ingress.native_capture_backend?
            resolve_native_capture_graph(graph,candidate,profile.admission,capture_devices,&reply.error):
            copy_capture_candidate(graph,candidate,profile.admission,&reply.error);
        if(!resolved) {
            const auto verdict=graph_core::validate_processing_graph(graph,{profile.admission,profile.resources},device_capabilities());
            if(verdict.numeric_validation.error!=domain::ProcessingError::None)reply.numeric_diagnostic=own_diagnostic(verdict.numeric_validation);
        }
        if(resolved){
            const auto phase=streaming_phase_diagnostic(candidate);
            if(!phase){reply.numeric_diagnostic=own_diagnostic(phase);return false;}
        }
        return resolved;
    }
    domain::ProcessingDiagnostic streaming_phase_diagnostic(const domain::NumericProcessingGraph& graph) const {
        auto capture=profile;
        if(capture.captured_loopback_phase && !capture.streaming_rhythm_timing)
            return dataflow_runtime::prepare_capture_pcm_energy(capture,graph);
        for(const auto& node:graph.nodes){
            if(node.kind!="RhythmAnalyzer" || !node.enabled)continue;
            const domain::ResolvedProcessingNode view{node.id,node.kind,domain::NodeRole::Processor,
                domain::ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
            const auto request=domain::beat_phase_update_request(view);
            if(request && !dataflow_runtime::supports_streaming_pcm_energy_request(view,profile))
                return {domain::ProcessingError::UnsupportedCombination,node.id,0,{},domain::ProcessingReason::None,domain::beat_phase_update_key};
        }
        return {};
    }
    void complete_graph_probe(const EngineCommand& request,const graph_core::ProcessingDTO& dto,EngineReply& reply,
        std::map<domain::NodeId,QString> capture_devices) {
        const auto result=prepare_public_graph(dto,capture_devices);
        if(!result.accepted){record_public_apply_failure(result,reply);return;}
        project_preparation(result,reply);
        if(request.kind==EngineCommand::PrepareGraph){
            public_preparation=PublicPreparation{result.prepared_token,dto.numeric->graph_id,std::move(capture_devices),request.processing.node_adapters};
            reply.prepared_token=result.prepared_token;reply.accepted=true;return;
        }
        const auto release=command(graph_core::ReleasePrepared{result.prepared_token});project(release);
        reply.accepted=release.accepted;
        if(!release.accepted)record_public_apply_failure(release,reply);
    }
    void submit_public_preparation(const EngineCommand& request,EngineReply& reply,bool& reconcile,QJsonObject& committed_adapters) {
        if(!public_preparation || public_preparation->token!=request.prepared_token || state.epoch!=request.prepared_epoch){
            reply.error=QStringLiteral("Preparation unavailable");return;}
        if(!public_revision_matches(request,reply))return;
        if(request.kind==EngineCommand::ReleasePrepared)release_public_preparation(request.prepared_token,reply);
        else apply_public_preparation(request.prepared_token,reply,reconcile,committed_adapters);
    }
    void release_public_preparation(std::uint64_t token,EngineReply& reply) {
        const auto result=command(graph_core::ReleasePrepared{token});project(result);
        reply.accepted=result.accepted;
        if(result.accepted)public_preparation.reset();else record_public_apply_failure(result,reply);
    }
    void apply_public_preparation(std::uint64_t token,EngineReply& reply,bool& reconcile,QJsonObject& committed_adapters) {
        auto prior=std::exchange(ingress.capture_devices,public_preparation->devices);
        const auto result=command(graph_core::ApplyProcessing{token,public_preparation->graph});
        if(!result.accepted){ingress.capture_devices=std::move(prior);record_public_apply_failure(result,reply);}
        project(result);reply.accepted=reconcile=result.accepted;
        if(!result.accepted)return;
        ingress.capture_requested=result.state.run_requested;
        committed_adapters=std::move(public_preparation->adapters);public_preparation.reset();
    }
    void reconcile_public_apply(const QJsonObject& committed_adapters) {
        if(owner.adapter_handlers_.commit_graph)owner.adapter_handlers_.commit_graph(committed_adapters);
        ingress.reconcile_sources();
    }
    bool preflight_public_adapters(const EngineCommand& request,std::map<domain::NodeId,QString>& devices,QString& error) const {
        if(request.kind!=EngineCommand::ApplyGraph && request.kind!=EngineCommand::PrepareGraph && request.kind!=EngineCommand::ValidateGraph)return true;
        const auto& adapters=request.processing.node_adapters;
        const auto& validate=owner.adapter_handlers_.validate_graph;
        return (!validate || validate(adapters,&error)) && collect_capture_devices(adapters,devices,error);
    }
    static void record_public_apply_failure(const graph_core::ProcessingReply& result,EngineReply& reply) {
        reply.error=failure(result.platform_status())+QStringLiteral(" control=%1 validation=%2 node=%3")
            .arg(int(result.error)).arg(int(result.numeric_validation.error)).arg(result.numeric_validation.node);
        if(result.numeric_validation.error!=domain::ProcessingError::None)
            reply.numeric_diagnostic=own_diagnostic(result.numeric_validation);
    }
    void queue_public_reply(EngineReply reply) {
        const auto snapshot_version=snapshot_generation,reply_version=reply_generation;
        QMetaObject::invokeMethod(&owner,[this,reply=std::move(reply),snapshot_version,reply_version]() mutable {
            QPointer<NumericEngine> lifetime(&owner);
            const auto current=owner.snapshot();
            if(snapshot_handler && snapshot_version==snapshot_generation && current.epoch==reply.snapshot.epoch &&
               current.revision==reply.snapshot.revision)snapshot_handler(reply.snapshot);
            if(!lifetime)return;
            reply.snapshot=current;
            if(reply_handler && reply_version==reply_generation)reply_handler(std::move(reply));
        },Qt::QueuedConnection);
    }
    void refresh_diagnostics() {
        const auto now=steady_ns();if(now<next_diagnostics_ns)return;
        next_diagnostics_ns=now+500000000;
        const auto source_diagnostics=collect_source_diagnostics();
        {std::lock_guard lock(mutex);update_runtime_diagnostics(steady_ns(),source_diagnostics);}
        if(snapshot_handler)snapshot_handler(owner.snapshot());
    }
    QJsonArray collect_source_diagnostics() const {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        QJsonArray source_diagnostics;
        for(const auto& [node,source]:ingress.sources) {
            const auto d=source.source->diagnostics();
            source_diagnostics.append(QJsonObject{{"node",node},{"backend",d.backend},{"device",d.device},{"endpoint_id",d.endpoint_id},
                {"sample_rate",int(d.sample_rate)},{"delivered_channels",int(d.delivered_channels)},
                {"native_sample_rate",int(d.native_sample_rate)},{"native_channels",int(d.native_channels)},
                {"backend_sample_rate",int(d.backend_sample_rate)},{"backend_channels",int(d.backend_channels)},
                {"native_format",d.native_format},{"backend_format",d.backend_format},{"delivered_format",d.delivered_format},
                {"callback_count",count(d.callback_count)},{"callback_frames",count(d.callback_frames)},
                {"silence_frames",count(d.silence_frames)},{"buffered_frames",count(d.buffered_frames)},
                {"capacity_frames",count(d.capacity_frames)},{"dropped_frames",count(d.dropped_frames)},
                {"discontinuities",count(d.discontinuities)},{"dispatch_latency_ns",count(d.dispatch_latency_ns)}});
        }
        return source_diagnostics;
    }
    struct RateSummary {bool measured=false;RateInterval interval;int priority=0;domain::NodeId node=-1;QString basis;};
    struct NodeRate {std::uint64_t calls=0,errors=0;double seconds=0.,calls_hz=0.,produced_hz=0.,busy_fraction=0.;};
    static DeliveryHub::OutputRateCounter processing_rate_role(std::string_view kind) {
        if(kind=="Window")return {4,"window_outputs"};
        if(kind=="Mixer")return {3,"mixer_outputs"};
        if(kind=="Mel" || kind=="PcmResampler")return {2,"transform_outputs"};
        if(kind=="AudioSource" || kind=="TestSignal" || kind=="SignalGenerator" || kind=="NetworkInput")
            return {1,"source_outputs"};
        return {};
    }
    NodeRate calculate_node_rate(domain::NodeId node,const dataflow_runtime::NodeStats& stats,std::uint64_t now) const {
        const auto prior=rate_baselines.find(node);
        if(prior==rate_baselines.end() || !prior->second.sampled_ns || now<=prior->second.sampled_ns)return {};
        const auto& baseline=prior->second.stats;
        if(stats.calls<baseline.calls || stats.produced<baseline.produced ||
           stats.errors<baseline.errors || stats.self_nanoseconds<baseline.self_nanoseconds)return {};
        const auto seconds=double(now-prior->second.sampled_ns)/1000000000.;
        NodeRate result{.seconds=seconds};
        result.calls=stats.calls-baseline.calls;
        result.errors=stats.errors-baseline.errors;
        result.calls_hz=double(result.calls)/seconds;
        result.produced_hz=double(stats.produced-baseline.produced)/seconds;
        result.busy_fraction=double(stats.self_nanoseconds-baseline.self_nanoseconds)/(seconds*1000000000.);
        return result;
    }
    static void append_rhythm_clipping_statistics(std::string_view kind,
                                                 const dataflow_runtime::NodeStats& stats,QJsonObject& entry) {
        if(kind!="RhythmAnalyzer")return;
        entry.insert("clipped_frames",QString::number(stats.clipped_frames));
        entry.insert("clipped_values",QString::number(stats.clipped_values));
        entry.insert("maximum_before_clamp",double(stats.maximum_before_clamp));
    }

    static void append_node_statistics(const dataflow_runtime::NumericPreparedStage& stage,const dataflow_runtime::NodeStats& stats,
                                       const NodeRate& rate,QJsonArray& nodes,bool current=true) {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        QJsonArray histogram;for(auto value:stats.self_histogram)histogram.append(count(value));
        QJsonObject entry{{"node",stage.node},{"calls",count(stats.calls)},{"produced",count(stats.produced)},
            {"errors",count(stats.errors)},{"self_nanoseconds",count(stats.self_nanoseconds)},
            {"max_self_nanoseconds",count(stats.max_self_nanoseconds)},
            {"deadline_misses",count(stats.deadline_misses)},{"self_histogram",histogram},
            {"calls_hz",rate.calls_hz},{"produced_hz",rate.produced_hz},{"active",rate.calls!=0},
            {"errors_delta",count(rate.errors)},{"busy_fraction",rate.busy_fraction},{"counters_current",current},
            {"measurement_seconds",rate.seconds}};
        append_rhythm_clipping_statistics(stage.kind,stats,entry);
        nodes.append(entry);
    }
    void append_mixer_statistics(const domain::ConfiguredProcessingNode& node,QJsonArray& mixers) const {
        if(node.kind!="Mixer")return;
        const auto count=[](std::uint64_t value){return QString::number(value);};
        for(const auto& port:node.inputs)if(const auto input=executor.mixer_input_stats(node.id,port.id))
            mixers.append(QJsonObject{{"node",node.id},{"port",int(port.id)},{"depth",count(input->depth)},
                {"capacity",count(input->capacity)},{"dropped_samples",count(input->dropped_samples)},
                {"underrun_samples",count(input->underrun_samples)}});
    }
    void sample_processing_rate(domain::NodeId node,const DeliveryHub::OutputRateCounter& rate,
                                double seconds,std::uint64_t completed,RateSummary& summary) const {
        // Lock to the first active stage of a given role for this revision.
        // Upgrade when a more representative stage begins producing.
        if(node!=rate_reference.node && (rate.priority<=rate_reference.priority || !completed))return;
        if(rate.priority<summary.priority || (rate.priority==summary.priority && node>=summary.node))return;
        summary={true,{seconds,completed},rate.priority,node,QString::fromLatin1(rate.basis)};
    }
    void reset_output_rate() noexcept {
        rate_reference={};rate_window={};last_output_rate_sample=0;
    }
    double output_rate_interval(std::uint64_t now) noexcept {
        if(rate_graph_revision!=state.graph_revision){
            rate_graph_revision=state.graph_revision;reset_output_rate();
        }
        const auto prior=std::exchange(last_output_rate_sample,now);
        return prior && now>prior?double(now-prior)/1e9:0.;
    }
    RateSummary collect_output_rate(std::uint64_t now) {
        const auto seconds=output_rate_interval(now);
        RateSummary summary;
        for(auto& [node,counter]:delivery.output_rates){
            const auto completed=counter.published-std::exchange(counter.sampled,counter.published);
            if(seconds>0.)sample_processing_rate(node,counter,seconds,completed,summary);
        }
        if(summary.measured)record_output_rate(summary,now);
        else summary.node=rate_reference.node;
        return summary;
    }
    void record_output_rate(const RateSummary& summary,std::uint64_t now) {
        if(summary.node!=rate_reference.node)rate_window={};
        rate_window.add(summary.interval);
        rate_reference={summary.node,summary.priority,summary.interval,summary.basis,now};
    }
    void collect_node_statistics(const dataflow_runtime::NumericPreparedStage& stage,const dataflow_runtime::NodeStats& stats,QJsonArray& nodes,std::uint64_t now) {
        const auto rate=calculate_node_rate(stage.node,stats,now);
        rate_baselines[stage.node]={stats,now};
        append_node_statistics(stage,stats,rate,nodes);
    }
    void collect_stage(const dataflow_runtime::NumericPreparedStage& stage,QJsonArray& nodes,std::uint64_t now) {
        if(const auto stats=executor.node_stats(stage.node)){
            collect_node_statistics(stage,*stats,nodes,now);return;
        }
        // A busy worker owns the mutable counters. The last owner sample is
        // still a real prepared stage receipt for this graph revision.
        const auto cached=rate_baselines.find(stage.node);
        if(cached!=rate_baselines.end())append_node_statistics(stage,cached->second.stats,{},nodes,false);
    }
    struct ExecutionDiagnostics {RateSummary rate;QJsonArray stages,nodes,mixers;};
    struct StageSample {Impl& owner;ExecutionDiagnostics& out;std::uint64_t now;};
    static void report_stage(void* raw,const dataflow_runtime::NumericPreparedStage& stage) {
        auto& sample=*static_cast<StageSample*>(raw);
        auto& out=sample.out;
        QJsonObject entry{{"node",stage.node},{"kind",QString::fromUtf8(stage.kind.data(),qsizetype(stage.kind.size()))},
            {"origin",QString::fromLatin1(stage.origin.data(),qsizetype(stage.origin.size()))}};
        if(stage.metadata_output)entry.insert("metadata_output",QJsonObject{{"node",stage.metadata_output->node},{"port",stage.metadata_output->port}});
        out.stages.append(entry);
        sample.owner.collect_stage(stage,out.nodes,sample.now);
    }
    ExecutionDiagnostics collect_execution_statistics(std::uint64_t now) {
        ExecutionDiagnostics result;result.rate=collect_output_rate(now);
        if(const auto* plan=executor.plan()){
            StageSample sample{*this,result,now};plan->inspect_numeric_stages(report_stage,&sample);
            for(const auto& node:plan->numeric_definition()->nodes)append_mixer_statistics(node,result.mixers);
        }
        return result;
    }
    QJsonObject last_processing_measurement(std::uint64_t now) const {
        if(!rate_reference.measured_ns || now<rate_reference.measured_ns)return {};
        const double age=double(now-rate_reference.measured_ns)/1000000000.;
        if(age>1.5)return {};
        return {{"processing_rate_node",rate_reference.node},{"processing_rate_basis",rate_reference.basis},
            {"processing_hz",rate_reference.interval.hz()},{"measurement_seconds",rate_reference.interval.seconds},
            {"processing_rate_window",rate_window.diagnostics()},{"age_seconds",age}};
    }
    void append_clock_diagnostics(QJsonArray& clocks,QJsonArray& external) const {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        for(const auto& [id,clock]:ingress.clocks)clocks.append(QJsonObject{{"node",id},{"sample_rate",int(clock.rate)},
            {"lag_samples",count(clock.lag_samples)},{"max_lag_samples",count(clock.max_lag_samples)},
            {"catchup_limits",count(clock.catchup_limits)}});
        for(const auto& [endpoint,input]:ingress.external_inputs)
            external.append(QJsonObject{{"node",endpoint.first},{"port",int(endpoint.second)},{"missing",input.missing},
                {"zero_frames",count(input.zero_frames)},{"external_head_waiting",ingress.external_head_pending(endpoint.first,endpoint.second)}});
    }
    static QJsonObject packet_queue_diagnostics(const SourceIngress::CaptureInput& input) {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        const auto queue=input.packets.stats();
        return QJsonObject{{"node",input.node},{"port",int(input.port)},{"sample_rate",int(input.contract.clock.sample_rate)},
            {"queued_samples",count(queue.queued_samples)},{"capacity_samples",count(queue.capacity_samples)},
            {"queued_packets",count(queue.queued_packets)},{"capacity_packets",count(queue.capacity_packets)},
            {"accepted_samples",count(queue.accepted_samples)},{"overflow_packets",count(queue.overflow_packets)},
            {"dropped_samples",count(queue.dropped_samples+input.dropped_samples)},
            {"discontinuities",count(queue.discontinuities)},
            {"workspace_bytes",count(input.packets.workspace_bytes())}};
    }
    QJsonObject delivery_queue_diagnostics() const {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        return {{"transport_frames",int(delivery.frames.size())},{"transport_rows",int(delivery.rows.size())},
            {"preview_frames",int(delivery.previews.size())},{"preview_rows",int(delivery.preview_rows.size())},
            {"transport_frame_drops",count(delivery.transport_frame_drops)},
            {"transport_row_drops",count(delivery.transport_row_drops)},
            {"preview_coalesced",count(delivery.preview_coalesced)},
            {"preview_row_drops",count(delivery.preview_row_drops)}};
    }
    QJsonObject ready_task_diagnostics() const {
        const auto* context=executor.context();
        if(!context)return {};
        return {{"compute_workers",int(workers.count())},{"reserved_compute_workers",int(MaximumComputeWorkers)},
                {"worker_stack_bytes",int(NumericReadyWorkers::stack_bytes)},
                {"dropped_pcm_packets",QString::number(qulonglong(context->dropped_ready_task_packets()))},
            {"failed_deferred_commits",QString::number(qulonglong(context->failed_ready_task_commits()))},
            {"last_deferred_commit_error",int(context->last_ready_task_commit_error())}};
    }
    void update_runtime_diagnostics(std::uint64_t now,const QJsonArray& source_diagnostics) {
            QJsonArray external,clock_diagnostics,pcm_packets;
            const auto stats=collect_execution_statistics(now);const auto& rate=stats.rate;
            append_clock_diagnostics(clock_diagnostics,external);
            for(const auto& input:ingress.inputs)pcm_packets.append(packet_queue_diagnostics(input));
            state.diagnostics={{"pcm_packet_queues",pcm_packets},{"prepared_stages",stats.stages},{"node_stats",stats.nodes},{"sources",source_diagnostics},{"mixer_inputs",stats.mixers},{"external_inputs",external},
                {"prepared_stage_graph_revision",QString::number(state.graph_revision)},
                {"sample_clocks",clock_diagnostics},{"processing_measured",rate.measured && rate.node>=0},
                {"processing_hz",rate.interval.hz()},{"processing_rate_node",rate.node},{"processing_rate_basis",rate.basis},{"measurement_seconds",rate.interval.seconds},
                {"queues",delivery_queue_diagnostics()},{"ready_tasks",ready_task_diagnostics()},{"scheduler",scheduler_json(executor.scheduler_diagnostics())}};
            if(rate.measured)append_processing_rate_window(now);
            else state.diagnostics.insert("processing_last_measurement",last_processing_measurement(now));
    }
    void append_processing_rate_window(std::uint64_t measured_ns) {
        state.diagnostics.insert("processing_sample_ns",QString::number(measured_ns));
        state.diagnostics.insert("processing_rate_window",rate_window.diagnostics());
    }
    void append_pcm_scheduler_diagnostics(QJsonObject& diagnostics) const {
        std::uint64_t pending=0,settled=0,dropped=0;
        for(const auto& input:ingress.inputs){
            const auto queue=input.packets.stats();
            const auto minimum=input.contract.shape.extents[0].minimum;
            pending+=queue.queued_packets+std::uint64_t(input.retry_stamp || (input.filled && input.filled>=minimum));
            settled+=input.sequence;
            dropped+=queue.dropped_samples+input.dropped_samples;
        }
        diagnostics.insert("pcm_pending_packets",QString::number(pending));
        diagnostics.insert("pcm_settled_packets",QString::number(settled));
        diagnostics.insert("pcm_dropped_samples",QString::number(dropped));
    }
};

NumericEngine::NumericEngine(AudioSourceFactory source,QObject* parent,ProfileDecorator decorate,std::size_t envelope,unsigned worker_budget,
    ProjectionHooks hooks,ComputeWorkerSetup setup):QObject(parent),impl_(std::make_unique<Impl>(*this,std::move(source),std::move(decorate),
        envelope,worker_budget,std::move(hooks),std::move(setup))){}
NumericEngine::~NumericEngine()=default;
void NumericEngine::set_adapter_handlers(std::unique_ptr<QObject> owner,AdapterHandlers handlers) {
    adapter_handlers_={};
    adapter_owner_.reset();
    adapter_owner_=std::move(owner);
    adapter_handlers_=std::move(handlers);
}
EnginePort::PortDeliveryMode NumericEngine::port_delivery_mode() const noexcept{return PortDeliveryMode::CanonicalNumericPortsV2;}
bool NumericEngine::subscribe_numeric_frames(std::vector<EndpointIdentity> endpoints,QString* error) {
    if(endpoints.size()>2048){if(error)*error=QStringLiteral("Numeric subscription limit exceeded");return false;}
    std::sort(endpoints.begin(),endpoints.end());endpoints.erase(std::unique(endpoints.begin(),endpoints.end()),endpoints.end());
    {std::lock_guard lock(impl_->mutex);if(impl_->delivery.subscriptions==endpoints)return true;impl_->delivery.subscriptions=std::move(endpoints);impl_->delivery.normalize_previews_locked();impl_->delivery.frame_active->store(false,std::memory_order_release);impl_->delivery.history_active->store(false,std::memory_order_release);impl_->delivery.frame_active=std::make_shared<std::atomic_bool>(true);impl_->delivery.history_active=std::make_shared<std::atomic_bool>(true);}
    impl_->ingress.reproject_failed_sources();return true;
}
void NumericEngine::set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> handler){std::lock_guard lock(impl_->mutex);impl_->delivery.frame_active->store(false,std::memory_order_release);impl_->delivery.frame_active=std::make_shared<std::atomic_bool>(true);impl_->delivery.frame_handler=handler?std::make_shared<const std::function<void(DeliveredNumericFrame)>>(std::move(handler)):nullptr;}
void NumericEngine::set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> handler){std::lock_guard lock(impl_->mutex);impl_->delivery.history_active->store(false,std::memory_order_release);impl_->delivery.history_active=std::make_shared<std::atomic_bool>(true);impl_->delivery.history_handler=handler?std::make_shared<const std::function<void(DeliveredNumericHistoryRow)>>(std::move(handler)):nullptr;}
void NumericEngine::set_numeric_preview_cadence_hz(int hz){
    impl_->delivery.preview_timer.stop();
    std::lock_guard lock(impl_->mutex);
    impl_->delivery.preview_interval_ms=std::max(1,1000/std::clamp(hz,1,240));
    impl_->delivery.normalize_previews_locked();
    impl_->delivery.preview_last_flush_ns=0;
    if(impl_->delivery.preview_scheduled)QMetaObject::invokeMethod(this,[this]{impl_->delivery.dispatch_previews();},Qt::QueuedConnection);
}
int NumericEngine::numeric_preview_interval_ms() const{return impl_->delivery.preview_interval_ms;}
void NumericEngine::set_snapshot_handler(std::function<void(EngineSnapshot)> handler){++impl_->snapshot_generation;impl_->snapshot_handler=std::move(handler);}
void NumericEngine::set_reply_handler(std::function<void(EngineReply)> handler){++impl_->reply_generation;impl_->reply_handler=std::move(handler);}
EngineSnapshot NumericEngine::snapshot() const {std::lock_guard lock(impl_->mutex);return impl_->state;}
QJsonObject NumericEngine::scheduler_diagnostics() const {
    std::lock_guard lock(impl_->mutex);
    auto diagnostics=scheduler_json(impl_->executor.scheduler_diagnostics());
    diagnostics["admission_closed"]=impl_->execution.admission_closed();
    diagnostics["history_read_pin"]=impl_->history_read_pin.diagnostics();
    impl_->append_pcm_scheduler_diagnostics(diagnostics);return diagnostics;
}
bool NumericEngine::inspect_numeric_buffers(dataflow_runtime::NumericBufferAllocationCallback inspect,void* user) const {
    std::lock_guard lock(impl_->mutex);
    const auto& executor=impl_->executor;
    if(!inspect || !executor.plan() || !executor.context() || executor.has_pending_tasks())return false;
    executor.plan()->inspect_numeric_buffers(*executor.context(),inspect,user);return true;
}
QString NumericEngine::network_warning() const{return adapter_handlers_.warning?adapter_handlers_.warning():impl_->network_error;}
bool NumericEngine::configure_network(QJsonObject config,QString* error){
    return !adapter_handlers_.configure_network || adapter_handlers_.configure_network(config,error);
}
std::uint64_t NumericEngine::register_control_reply_check(std::function<bool(const domain::NumericProcessingGraph&)> check) {
    if(!check || impl_->control_reply_checks.size()>=remote_numeric::ControlMaximumPeers)return 0;
    if(const auto* working=impl_->runtime.working_numeric_graph();working && !check(*working))return 0;
    const auto token=++impl_->next_reply_check;impl_->control_reply_checks.emplace(token,std::move(check));return token;
}
void NumericEngine::unregister_control_reply_check(std::uint64_t token){impl_->control_reply_checks.erase(token);}
graph_core::ProcessingCapabilities NumericEngine::capabilities() const {return impl_->caps;}
std::optional<SessionAdmissionLimits> NumericEngine::admission_limits() const {return session_admission(impl_->profile.admission);}
std::optional<EngineDiagnostic> NumericEngine::check_node(SessionNodeView node) const {
    const auto* definition=CoreGraphAccess::definition(node);
    if(!definition)return {};
    return own_diagnostic(validate_numeric_node(*definition));
}
std::vector<AudioCaptureDevice> NumericEngine::capture_devices(int kind,QString* error) const {
    if(kind<0 || kind>1){if(error)*error=QStringLiteral("Invalid capture source kind");return {};}
    return enumerate_audio_capture_devices(AudioSourceKind(kind),error);
}
std::optional<AudioCaptureDevice> NumericEngine::capture_device(int kind,const QString& id,QString* error) const {
    if(kind<0 || kind>1){if(error)*error=QStringLiteral("Invalid capture source kind");return {};}
    return query_audio_capture_device(AudioSourceKind(kind),id,error);
}
static domain::ProcessingDiagnostic validate_external_extension(const domain::ResolvedProcessingNode& node,
    const dataflow_runtime::NumericRuntimeProfile& profile) {
    try {
        const auto status=dataflow_runtime::PreparedGraph::validate_platform_numeric_extension(node,profile);
        if(status==Status::ok)return {};
        if(status!=Status::exhausted)return {domain::ProcessingError::UnsupportedCombination,node.id};
    }catch(const std::bad_alloc&){}
    return {domain::ProcessingError::ResourceLimit,node.id};
}
domain::ProcessingDiagnostic NumericEngine::validate_numeric_node(const domain::ConfiguredProcessingNode& node) const {
    // Capability and cold descriptor checks do not access execution state.
    // Callers retain the engine lifetime; DSP can continue on its worker concurrently.
    domain::ResolvedProcessingNode resolved;
    const auto diagnostic=domain::resolve_processing_node(node,impl_->profile.admission,resolved);
    if(!diagnostic)return diagnostic;
    const auto capabilities=impl_->device_capabilities();
    if(!capabilities.query || !capabilities.query(capabilities.context,resolved,impl_->profile.resources).supported)
        return {domain::ProcessingError::UnsupportedCombination,node.id};
    return domain::external_numeric_extension_kind(node.kind)?validate_external_extension(resolved,impl_->profile):
        domain::ProcessingDiagnostic{};
}

frames::Status NumericEngine::feed_frame(domain::NodeId node,const frames::View& frame,domain::PortId port,const ExternalIngressHead* head) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->execution.admission_closed() || !impl_->ingress.external_admitted(node,head)){
        impl_->ingress.note_external(node,frame,Status::would_block,port);
        return frames::Status::would_block;
    }
    auto delivered=frame;
    if(const auto source=impl_->ingress.external_inputs.find({node,port});source!=impl_->ingress.external_inputs.end() && source->second.missing && frame.stamp.available)
        delivered.stamp.discontinuity=true;
    const auto result=impl_->ingress.process(node,delivered,port);
    if(result==Status::ok)impl_->ingress.note_external_admission(node,port,head,delivered.stamp.available);
    impl_->ingress.note_external(node,delivered,result,port);return result;
}
frames::Status NumericEngine::feed_owned_frame(domain::NodeId node,const frames::OwnedFrame& frame,
    std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> filled_count,
    domain::PortId port,const ExternalIngressHead* head) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->execution.admission_closed() || !impl_->ingress.external_admitted(node,head)){
        if(frame)impl_->ingress.note_external(node,frame.view(),Status::would_block,port);
        return frames::Status::would_block;
    }
    auto delivered=frame;
    if(const auto source=impl_->ingress.external_inputs.find({node,port});source!=impl_->ingress.external_inputs.end() && source->second.missing && frame.view().stamp.available)
        delivered=frame.with_discontinuity();
    const auto result=impl_->executor.process_owned_port_frame(node,port,delivered,{impl_->state.graph_revision,impl_->state.epoch},
        impl_->delivery.callbacks(),ordinal,std::move(retention_owner),filled_count);
    if(result==frames::Status::ok)impl_->ingress.note_external_admission(node,port,head,delivered.view().stamp.available);
    impl_->ingress.note_external(node,delivered.view(),result,port);return result;
}
void NumericEngine::reserve_external_head(ExternalIngressHead& head,domain::NodeId node,domain::PortId port) {
    std::lock_guard lock(impl_->mutex);impl_->ingress.reserve_external_head(head,node,port);
}
void NumericEngine::release_external_head(ExternalIngressHead& head) {
    std::lock_guard lock(impl_->mutex);impl_->ingress.release_external_head(head);
}
void NumericEngine::synchronize_control_state(const graph_core::ProcessingReply& reply) {
    impl_->project(reply);
    std::lock_guard lock(impl_->mutex);impl_->ingress.capture_requested=reply.state.run_requested;
}
frames::Status NumericEngine::mark_external_unavailable(domain::NodeId node,domain::PortId port,const frames::Stamp& last,
    const ExternalIngressHead* head,std::optional<std::uint64_t> expected_receipt) {
    std::lock_guard lock(impl_->mutex);
    // An older connection cannot publish a marker against the current provider.
    if(expected_receipt && !impl_->ingress.external_receipt_current(node,port,*expected_receipt))return frames::Status::unavailable;
    if(impl_->execution.admission_closed() || !impl_->ingress.external_admitted(node,head))return frames::Status::would_block;
    auto marker=last;marker.available=false;marker.discontinuity=true;
    const auto status=impl_->executor.advance_missing_port_frame(node,port,marker,{impl_->state.graph_revision,impl_->state.epoch},impl_->delivery.callbacks());
    if(status==frames::Status::ok){
        impl_->ingress.note_external_admission(node,port,head,false);
        frames::View observed;observed.stamp=marker;impl_->ingress.note_external(node,observed,status,port);
    }
    return status;
}
void NumericEngine::with_control_service(const std::function<void(graph_core::ProcessingControlService&)>& call) {
    bool changed=false;
    {std::lock_guard control_lock(impl_->control_mutex);
        const auto prior=snapshot();
        call(*impl_->service);const auto reply=impl_->command(graph_core::GetState{});
        impl_->project(reply);
        {std::lock_guard lock(impl_->mutex);impl_->ingress.capture_requested=reply.state.run_requested;
            changed=prior.graph_revision!=impl_->state.graph_revision;}}
    if(changed){impl_->ingress.reconcile_sources();if(impl_->snapshot_handler)impl_->snapshot_handler(snapshot());}
}
std::uint64_t NumericEngine::subscribe_numeric_tap(std::vector<EndpointIdentity> endpoints,
    std::function<void(DeliveredNumericFrame)> frame,std::function<void(DeliveredNumericHistoryRow)> history) {
    std::sort(endpoints.begin(),endpoints.end());
    std::lock_guard lock(impl_->mutex);
    if(impl_->delivery.taps.size()>=8 || endpoints.size()>2048)return 0;
    const auto token=++impl_->delivery.next_tap;
    impl_->delivery.taps.emplace(token,DeliveryHub::Tap{std::make_shared<std::atomic_bool>(true),std::move(endpoints),frame?std::make_shared<const std::function<void(DeliveredNumericFrame)>>(std::move(frame)):nullptr,history?std::make_shared<const std::function<void(DeliveredNumericHistoryRow)>>(std::move(history)):nullptr});
    impl_->delivery.update_tap_budget();return token;
}
void NumericEngine::update_numeric_tap(std::uint64_t token,std::vector<EndpointIdentity> endpoints) {
    if(endpoints.size()>2048)return;
    if(endpoints.empty())endpoints.push_back({"",-1,pipeline::PortDirection::Output,0});
    std::sort(endpoints.begin(),endpoints.end());
    std::lock_guard lock(impl_->mutex);auto it=impl_->delivery.taps.find(token);if(it==impl_->delivery.taps.end()||it->second.endpoints==endpoints)return;
    it->second.active->store(false,std::memory_order_release);it->second.active=std::make_shared<std::atomic_bool>(true);it->second.endpoints=std::move(endpoints);
    impl_->delivery.update_tap_budget();
}
void NumericEngine::unsubscribe_numeric_tap(std::uint64_t token) {std::lock_guard lock(impl_->mutex);if(auto it=impl_->delivery.taps.find(token);it!=impl_->delivery.taps.end()){it->second.active->store(false,std::memory_order_release);impl_->delivery.taps.erase(it);impl_->delivery.update_tap_budget();}}
SessionStatus NumericEngine::query_numeric(const EndpointIdentity& endpoint,DeliveredNumericFrame& out,std::uint64_t* ordinal,
    std::uint64_t* filled_count,bool* is_history,std::optional<QueryIdentity> identity) {
    return query_numeric_impl(endpoint,out,ordinal,filled_count,is_history,identity,false);
}
SessionStatus NumericEngine::query_preview_numeric(const EndpointIdentity& endpoint,DeliveredNumericFrame& out,std::uint64_t* ordinal,
    std::uint64_t* filled_count,bool* is_history,QueryIdentity identity) {
    return query_numeric_impl(endpoint,out,ordinal,filled_count,is_history,identity,true);
}
SessionStatus NumericEngine::query_numeric_impl(const EndpointIdentity& endpoint,DeliveredNumericFrame& out,std::uint64_t* ordinal,
    std::uint64_t* filled_count,bool* is_history,std::optional<QueryIdentity> identity,bool latest) {
    if(is_history)*is_history=false;
    const auto wait_start=(core::perf::enabled.load(std::memory_order_relaxed) || core::telemetry::enabled())?core::perf::now():0;
    std::lock_guard lock(impl_->mutex);
    if(wait_start)core::perf::record(core::perf::Stage::NumericQueryWait,wait_start,core::perf::now()-wait_start);
    core::perf::Scope hold(core::perf::Stage::NumericQueryHold);
    const auto context=impl_->delivery.contexts.find(endpoint);
    if(context==impl_->delivery.contexts.end() || !impl_->executor.plan() || !impl_->executor.context())return SessionStatus::unavailable;
    const auto history=impl_->delivery.history_ordinals.find(endpoint);
    if(history==impl_->delivery.history_ordinals.end())return SessionStatus::unsupported_version;
    const auto status=SessionStatus(impl_->query_history(endpoint,context->second,out,ordinal,filled_count,is_history,identity,latest));
    impl_->post_ready_commit();
    return status;
}
void NumericEngine::cancel_numeric_queries(std::optional<QueryIdentity> identity) {
    std::lock_guard lock(impl_->mutex);impl_->cancel_queries_locked(identity,false);
    impl_->post_ready_commit();
}
void NumericEngine::cancel_preview_numeric_query(QueryIdentity identity) {
    std::lock_guard lock(impl_->mutex);impl_->cancel_queries_locked(identity,true);
    impl_->post_ready_commit();
}
quint64 NumericEngine::submit(EngineCommand request) {
    return impl_->enqueue_command(std::move(request));
}
}

