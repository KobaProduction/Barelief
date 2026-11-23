#include <pipeline/session_frame_access.h>
#include <pipeline/graph_editor_access.h>
#include <desktop/numeric_source_format.h>
#include <desktop/numeric_graph_budget.h>
#include "numeric_engine_ingress.h"
#include "numeric_ready_workers.h"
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

namespace pipeline {
namespace frames=graph_core::frames;
namespace {
using namespace numeric_engine_detail;
dataflow_runtime::NumericRuntimeProfile desktop_profile() {
    // Process admission charges bounded delivery and control ownership ceilings
    // separately from the graph's plan/payload/scratch. These are reservations,
    // not an assertion that each ceiling is allocated at startup.
    constexpr std::size_t fixed=2*DeliveryArena::slot_count*(DeliveryArena::payload_bytes+DeliveryArena::metadata_bytes)
        +HistorySnapshotArena::slot_count*(HistorySnapshotArena::payload_bytes+HistorySnapshotArena::metadata_bytes)
        +(384+48)*1024*1024+remote_numeric::ControlTransportReservationBytes;
    auto profile=dataflow_runtime::NumericRuntimeProfile{{desktop::NumericGraphBudget::nodes,desktop::NumericGraphBudget::edges,16,32,1024*1024,4*1024*1024,{}},
        {{desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::payload_bytes,1024*1024},fixed,desktop::NumericFrameBudget::payload_bytes},
        {32768,8,262144,262144,16*1024*1024},{true,true,true},true};
    graph_core::processing_values::set_frame_limits(profile.admission,frame_limits);
    profile.shared_silence_bytes=0;
    profile.monotonic_nanoseconds=[](void*) noexcept -> std::uint64_t {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    return desktop::with_numeric_dsp(std::move(profile));
}
dataflow_runtime::NumericRuntimeProfile selected_profile(NumericEngine::ProfileDecorator decorate,std::size_t envelope,
    dataflow_runtime::ReadyTaskExecutor* workers,unsigned worker_budget) {
    constexpr auto ordinary=remote_numeric::DesktopControlEnvelopeBytes;
    if(envelope<ordinary || envelope>16*1024*1024)throw std::invalid_argument("Local CONTROL envelope must be4..16MiB");
    auto profile=decorate?decorate(desktop_profile()):desktop_profile();
    if(workers){
        profile.ready_task_executor=workers;
        profile.ready_task_workers=worker_budget-1;
        profile.ready_task_slots=std::max(profile.ready_task_slots,std::size_t(worker_budget-1));
    }
    // Conservative cold ownership for graph/capability projection and the two
    // codec workspaces; ordinary transport reservations remain unchanged.
    const auto extra=4*(envelope-ordinary);
    if(extra>SIZE_MAX-profile.resources.retained_working_bytes)throw std::invalid_argument("Local CONTROL reservation overflow");
    profile.resources.retained_working_bytes+=extra;
    if(profile.resources.retained_working_bytes>profile.resources.max_peak_bytes)throw std::invalid_argument("Local CONTROL reservation exceeds process budget");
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
    const auto endpoints=enumerate_audio_capture_devices(kind);
    const auto configured=devices.find(id);
    const auto endpoint=std::find_if(endpoints.begin(),endpoints.end(),[&](const auto& device){
        return configured==devices.end()?device.is_default:device.id==configured->second;
    });
    if(endpoint==endpoints.end() || !endpoint->native_channels || !endpoint->native_sample_rate)return {};
    return *endpoint;
}
bool capture_failure(QString* error,const QString& message) {
    if(error)*error=message;
    return false;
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
    NumericReadyWorkers workers{[this]{post_ready_commit();}};
    const dataflow_runtime::NumericRuntimeProfile profile;
    ExecutionBoundary execution;
    std::mutex& mutex;
    EngineSnapshot& state;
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
    std::uint64_t next_reply_check=0,next_diagnostics_ns=0,rate_sample_ns=0,rate_graph_revision=0;
    std::map<domain::NodeId,dataflow_runtime::NodeStats> rate_baselines;
    std::map<std::uint64_t,std::function<bool(const domain::NumericProcessingGraph&)>> control_reply_checks;
    std::unique_lock<std::mutex> pending_commit;
    std::uint64_t control_request=0,public_request=0;
    QTimer timer;
    std::function<void(EngineSnapshot)> snapshot_handler;
    std::function<void(EngineReply)> reply_handler;
    QString network_error;
    std::uint64_t snapshot_generation=0,reply_generation=0;
    Impl(NumericEngine& target,AudioSourceFactory source,NumericEngine::ProfileDecorator decorate,std::size_t envelope,unsigned worker_budget):owner(target),local_control_envelope_bytes(envelope),
        profile(selected_profile(std::move(decorate),envelope,worker_budget>1?&workers:nullptr,worker_budget)),execution(target,profile),
        mutex(execution.mutex),state(execution.state),executor(execution.executor),delivery(execution),ingress(execution,delivery,std::move(source)) {
        if(worker_budget!=1 && worker_budget!=2 && worker_budget!=4)throw std::invalid_argument("Numeric worker budget must be 1, 2 or 4");
        workers.start(worker_budget-1);
        ingress.snapshot_changed=[this]{if(snapshot_handler)snapshot_handler(owner.snapshot());};
        initialize_control_service();
        auto reply=command(graph_core::GetState{});project(reply);
        initialize_diagnostics_timer();
    }
    void commit_ready_locked() noexcept {
        executor.commit_frames({state.graph_revision,state.epoch},delivery.callbacks());
    }
    void post_ready_commit() noexcept {
        if(ready_commit_posted.exchange(true,std::memory_order_acq_rel))return;
        QMetaObject::invokeMethod(&owner,[this]{
            ready_commit_posted.store(false,std::memory_order_release);
            std::lock_guard lock(mutex);
            if(!execution.admission_closed)commit_ready_locked();
        },Qt::QueuedConnection);
    }
    // Freeze new work while the owner waits. Borrowed publication is retained
    // under the execution lock. DeliveryHub invokes consumers after unlocking.
    void drain_ready(std::unique_lock<std::mutex>& lock) {
        auto* context=executor.context();
        auto* queue=context?context->ready_task_queue():nullptr;
        while(queue && !queue->empty()) {
            const auto prior=workers.completions();
            commit_ready_locked();
            if(queue->empty())return;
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
    ~Impl(){shutdown_platform_graph();workers.stop();}
    std::uint64_t now_ms() const noexcept override {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    graph_core::ProcessingReply command(const graph_core::ProcessingCommand& value) {
        return service->submit(local,{++control_request,state.revision},value);
    }
    void project(const graph_core::ProcessingReply& reply) {
        // Runtime replacement and its public revision become visible atomically.
        auto lock=pending_commit.owns_lock()?std::move(pending_commit):std::unique_lock<std::mutex>(mutex);
        const bool graph_changed=state.graph_revision!=reply.state.graph_revision || !state.processing;
        state.epoch=reply.state.epoch;state.revision=reply.state.revision;state.graph_revision=reply.state.graph_revision;
        if(graph_changed)project_graph(reply.state.applied_numeric!=nullptr);
        state.statuses[QStringLiteral("analyzer")]={reply.state.run_requested?State::Running:State::Stopped,{},state.revision};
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
            QPointer<NumericEngine> lifetime(&owner);refresh_diagnostics();if(lifetime)delivery.drain();
        });
        timer.start(16);
    }
    Status prepare_platform_graph(const graph_core::ProcessingPreparationDefinition& definition,const graph_core::NumericRuntimeLimits& limits,graph_core::PreparedExecution& out) {
        const auto& graph=definition.configured();
        dataflow_runtime::GraphExecutor::PreparationBase base;
        auto platform_limits=limits;
        const auto capture_status=prepare_capture_limits(graph,base,platform_limits);
        if(capture_status!=Status::ok)return capture_status;
        const auto status=executor.stage_platform_execution(definition,platform_limits,base,out);
        if(status!=Status::ok){qWarning("Numeric cold prepare failed: graph=%s status=%d nodes=%zu",graph.graph_id.c_str(),int(status),graph.nodes.size());return status;}
        {std::lock_guard lock(mutex);const auto registered=executor.register_platform_execution(out,base);if(registered!=Status::ok)qWarning("Numeric cold prepare registration failed: status=%d",int(registered));return registered;}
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
        if(!ingress.native_capture_backend)return true;
        for(const auto& node:graph.nodes)
            if(node.kind=="AudioSource"&&!native_capture_format_supported(node))return false;
        return true;
    }
    bool native_capture_format_supported(const domain::ConfiguredProcessingNode& node) const {
        const auto kind=physical_capture_kind(node);
        if(!kind)return false;
        const auto& devices=preparing_capture_devices?*preparing_capture_devices:ingress.capture_devices;
        const auto endpoint=native_capture_device(*kind,node.id,devices);
        if(!endpoint)return true;
        if(desktop::numeric_source_output_count(node,endpoint->native_channels)!=domain::data_outputs(node).size())return false;
        return std::all_of(node.outputs.begin(),node.outputs.end(),[rate=endpoint->native_sample_rate](const auto& output){
            return output_uses_native_rate(output,rate);
        });
    }
    Status retained_platform_storage(dataflow_runtime::GraphExecutor::PreparationBase& base,std::size_t& bytes) {
        std::lock_guard lock(mutex);base=executor.snapshot_preparation_base();bytes=ingress.working_capture_bytes;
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
        try {
            execution.admission_closed=true;
            drain_ready(lock);
            execution.admission_closed=false;
            const auto status=replace_platform_graph(graph,std::move(prepared));
            if(status!=Status::ok)return status;
            // Keep the same serialization lock until project publishes revision.
            pending_commit=std::move(lock);return Status::ok;
        } catch(const std::bad_alloc&) {return Status::exhausted;}
    }
    Status replace_platform_graph(const domain::NumericProcessingGraph& graph,graph_core::PreparedExecution&& prepared) {
        SourceIngress::Staged sources;
        DeliveryHub::Staged deliveries;
        const auto status=stage_and_apply(graph,std::move(prepared),sources,deliveries);
        if(status!=Status::ok)return status;
        ingress.commit(std::move(sources));
        delivery.commit(std::move(deliveries));
        return Status::ok;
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
        timer.stop();delivery.preview_timer.stop();ingress.clock_timer.stop();ingress.stop_sources();
        std::unique_lock lock(mutex);delivery.wled_timer.stop();
        execution.admission_closed=true;
        executor.cancel_ready_tasks();drain_ready(lock);
        const auto status=executor.shutdown_platform_execution();ingress.capture_requested=false;
        ingress.clear();delivery.clear();execution.admission_closed=false;return status;
    }
    Status query_cached_matrix(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
                               DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count) {
        const auto cached=delivery.latest_matrices.find(endpoint);
        if(cached==delivery.latest_matrices.end() || !cached->second.frame)return Status::unavailable;
        out=cached->second;out.context=context;out.delivery={state.graph_revision,state.epoch};
        if(ordinal)*ordinal=0;if(filled_count)*filled_count=0;return Status(out.status);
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
    Status query_history(const EndpointIdentity& endpoint,const std::shared_ptr<const NumericDeliveryContext>& context,
                         DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,bool* is_history) {
        frames::View borrowed;
        std::uint64_t occupancy=0,accepted_ordinal=0;
        const auto result=Status(executor.history_frame(endpoint.node,endpoint.port,borrowed,&occupancy,&accepted_ordinal));
        if(result==Status::incompatible_contract)return query_cached_matrix(endpoint,context,out,ordinal,filled_count);
        if(result!=Status::ok && result!=Status::unavailable)return result;
        if(is_history)*is_history=true;
        return retain_history_result(borrowed,context,result,out,ordinal,filled_count,accepted_ordinal,occupancy);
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
        const auto prepared=prepare_public_graph(dto,capture_devices);
        if(!prepared.accepted){record_public_apply_failure(prepared,reply);return;}
        auto prior_devices=std::move(ingress.capture_devices);
        ingress.capture_devices=std::move(capture_devices);
        const auto result=command(graph_core::ApplyProcessing{prepared.prepared_token,dto.numeric->graph_id});
        if(!result.accepted)ingress.capture_devices=std::move(prior_devices);
        project(result);reply.accepted=result.accepted;reconcile=result.accepted;
        if(result.accepted)ingress.capture_requested=result.state.run_requested;
        if(!result.accepted)record_public_apply_failure(result,reply);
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
        if(public_preparation){reply.error=QStringLiteral("A preparation is already pending");return nullptr;}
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
        return resolved;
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
        {std::lock_guard lock(mutex);update_runtime_diagnostics(now,source_diagnostics);}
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
    struct RateSummary {bool measured=false;double seconds=0.,hz=0.;int priority=0;domain::NodeId node=-1;QString basis;};
    struct NodeRate {std::uint64_t calls=0,errors=0;double calls_hz=0.,produced_hz=0.,busy_fraction=0.;};
    static std::pair<int,QString> processing_rate_role(std::string_view kind) {
        if(kind=="Window")return {4,QStringLiteral("window_outputs")};
        if(kind=="Mixer")return {3,QStringLiteral("mixer_outputs")};
        if(kind=="Mel" || kind=="PcmResampler")return {2,QStringLiteral("transform_outputs")};
        if(kind=="AudioSource" || kind=="TestSignal" || kind=="SignalGenerator" || kind=="NetworkInput")
            return {1,QStringLiteral("source_outputs")};
        return {};
    }
    NodeRate calculate_node_rate(domain::NodeId node,const dataflow_runtime::NodeStats& stats,const RateSummary& summary) const {
        const auto prior=rate_baselines.find(node);
        const bool comparable=summary.measured && prior!=rate_baselines.end() &&
            stats.calls>=prior->second.calls && stats.produced>=prior->second.produced &&
            stats.errors>=prior->second.errors && stats.self_nanoseconds>=prior->second.self_nanoseconds;
        if(!comparable)return {};
        NodeRate result;
        result.calls=stats.calls-prior->second.calls;
        result.errors=stats.errors-prior->second.errors;
        result.calls_hz=double(result.calls)/summary.seconds;
        result.produced_hz=double(stats.produced-prior->second.produced)/summary.seconds;
        result.busy_fraction=double(stats.self_nanoseconds-prior->second.self_nanoseconds)/(summary.seconds*1000000000.);
        return result;
    }
    static void append_rhythm_clipping_statistics(const domain::ConfiguredProcessingNode& node,
                                                 const dataflow_runtime::NodeStats& stats,QJsonObject& entry) {
        if(node.kind!="RhythmAnalyzer")return;
        entry.insert("clipped_frames",QString::number(stats.clipped_frames));
        entry.insert("clipped_values",QString::number(stats.clipped_values));
        entry.insert("maximum_before_clamp",double(stats.maximum_before_clamp));
    }

    void append_node_statistics(const domain::ConfiguredProcessingNode& node,const dataflow_runtime::NodeStats& stats,
                                const NodeRate& rate,QJsonArray& nodes,QJsonArray& mixers) {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        QJsonArray histogram;for(auto value:stats.self_histogram)histogram.append(count(value));
        QJsonObject entry{{"node",node.id},{"calls",count(stats.calls)},{"produced",count(stats.produced)},
            {"errors",count(stats.errors)},{"self_nanoseconds",count(stats.self_nanoseconds)},
            {"max_self_nanoseconds",count(stats.max_self_nanoseconds)},
            {"deadline_misses",count(stats.deadline_misses)},{"self_histogram",histogram},
            {"calls_hz",rate.calls_hz},{"produced_hz",rate.produced_hz},{"active",rate.calls!=0},
            {"errors_delta",count(rate.errors)},{"busy_fraction",rate.busy_fraction}};
        append_rhythm_clipping_statistics(node,stats,entry);
        nodes.append(entry);
        for(const auto& port:node.inputs)if(const auto input=executor.mixer_input_stats(node.id,port.id))
            mixers.append(QJsonObject{{"node",node.id},{"port",int(port.id)},{"depth",count(input->depth)},
                {"capacity",count(input->capacity)},{"dropped_samples",count(input->dropped_samples)},
                {"underrun_samples",count(input->underrun_samples)}});
    }
    void collect_node_statistics(const domain::ConfiguredProcessingNode& node,const dataflow_runtime::NodeStats& stats,RateSummary& summary,QJsonArray& nodes,QJsonArray& mixers) {
                const auto rate=calculate_node_rate(node.id,stats,summary);
                const auto [priority,basis]=processing_rate_role(node.kind);
                if(priority>summary.priority || (priority==summary.priority && priority && rate.produced_hz>summary.hz)){
                    summary.priority=priority;summary.hz=rate.produced_hz;summary.node=node.id;summary.basis=basis;}
                rate_baselines[node.id]=stats;
                append_node_statistics(node,stats,rate,nodes,mixers);
    }
    RateSummary collect_execution_statistics(std::uint64_t now,QJsonArray& nodes,QJsonArray& mixers) {
        if(rate_graph_revision!=state.graph_revision){rate_graph_revision=state.graph_revision;rate_sample_ns=0;rate_baselines.clear();}
        RateSummary summary;summary.measured=rate_sample_ns && now>rate_sample_ns;
        summary.seconds=summary.measured?double(now-rate_sample_ns)/1000000000.:0.;
        if(executor.plan())for(const auto& node:executor.plan()->numeric_definition()->nodes)
            if(const auto stats=executor.node_stats(node.id)) {
                collect_node_statistics(node,*stats,summary,nodes,mixers);
            }
        rate_sample_ns=now;
        return summary;
    }
    void append_clock_diagnostics(QJsonArray& clocks,QJsonArray& external) const {
        const auto count=[](std::uint64_t value){return QString::number(value);};
        for(const auto& [id,clock]:ingress.clocks)clocks.append(QJsonObject{{"node",id},{"sample_rate",int(clock.rate)},
            {"lag_samples",count(clock.lag_samples)},{"max_lag_samples",count(clock.max_lag_samples)},
            {"catchup_limits",count(clock.catchup_limits)}});
        for(const auto& [node,input]:ingress.external_inputs)
            external.append(QJsonObject{{"node",node},{"missing",input.missing},{"zero_frames",count(input.zero_frames)}});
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
        return {{"dropped_pcm_packets",QString::number(qulonglong(context->dropped_ready_task_packets()))},
            {"failed_deferred_commits",QString::number(qulonglong(context->failed_ready_task_commits()))},
            {"last_deferred_commit_error",int(context->last_ready_task_commit_error())}};
    }
    void update_runtime_diagnostics(std::uint64_t now,const QJsonArray& source_diagnostics) {
            QJsonArray nodes,mixers,external,clock_diagnostics,pcm_packets;
            const auto rate=collect_execution_statistics(now,nodes,mixers);
            append_clock_diagnostics(clock_diagnostics,external);
            for(const auto& input:ingress.inputs)pcm_packets.append(packet_queue_diagnostics(input));
            state.diagnostics={{"pcm_packet_queues",pcm_packets},{"node_stats",nodes},{"sources",source_diagnostics},{"mixer_inputs",mixers},{"external_inputs",external},
                {"sample_clocks",clock_diagnostics},{"processing_measured",rate.measured && rate.node>=0},
                {"processing_hz",rate.hz},{"processing_rate_node",rate.node},{"processing_rate_basis",rate.basis},{"measurement_seconds",rate.seconds},
                {"queues",delivery_queue_diagnostics()},{"ready_tasks",ready_task_diagnostics()}};
    }
};

NumericEngine::NumericEngine(AudioSourceFactory source,QObject* parent,ProfileDecorator decorate,std::size_t envelope,unsigned worker_budget):QObject(parent),impl_(std::make_unique<Impl>(*this,std::move(source),std::move(decorate),envelope,worker_budget)){}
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
void NumericEngine::set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> handler){std::lock_guard lock(impl_->mutex);impl_->delivery.frame_active->store(false,std::memory_order_release);impl_->delivery.frame_active=std::make_shared<std::atomic_bool>(true);impl_->delivery.frame_handler=std::move(handler);}
void NumericEngine::set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> handler){std::lock_guard lock(impl_->mutex);impl_->delivery.history_active->store(false,std::memory_order_release);impl_->delivery.history_active=std::make_shared<std::atomic_bool>(true);impl_->delivery.history_handler=std::move(handler);}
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

frames::Status NumericEngine::feed_frame(domain::NodeId node,const frames::View& frame) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->execution.admission_closed)return frames::Status::would_block;
    auto delivered=frame;
    if(const auto source=impl_->ingress.external_inputs.find(node);source!=impl_->ingress.external_inputs.end() && source->second.missing && frame.stamp.available)
        delivered.stamp.discontinuity=true;
    const auto result=impl_->ingress.process(node,delivered);impl_->ingress.note_external(node,delivered,result);return result;
}
frames::Status NumericEngine::feed_owned_frame(domain::NodeId node,const frames::OwnedFrame& frame,
    std::optional<std::uint64_t> ordinal,std::shared_ptr<const void> retention_owner,std::optional<std::uint64_t> filled_count) {
    std::lock_guard lock(impl_->mutex);
    if(impl_->execution.admission_closed)return frames::Status::would_block;
    auto delivered=frame;
    if(const auto source=impl_->ingress.external_inputs.find(node);source!=impl_->ingress.external_inputs.end() && source->second.missing && frame.view().stamp.available)
        delivered=frame.with_discontinuity();
    const auto result=impl_->executor.process_owned_frame(node,delivered,{impl_->state.graph_revision,impl_->state.epoch},
        impl_->delivery.callbacks(),ordinal,std::move(retention_owner),filled_count);
    impl_->ingress.note_external(node,delivered.view(),result);return result;
}
void NumericEngine::synchronize_control_state(const graph_core::ProcessingReply& reply) {
    impl_->project(reply);
    std::lock_guard lock(impl_->mutex);impl_->ingress.capture_requested=reply.state.run_requested;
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
    std::lock_guard lock(impl_->mutex);
    if(impl_->delivery.taps.size()>=8 || endpoints.size()>2048)return 0;
    const auto token=++impl_->delivery.next_tap;
    impl_->delivery.taps.emplace(token,DeliveryHub::Tap{std::make_shared<std::atomic_bool>(true),std::move(endpoints),std::move(frame),std::move(history)});
    impl_->delivery.update_tap_budget();return token;
}
void NumericEngine::update_numeric_tap(std::uint64_t token,std::vector<EndpointIdentity> endpoints) {
    if(endpoints.size()>2048)return;
    if(endpoints.empty())endpoints.push_back({"",-1,pipeline::PortDirection::Output,0});
    std::lock_guard lock(impl_->mutex);auto it=impl_->delivery.taps.find(token);if(it==impl_->delivery.taps.end()||it->second.endpoints==endpoints)return;
    it->second.active->store(false,std::memory_order_release);it->second.active=std::make_shared<std::atomic_bool>(true);it->second.endpoints=std::move(endpoints);
    impl_->delivery.update_tap_budget();
}
void NumericEngine::unsubscribe_numeric_tap(std::uint64_t token) {std::lock_guard lock(impl_->mutex);if(auto it=impl_->delivery.taps.find(token);it!=impl_->delivery.taps.end()){it->second.active->store(false,std::memory_order_release);impl_->delivery.taps.erase(it);impl_->delivery.update_tap_budget();}}
SessionStatus NumericEngine::query_numeric(const EndpointIdentity& endpoint,DeliveredNumericFrame& out,std::uint64_t* ordinal,std::uint64_t* filled_count,bool* is_history) {
    if(is_history)*is_history=false;
    const auto wait_start=(core::perf::enabled.load(std::memory_order_relaxed) || core::telemetry::enabled())?core::perf::now():0;
    std::lock_guard lock(impl_->mutex);
    if(wait_start)core::perf::record(core::perf::Stage::NumericQueryWait,wait_start,core::perf::now()-wait_start);
    core::perf::Scope hold(core::perf::Stage::NumericQueryHold);
    const auto context=impl_->delivery.contexts.find(endpoint);
    if(context==impl_->delivery.contexts.end() || !impl_->executor.plan() || !impl_->executor.context())return SessionStatus::unavailable;
    const auto history=impl_->delivery.history_ordinals.find(endpoint);
    if(history==impl_->delivery.history_ordinals.end())return SessionStatus::unsupported_version;
    return SessionStatus(impl_->query_history(endpoint,context->second,out,ordinal,filled_count,is_history));
}
quint64 NumericEngine::submit(EngineCommand request) {
    const auto id=++impl_->public_request;EngineReply reply;reply.request_id=id;bool reconcile=false;
    QString adapter_error;
    std::map<domain::NodeId,QString> capture_devices;
    const auto adapter_valid=impl_->preflight_public_adapters(request,capture_devices,adapter_error);
    QJsonObject committed_adapters;
    impl_->dispatch_public_command(request,reply,reconcile,committed_adapters,std::move(capture_devices),adapter_valid,adapter_error);
    if(reconcile)impl_->reconcile_public_apply(committed_adapters);
    impl_->queue_public_reply(std::move(reply));
    return id;
}
}

