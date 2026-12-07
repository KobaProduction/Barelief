#pragma once
#include <graph_core/graph_lifecycle.h>
#include <graph_core/frame_runtime.h>
#include <signal_contracts/numeric_frame_gather.h>
#include <dsp_kernels/kernel_support.h>
#include <dsp_kernels/prepared_resampler.h>
#include <dsp_kernels/fourier_backend.h>
#include <dsp_kernels/frequency_profile.h>
#include <dataflow_runtime/numeric_operation.h>
#include <dataflow_runtime/ready_tasks.h>
#include <dataflow_runtime/execution_capability.h>
#include <dataflow_runtime/streaming_rhythm_timing.h>

namespace dataflow_runtime {
namespace detail {struct StreamingRhythmTestAccess;}
using signal_contracts::Status;
using graph_core::frames::IngressDelivery;
enum class NumericAdmission {Accepted,NotAccepted,Rejected};
enum class SourceRetryState : std::uint8_t {
    Ready,Inactive,InvalidSource,Servicing,HistoryFence,ResumeBarrier,TerminalCredit,TaskCredit
};
enum class SourceResultPhase {Free,Pending,Computing,Finished,Routing,Retained};
enum class SourceResultLinkKind : std::uint8_t {RoutePending,RouteCausalWait,RouteResultWait,TaskReader,ProjectionReader};
// Owner-side diagnostics. Slots and wait keys use prepared-plan numbering.
// The event identifies this occupancy of a physical record within the plan.
struct SourceResultRecord {
    std::size_t slot=0,readers=0,ring_readers=0,wait_key=std::size_t(-1);
    std::uint64_t event=0,invocation=0,epoch=0,revision=0,producer_epoch=0,generation=0,sequence=0,sample_count=0;
    std::int64_t sample_begin=0,timestamp_ticks=0;
    domain::NodeId wait_node=-1;
    domain::PortId ingress_port=0;
    SourceResultPhase phase=SourceResultPhase::Free;
    TaskWorkState work=TaskWorkState::None;
    bool published=false,has_sample_interval=false,discontinuity=false;
    bool operator==(const SourceResultRecord&) const noexcept=default;
};
struct SourceResultLink {
    std::size_t owner_slot=0,slot=0,lane=0,wait_key=std::size_t(-1),workspace_wait_key=std::size_t(-1);
    std::uint64_t invocation=0;
    domain::NodeId node=-1,wait_node=-1;
    std::optional<domain::PortId> port;
    SourceResultLinkKind kind=SourceResultLinkKind::RoutePending;
    SourceResultPhase phase=SourceResultPhase::Free;
    TaskWorkState work=TaskWorkState::None;
    bool ring_reader=false;
    bool operator==(const SourceResultLink&) const noexcept=default;
};
struct SourceResultWitness {
    std::array<SourceResultRecord,8> records{};
    std::array<SourceResultLink,24> links{};
    std::size_t occupied=0,links_used=0;
    bool links_truncated=false;
    bool operator==(const SourceResultWitness&) const noexcept=default;
};
struct NumericSubmission {
    NumericAdmission admission=NumericAdmission::Rejected;
    std::uint64_t ticket=0;
    Status status=Status::invalid_argument;
};
struct SchedulerDiagnostics {
    std::uint64_t accepted=0,not_accepted=0,rejected=0,terminal=0,failed=0,cancelled=0,stale=0,dropped_packets=0,dropped_samples=0;
    std::size_t active_tasks=0,peak_tasks=0,task_capacity=0,active_ingress=0,peak_ingress=0,ingress_capacity=0;
    std::size_t ready=0,finished=0,ready_capacity=0,peak_ready=0,peak_finished=0;
    std::size_t prepared_reserved_bytes=0,active_output_leases=0,peak_output_leases=0;
    std::size_t output_lease_capacity=0;
    std::size_t active_publications=0,peak_publications=0,publication_capacity=0;
    std::size_t active_workspaces=0,peak_workspaces=0,workspace_capacity=0;
    std::size_t active_reorder=0,peak_reorder=0,reorder_capacity=0;
    std::size_t pinned_history=0,peak_pinned_history=0,pinned_history_capacity=0;
    std::size_t active_projections=0,peak_projections=0,projection_capacity=0;
    std::size_t active_result_records=0,peak_result_records=0,result_record_capacity=0;
    std::size_t waiting_result_routes=0,peak_waiting_result_routes=0;
    std::uint64_t dispatcher_passes=0,dispatcher_candidates=0;
    // Owner-finalized native observation/control coverage, also when no observer is registered.
    std::uint64_t streaming_issued=0,streaming_unavailable=0,streaming_no_delivery=0,streaming_refused=0,streaming_unobserved=0,streaming_controls=0;
};
struct DeliveryStamp {std::uint64_t graph_revision=0,epoch=0;};
using NodeStats=graph_core::frames::NodeStats;
struct MixerInputStats {domain::PortId port=0;std::size_t depth=0,capacity=0;std::uint64_t dropped_samples=0,underrun_samples=0;};
// Kernel measurements are captured by workers into prepared bounded storage,
// then delivered on the serialized owner after their output publications.
// Kernel CPU sums and end-to-availability wall time are distinct measurements.
struct NumericExecutionSample {
    domain::NodeId node=-1;
    signal_contracts::FrameStamp stamp;
    std::uint64_t self_nanoseconds=0,inclusive_nanoseconds=0;
    bool analysis_frame=false;
    std::uint64_t causal_ticket=0;
    signal_contracts::FrameStamp causal_frame;
};
// Cold serialized inspection. Identity is borrowed for the callback and can be
// used only to deduplicate physical allocations; never serialize its address.
// Covers explicit runtime buffers, not opaque kernel/backend allocations.
struct NumericBufferAllocation {
    domain::NodeId node=-1;
    domain::PortId port=0;
    std::string_view role;
    const void* storage_identity=nullptr;
    std::size_t bytes=0;
    bool owned=true;
};
using NumericBufferAllocationCallback=void (*)(void*,const NumericBufferAllocation&);
// Immutable plan inventory. Strings are borrowed during inspection. Origin is
// configured, dtype_converter, metadata_literal, or generated. A metadata
// literal names the declared output that preparation replaced with its value.
struct NumericPreparedStage {
    domain::NodeId node=-1;
    std::string_view kind;
    std::string_view origin="configured";
    std::optional<domain::PortIdentity> metadata_output={};
};
using NumericPreparedStageCallback=void (*)(void*,const NumericPreparedStage&);
struct OwnedHistoryIngressBudget {std::size_t payload_bytes,metadata_bytes;};
enum class StreamingNoteOnsetMode : std::uint8_t { Broadband, NoteLegacy, NoteLocalPeak };
struct StreamingNoteOnsetBinding {
    domain::NodeId analyzer_node=-1;
    StreamingNoteOnsetMode mode=StreamingNoteOnsetMode::Broadband;
};
struct NumericRuntimeProfile {
    domain::ProcessingAdmissionLimits admission;
    domain::ProcessingResourceProfile resources;
    dsp_kernels::KernelLimits kernels;
    dsp_kernels::KernelCapabilities capabilities;
    bool history_enabled=true;
    // Platform supplies a monotonic measurement clock. No OS/chrono in DSP.
    std::uint64_t (*monotonic_nanoseconds)(void*) noexcept=nullptr;
    void* measurement_clock=nullptr;
    std::size_t max_windows_per_ingress=1024,max_callback_deliveries_per_ingress=65536;
    // Musical interpretation is opt-in; generic numeric and signal operations are independent.
    bool music_enabled=false;
    const dsp_kernels::ResamplerBackendFactory* resampler_backend=nullptr;
    bool experimental_resampling_enabled=false;
    domain::PreparationValueProvider preparation_values;
    // Optional adapter/composition boundary. The profile, prepared graph and
    // contexts pin this immutable factory; no unowned provider callbacks.
    std::shared_ptr<const NumericOperationFactory> operation_factory;
    // Explicit opt-in Fourier backend; a node must name this provider's ID.
    // Empty backend_id retains the built-in transform and needs no provider.
    std::shared_ptr<const dsp_kernels::FourierBackendFactory> fourier_backend;
    // Null keeps the profile ceiling; a value reserves only this shared zero block.
    // Larger zero buffers are owned and charged during cold preparation.
    std::optional<std::size_t> shared_silence_bytes;
    // Additional named providers owned by explicit desktop compositions.
    std::vector<std::shared_ptr<const dsp_kernels::FourierBackendFactory>> additional_fourier_backends;
    void (*execution_sample)(void*,const NumericExecutionSample&) noexcept=nullptr;
    void* execution_sample_user=nullptr;
    domain::NodeId analysis_frame_node=-1;
    // Retained source-compatible hint; the prepared scheduler covers every node.
    domain::NodeId ready_task_node=-1;
    ReadyTaskExecutor* ready_task_executor=nullptr;
    std::size_t ready_task_slots=2;
    std::size_t ready_task_workers=1; // Maximum computing participants; owner/GUI are separate.
    std::size_t maximum_retired_generations=2;
    domain::NodeId ready_task_trace_fft_node=-1;
    std::size_t projection_slots=0;
    // Optional per-port floor for retaining provider-owned History. Declared
    // geometry and metadata may require more. Default uses the frame limits.
    std::optional<OwnedHistoryIngressBudget> owned_history_ingress_budget={};
    // Immutable continuation/result records per node. This is separate from
    // the two writable workspaces of an independent invocation binding.
    std::size_t result_slots_per_node=2;
    // Completion receipts for each Source, retained until all descendants
    // finish. An unset limit follows result_slots_per_node.
    std::optional<std::size_t> source_terminal_slots={};
    std::shared_ptr<const StreamingRhythmTimingPort> streaming_rhythm_timing;
    std::optional<StreamingPcmEnergyBinding> streaming_pcm_energy;
    std::optional<StreamingAlternateGridBinding> streaming_alternate_grid;
    std::optional<StreamingSelectedTempoBinding> streaming_selected_tempo;
    StreamingContextualAccentSink streaming_contextual_accent;
    // On the declared packed route, only the onset detector may use the Note48 suffix.
    std::optional<StreamingNoteOnsetBinding> streaming_note_onset;
    // The composition declares calibrated peak96 input on the fixed Native frontend.
    bool streaming_peak96_spectral_roles=false;
    // Platform owner provides CapturedLoopback submissions for physical system output.
    bool captured_loopback_phase=false;
    std::optional<StreamingPcmEnergyBinding> streaming_sample_pcm_energy;
    // Targets may admit only the scalar-only Analyzer graph form. Corrected
    // Replay requires the full diagnostic output contract.
    bool rhythm_diagnostic_outputs=true;
};
// Cold composition of the continuous controller onto an explicit, prepared
// graph recipe. The selected policy replaces the input route's policy.
// On refusal the runtime profile is unchanged. Normal graph admission follows.
StreamingPcmEnergySelection prepare_streaming_pcm_energy(NumericRuntimeProfile&,const domain::NumericProcessingGraph&,
    BeatPhaseUpdateRequest,StreamingPcmEnergyBinding) noexcept;
// Auto can run without a phase owner. An explicit editor request must be
// satisfied by the actual prepared binding for this analyzer.
bool supports_streaming_pcm_energy_request(const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&) noexcept;
// Resolves the declared RMS reference for a sample-relative capture profile.
domain::ProcessingDiagnostic prepare_capture_pcm_energy(NumericRuntimeProfile&,const domain::NumericProcessingGraph&);
struct NumericPortFrameView {
    std::string_view graph_id;
    domain::PortIdentity identity;
    domain::PortDirection direction=domain::PortDirection::Output;
    std::string_view kind;
    signal_contracts::DataContract contract;
    signal_contracts::DataFrameView frame;
    Status status=Status::ok;
    DeliveryStamp delivery;
    std::uint64_t causal_ticket=0;
    signal_contracts::FrameStamp causal_frame;
    graph_core::frames::PublicationToken publication;
    StreamingControlDisposition streaming_control=StreamingControlDisposition::None;
};
// Borrowed only during the callback. Async adapters acquire bounded owning rows
// before returning; full History retention is a separate snapshot operation.
enum class NumericHistoryEventKind {Row,Empty,Reset,Unavailable};
struct NumericHistoryRowView {
    NumericHistoryEventKind event=NumericHistoryEventKind::Row;
    NumericPortFrameView endpoint;
    signal_contracts::NumericContract history_contract;
    signal_contracts::NumericGatherOutput compact;
    std::uint64_t filled_count=0,capacity=0,accepted_row_ordinal=0;
    graph_core::frames::HistoryStorageRevision storage{};
};
using NumericPortFrameCallback=void (*)(void*,const NumericPortFrameView&);
using NumericHistoryCallback=void (*)(void*,const NumericHistoryRowView&);
enum class NumericTerminal {Succeeded,NoResult,Failed,Cancelled,Stale};
struct NumericTerminalEvent {
    std::uint64_t ticket=0;DeliveryStamp delivery;Status status=Status::ok;
    NumericTerminal terminal=NumericTerminal::Succeeded;
};
using NumericTerminalCallback=void (*)(void*,const NumericTerminalEvent&) noexcept;
// Concrete failed invocation observed before the ingress terminal aggregates its
// descendants. The causal frame is borrowed for the duration of the callback.
struct NumericNodeFailure {
    domain::NodeId node=-1;
    std::uint64_t ingress_ticket=0,causal_ticket=0;
    signal_contracts::FrameStamp causal_frame;
    Status status=Status::ok;
    graph_core::frames::PublicationToken publication;
};
using NumericNodeFailureCallback=void (*)(void*,const NumericNodeFailure&) noexcept;
// A concrete input route from one scheduler invocation to another. Retained
// state, ordering, synthesized inputs and other unobserved causes are omitted.
struct ReadyTaskRouteTrace {
    std::uint64_t producer_ticket=0,consumer_ticket=0,ingress_ticket=0,causal_ticket=0;
    domain::NodeId producer_node=-1,consumer_node=-1;
    domain::PortId producer_port=0,consumer_port=0;
};
using ReadyTaskRouteTraceCallback=void (*)(void*,const ReadyTaskRouteTrace&) noexcept;
// Ingress recorded by the owner after it has retained the packet and before
// it dispatches the source. The stamp contains no borrowed stream identifier.
struct NumericSourceAcceptance {
    domain::PortIdentity source;
    std::uint64_t ingress_ticket=0;
    DeliveryStamp delivery;
    signal_contracts::FrameStamp stamp;
};
using NumericSourceAcceptanceCallback=void (*)(void*,const NumericSourceAcceptance&) noexcept;
struct NumericRuntimeCallbacks {
    // Delivered on the serialized owner. Reentrant ingress/commit returns
    // would_block; cancellation is deferred until this delivery turn ends.
    NumericPortFrameCallback output=nullptr,sink_input=nullptr;
    NumericHistoryCallback history=nullptr;
    void* user=nullptr;
    NumericTerminalCallback terminal=nullptr;
};
class PreparedGraph;
class NumericPreparation;
class RuntimeContext final:public graph_core::RuntimeContext {
public:
    RuntimeContext();~RuntimeContext();
    // Cold copies require quiescence (no accepted pending tasks). Concurrent
    // read-side users use history()/read barriers or owning preparation leases.
    RuntimeContext(const RuntimeContext&);RuntimeContext& operator=(const RuntimeContext&);
    RuntimeContext(RuntimeContext&&) noexcept;RuntimeContext& operator=(RuntimeContext&&) noexcept;
    ReadyTaskQueue* ready_task_queue() noexcept;
    bool has_pending_tasks() const noexcept;
    bool has_ready_completions() const noexcept;
    void release_read_barriers() noexcept;
    SchedulerDiagnostics scheduler_diagnostics() const noexcept;
    std::uint64_t mutation_revision() const noexcept;
    std::uint64_t dropped_ready_task_packets() const noexcept;
    std::uint64_t failed_ready_task_commits() const noexcept;
    Status last_ready_task_commit_error() const noexcept;
    // Between serialized service turns only. Registration moves with this
    // context and is not copied to clones or newly prepared contexts.
    // Clear it before user expires.
    void set_numeric_failure_observer(NumericNodeFailureCallback,void* user=nullptr) noexcept;
    // Same registration lifetime as the failure observer. Register before
    // ingress. The callback runs on the owner, may follow Start and must not
    // reenter graph operations.
    void set_ready_task_route_observer(ReadyTaskRouteTraceCallback,void* user=nullptr) noexcept;
    // Same owner, nonreentrancy and lifetime rules as the route observer.
    // Rejected or unaccepted submissions do not emit an acceptance.
    void set_numeric_source_acceptance_observer(NumericSourceAcceptanceCallback,void* user=nullptr) noexcept;
    // A token identifies its ingress only during the publication callback.
    std::uint64_t numeric_publication_ingress(const graph_core::frames::PublicationToken&) const noexcept;
    std::uint64_t numeric_publication_invocation(const graph_core::frames::PublicationToken&) const noexcept;
    std::optional<StreamingPublicationReceipt> streaming_publication_receipt(const graph_core::frames::PublicationToken&) const noexcept;
    // Uses prepared delivery routes and resolves public output aliases.
    bool numeric_output_depends_on(domain::PortIdentity,domain::NodeId) const noexcept;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
    static std::unique_ptr<Impl> copy_quiescent(const RuntimeContext&);
    friend class PreparedGraph;friend class GraphExecutor;friend class NumericPreparation;
    friend struct detail::StreamingRhythmTestAccess;
};
class PreparedGraph final:public graph_core::PreparedPlan {
public:
    ~PreparedGraph();
    graph_core::MemoryRequirements memory_requirements() const noexcept override;
    const domain::NumericProcessingGraph* numeric_definition() const noexcept override;
    std::shared_ptr<const domain::NumericProcessingGraph> numeric_snapshot() const noexcept override;
    std::optional<domain::ProcessingGraphAdmission> numeric_admission() const noexcept override;
    static domain::NumericDeviceCapabilities numeric_capabilities(const NumericRuntimeProfile&) noexcept;
    // Cold editor admission for an already resolved numeric extension.
    // Checks its declared metadata policy without preparing or running DSP.
    static Status validate_numeric_extension(const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
    static graph_core::frames::Status validate_platform_numeric_extension(const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
    static Status prepare_numeric(const domain::NumericProcessingGraph&,const NumericRuntimeProfile&,
        std::shared_ptr<const PreparedGraph>&,std::unique_ptr<RuntimeContext>&,
        const PreparedGraph* previous=nullptr,const RuntimeContext* previous_context=nullptr);
    static Status prepare_resolved(const graph_core::ProcessingPreparationDefinition&,const NumericRuntimeProfile&,
        std::shared_ptr<const PreparedGraph>&,std::unique_ptr<RuntimeContext>&,
        const PreparedGraph* previous=nullptr,const RuntimeContext* previous_context=nullptr);
    Status process_numeric_ports(domain::NodeId,const signal_contracts::DataFrameView&,RuntimeContext&,
        DeliveryStamp,NumericRuntimeCallbacks={}) const noexcept;
    Status process_numeric_ports(domain::NodeId,domain::PortId,const signal_contracts::DataFrameView&,RuntimeContext&,DeliveryStamp,NumericRuntimeCallbacks={}) const noexcept;
    // External History requires the DATA row ordinal and an owner pinning its
    // pools/storage. Ordinal deltas declare append/batch updates, including full
    // ring laps. A changed producer/discontinuity declares snapshot replacement.
    // Borrowed History is rejected by process_numeric_ports before mutation.
    Status process_numeric_owned_ports(domain::NodeId,const signal_contracts::OwnedDataFrame&,RuntimeContext&,
        DeliveryStamp,NumericRuntimeCallbacks={},std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled_count={}) const noexcept;
    Status process_numeric_owned_ports(domain::NodeId,domain::PortId,const signal_contracts::OwnedDataFrame&,RuntimeContext&,
        DeliveryStamp,NumericRuntimeCallbacks={},std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled_count={}) const noexcept;
    Status process_clock(domain::NodeId,const signal_contracts::FrameStamp&,RuntimeContext&,DeliveryStamp,NumericRuntimeCallbacks={}) const noexcept;
    Status commit_ready_tasks(RuntimeContext&,DeliveryStamp,NumericRuntimeCallbacks={}) const noexcept;
    void cancel_ready_tasks(RuntimeContext&) const noexcept;
    // Local clock fallback: a known-clock numeric source emits typed silence;
    // unknown clocks or explicit axes remain unavailable. A vector without an
    // explicit/regular axis uses event.sample_count when has_sample_interval.
    // Local processing advances continuity, not the provider sequence/epoch
    // watermark. The next actual provider packet is validated independently.
    Status advance_unavailable_source(domain::NodeId,const signal_contracts::FrameStamp&,RuntimeContext&,DeliveryStamp,NumericRuntimeCallbacks={},domain::PortId=0) const noexcept;
    std::optional<signal_contracts::DataContract> port_contract(domain::NodeId,domain::PortDirection,std::uint16_t) const noexcept;
    // Serialized full snapshot: local History always exposes capacity rows, with
    // typed-zero older padding. Occupancy and accepted ordinal are separate.
    // A known-clock local History is an available empty snapshot immediately
    // after preparation/reset; padding coordinates are not observed row times.
    // An explicit unavailable producer marker remains unavailable.
    // One bounded endpoint read fence drains already Accepted influencing work.
    // would_block asks the owner to service completions and retry this endpoint.
    // A different endpoint cannot replace an active request. An expired alias
    // returns unavailable with its committed identity and no borrowed spans.
    // Borrowed payload/coordinates/mask remain pinned until release_read_barriers
    // or the next serialized runtime mutation. Copy before crossing that boundary.
    Status history(domain::NodeId,std::uint16_t,const RuntimeContext&,signal_contracts::DataFrameView&,std::uint64_t* filled_count=nullptr,std::uint64_t* ordinal=nullptr) const noexcept;
    std::vector<domain::NodeId> clear_ingress(domain::NodeId,RuntimeContext&) const;
    Status clear_ingress(domain::NodeId,RuntimeContext&,std::vector<domain::NodeId>&) const;
    Status reset_history(domain::NodeId,RuntimeContext&) const noexcept;
    bool marker_current(domain::NodeId,const signal_contracts::FrameStamp&,const RuntimeContext&) const noexcept;
    Status rebase_local_producers(RuntimeContext&,std::uint64_t previous_epoch,std::uint64_t next_epoch,std::uint64_t generation) const noexcept;
    std::vector<domain::NodeId> reset_nodes() const;
    std::optional<NodeStats> node_stats(domain::NodeId,const RuntimeContext&) const noexcept;
    std::optional<ExecutionCapability> node_execution_capability(domain::NodeId) const noexcept;
    // Enumerates executable stages, including inserted converters. Logical
    // aliases are resolved during preparation and do not have a stage here.
    void inspect_numeric_stages(NumericPreparedStageCallback,void*) const;
    NumericSubmission submit_numeric_ports(domain::NodeId,domain::PortId,const signal_contracts::DataFrameView&,
        RuntimeContext&,DeliveryStamp,NumericRuntimeCallbacks={},IngressDelivery=IngressDelivery::Retryable) const noexcept;
    // Serialized owner observation after refusal; does not reserve, service or
    // validate payload. Witness is assigned only for a TaskCredit observation.
    SourceRetryState source_retry_state(domain::NodeId,domain::PortId,const signal_contracts::FrameStamp&,
        const RuntimeContext&,SourceResultWitness* = nullptr) const noexcept;
    void inspect_numeric_buffers(const RuntimeContext&,NumericBufferAllocationCallback,void*) const;
    std::optional<MixerInputStats> mixer_input_stats(domain::NodeId,domain::PortId,const RuntimeContext&) const noexcept;
private:
    struct Impl;PreparedGraph();std::unique_ptr<Impl> impl_;
    void refresh_state(RuntimeContext&,const PreparedGraph&,const RuntimeContext&) const;
    Status process_numeric_impl(domain::NodeId,const signal_contracts::DataFrameView&,RuntimeContext&,DeliveryStamp,
        NumericRuntimeCallbacks,const signal_contracts::OwnedDataFrame*,std::optional<std::uint64_t>,std::shared_ptr<const void>,std::optional<std::uint64_t>,
        domain::PortId=0,bool=true,IngressDelivery=IngressDelivery::Retryable) const noexcept;
    enum class HistoryRead {Ordered,LatestCommitted,Pinned};
    Status history_impl(domain::NodeId,domain::PortId,const RuntimeContext&,signal_contracts::DataFrameView&,
        std::uint64_t*,std::uint64_t*,HistoryRead,graph_core::frames::HistoryStorageRevision* =nullptr) const noexcept;
    Status process_numeric_source(std::size_t,signal_contracts::DataFrameView&,RuntimeContext&,DeliveryStamp,
        NumericRuntimeCallbacks,const signal_contracts::OwnedDataFrame*,std::optional<std::uint64_t>,
        std::shared_ptr<const void>&,std::optional<std::uint64_t>,domain::PortId,bool,IngressDelivery) const noexcept;
    friend class GraphExecutor;friend class NumericPreparation;
    friend struct detail::StreamingRhythmTestAccess;
};
// One executor. All control and processing calls require serialized owner access.
// Adapters close ingress and drain terminal acknowledgements before destruction;
// queue abandonment only protects the lifetime of a worker already picked up.
class GraphExecutor final:public graph_core::NumericGraphPreparationPort,public graph_core::GraphRuntimePort,
    public graph_core::frames::Runtime {
public:
    explicit GraphExecutor(NumericRuntimeProfile);
    NumericSubmission submit_numeric_ports(domain::NodeId,domain::PortId,const signal_contracts::DataFrameView&,
        DeliveryStamp,NumericRuntimeCallbacks={},IngressDelivery=IngressDelivery::Retryable) noexcept;
    struct PreparationBase {
        std::shared_ptr<const PreparedGraph> plan;
        std::shared_ptr<RuntimeContext> context;
        PreparationBase()=default;
        PreparationBase(PreparationBase&&) noexcept=default;
        PreparationBase& operator=(PreparationBase&&) noexcept=default;
        explicit operator bool() const noexcept {return owner!=nullptr;}
        // Captured charge for retired contexts and any pending prepared candidate.
        [[nodiscard]] std::size_t retained_bytes() const noexcept {return retired_bytes;}
    private:
        const GraphExecutor* owner=nullptr;
        mutable std::weak_ptr<const PreparedGraph> prepared;
        mutable const graph_core::RuntimeContext* prepared_context=nullptr;
        const RuntimeContext* borrowed_context=nullptr;
        std::shared_ptr<const RuntimeContext> context_owner;
        std::uint64_t state_revision=0;
        std::size_t retired_bytes=0;
        mutable std::size_t external_retained_bytes=0;
        bool admission_blocked=false;
        friend class GraphExecutor;
    };
    class PreparedRefreshLease {
    public:
        PreparedRefreshLease()=default;
        PreparedRefreshLease(PreparedRefreshLease&&) noexcept=default;
        PreparedRefreshLease& operator=(PreparedRefreshLease&&) noexcept=default;
        explicit operator bool() const noexcept {return bool(plan_) && bool(context_);}
    private:
        PreparationBase base_;
        std::shared_ptr<const PreparedGraph> plan_;
        std::shared_ptr<RuntimeContext> context_;
        std::shared_ptr<const void> claim_;
        const GraphExecutor* owner_=nullptr;
        std::uint64_t generation_=0;
        bool finished_=false;
        friend class GraphExecutor;
    };
    PreparedRefreshLease pin_prepared_refresh(const graph_core::PreparedExecution&) const noexcept;
    Status refresh_prepared_detached(PreparedRefreshLease&) const noexcept;
    Status register_prepared_refresh(const PreparedRefreshLease&) noexcept;
    graph_core::frames::Status refresh_platform_prepared_detached(PreparedRefreshLease&) const noexcept;
    graph_core::frames::Status register_platform_prepared_refresh(const PreparedRefreshLease&) noexcept;
    void discard_prepared() noexcept override;
    // Snapshot/register require serialized owner access. Detached preparation
    // only reads its owning snapshot and may run outside the processing lock.
    PreparationBase snapshot_preparation_base() const;
    // A successful base is usable even before the first graph is applied.
    // On failure out is empty and the status identifies the admission refusal.
    Status snapshot_preparation_base(PreparationBase& out) const;
    // Exclusive cold-job lease: the adapter closes ingress and drains accepted
    // work first, then keeps this executor/context alive and unchanged until
    // the detached job acknowledges. No state cloning occurs on the owner.
    PreparationBase pin_preparation_base() const noexcept;
    // Read-only cold projection: keep this owning base and admission paused,
    // with all computing participants drained, until the owning copy finishes.
    // This path never mutates the live scheduler's read fence or diagnostics.
    graph_core::frames::Status pinned_history_frame(const PreparationBase&,domain::NodeId,domain::PortId,
        graph_core::frames::View&,std::uint64_t* filled=nullptr,std::uint64_t* ordinal=nullptr) const noexcept;
    // After a successful asynchronous history_frame, extend that read's strand
    // pins across an owning copy. Unrelated processing can continue. The owner
    // must acknowledge under serialization before mutation requiring quiescence
    // or destruction. The returned charge excludes the currently active graph.
    std::optional<std::size_t> detach_history_read() noexcept;
    void release_detached_history_read() noexcept;
    Status prepare_numeric_detached(const domain::NumericProcessingGraph&,const graph_core::NumericRuntimeLimits&,
        const PreparationBase&,graph_core::PreparedExecution&) const;
    Status prepare_resolved_detached(const graph_core::ProcessingPreparationDefinition&,const graph_core::NumericRuntimeLimits&,
        const PreparationBase&,graph_core::PreparedExecution&) const;
    Status register_prepared(const graph_core::PreparedExecution&,const PreparationBase&) noexcept;
    graph_core::frames::Status stage_platform_execution(const graph_core::ProcessingPreparationDefinition&,
        const graph_core::NumericRuntimeLimits&,const PreparationBase&,graph_core::PreparedExecution&) const;
    graph_core::frames::Status register_platform_execution(const graph_core::PreparedExecution&,const PreparationBase&) noexcept;
    graph_core::frames::Status apply_platform_execution(graph_core::PreparedExecution&&);
    graph_core::frames::Status shutdown_platform_execution();
    Status prepare_numeric(const domain::NumericProcessingGraph&,const graph_core::NumericRuntimeLimits&,graph_core::PreparedExecution&) override;
    Status prepare_resolved(const graph_core::ProcessingPreparationDefinition&,const graph_core::NumericRuntimeLimits&,
        graph_core::PreparedExecution&) override;
    Status apply(graph_core::PreparedExecution&&) override;
    Status shutdown() override;
    Status process_numeric_ports(domain::NodeId,const signal_contracts::DataFrameView&,DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    Status process_numeric_ports(domain::NodeId,domain::PortId,const signal_contracts::DataFrameView&,DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    Status process_numeric_owned_ports(domain::NodeId,const signal_contracts::OwnedDataFrame&,DeliveryStamp,NumericRuntimeCallbacks={},
        std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled_count={}) noexcept;
    Status process_numeric_owned_ports(domain::NodeId,domain::PortId,const signal_contracts::OwnedDataFrame&,DeliveryStamp,NumericRuntimeCallbacks={},
        std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled_count={}) noexcept;
    Status process_clock(domain::NodeId,const signal_contracts::FrameStamp&,DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    Status commit_ready_tasks(DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    void cancel_ready_tasks() noexcept;
    graph_core::frames::Status process_frame(domain::NodeId,domain::PortId,const graph_core::frames::View&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status defer_projection(const graph_core::frames::ProjectionRequest&) noexcept override;
    graph_core::frames::Submission submit_frame(domain::NodeId,domain::PortId,const graph_core::frames::View&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={},IngressDelivery=IngressDelivery::Retryable) noexcept override;
    // Query a previously blocked source head under the same serialization as
    // submit_frame. Does not reserve a slot or validate its payload.
    bool source_retry_ready(domain::NodeId,domain::PortId,const graph_core::frames::Stamp&) const noexcept;
    // Same observation, with the first failed readiness check when blocked.
    SourceRetryState source_retry_state(domain::NodeId,domain::PortId,const graph_core::frames::Stamp&) const noexcept;
    // Sample on the serialized owner only for a TaskCredit veto. Value-only;
    // worker phases are individual observations, not a simultaneous snapshot.
    SourceRetryState source_retry_state(domain::NodeId,domain::PortId,const graph_core::frames::Stamp&,
                                        SourceResultWitness*) const noexcept;
    // Observe a prepared node under the same owner serialization as submit_frame,
    // outside service. Missing graph or node returns no witness.
    std::optional<SourceResultWitness> result_witness(domain::NodeId) const noexcept;
    graph_core::frames::Status process_owned_frame(domain::NodeId,const graph_core::frames::OwnedFrame&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={},std::optional<std::uint64_t> history_ordinal={},
        std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled={}) noexcept override;
    graph_core::frames::Status process_owned_port_frame(domain::NodeId,domain::PortId,const graph_core::frames::OwnedFrame&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={},std::optional<std::uint64_t> history_ordinal={},
        std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled={}) noexcept override;
    graph_core::frames::Status process_frame_clock(domain::NodeId,const graph_core::frames::Stamp&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status advance_missing_frame(domain::NodeId,const graph_core::frames::Stamp&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status advance_missing_port_frame(domain::NodeId,domain::PortId,const graph_core::frames::Stamp&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status commit_frames(graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        std::uint64_t* filled=nullptr,std::uint64_t* ordinal=nullptr) const noexcept override;
    // Borrow the currently published History without waiting for accepted work
    // to reach this endpoint. Busy owners or another active read may refuse;
    // refusal installs no ingress fence. The regular read lease rules apply.
    graph_core::frames::Status latest_history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        std::uint64_t* filled=nullptr,std::uint64_t* ordinal=nullptr) const noexcept;
    graph_core::frames::Status history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        graph_core::frames::HistoryReadProgress&) const noexcept;
    graph_core::frames::Status latest_history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        graph_core::frames::HistoryReadProgress&) const noexcept;
    Status advance_unavailable_source(domain::NodeId,const signal_contracts::FrameStamp&,DeliveryStamp,NumericRuntimeCallbacks={},domain::PortId=0) noexcept;
    std::optional<NodeStats> node_stats(domain::NodeId) const noexcept;
    std::optional<MixerInputStats> mixer_input_stats(domain::NodeId,domain::PortId) const noexcept;
    bool running() const noexcept {return running_;}
    bool has_pending_tasks() const noexcept {return context_ && context_->has_pending_tasks();}
    bool has_ready_completions() const noexcept {return context_ && context_->has_ready_completions();}
    void release_read_barriers() noexcept {if(context_)context_->release_read_barriers();}
    SchedulerDiagnostics scheduler_diagnostics() const noexcept {return context_?context_->scheduler_diagnostics():SchedulerDiagnostics{};}
    const PreparedGraph* plan() const noexcept {return plan_.get();}
    const RuntimeContext* context() const noexcept {return context_.get();}
    RuntimeContext* context() noexcept {return context_.get();}
private:
    graph_core::frames::Status read_history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        std::uint64_t*,std::uint64_t*,PreparedGraph::HistoryRead,graph_core::frames::HistoryStorageRevision* =nullptr) const noexcept;
    bool retained_streams_fit(const PreparedGraph&,const RuntimeContext&) const noexcept;
    bool retained_streams_fit(const PreparedGraph&,const RuntimeContext&,const PreparedGraph&,const RuntimeContext&) const noexcept;
    void record_prepared(const std::shared_ptr<const PreparedGraph>&,const PreparationBase&,const graph_core::RuntimeContext*) noexcept;
    bool refresh_before_apply(const graph_core::PreparedExecution&) noexcept;
    void install_execution(graph_core::PreparedExecution&&) noexcept;
    bool refresh_target_matches(const graph_core::PreparedExecution&,const std::shared_ptr<const PreparedGraph>&) const noexcept;
    Status refresh_candidate_state(PreparedRefreshLease&) const;
    Status refresh_candidate_retained_state(PreparedRefreshLease&) const;
    void finish_refresh_state(PreparedRefreshLease&) const noexcept;
    Status bind_prepared_streaming(const std::shared_ptr<RuntimeContext>&,graph_core::MemoryRequirements) noexcept;
    NumericRuntimeProfile numeric_profile_;
    std::shared_ptr<const PreparedGraph> plan_;
    std::shared_ptr<RuntimeContext> context_;
    std::weak_ptr<const PreparedGraph> prepared_;
    const graph_core::RuntimeContext* prepared_context_=nullptr;
    const PreparedGraph* prepared_base_plan_=nullptr;
    bool running_=false;
    std::uint64_t prepared_state_revision_=0,prepared_generation_=0;
    std::size_t prepared_external_retained_=0;
    struct RetiredContext {std::weak_ptr<const RuntimeContext> context;graph_core::MemoryRequirements memory;const RuntimeContext* identity=nullptr;};
    mutable std::vector<RetiredContext> retired_;
    RetiredContext unregistered_;
    std::shared_ptr<const void> refresh_gate_=std::make_shared<unsigned char>(0);
    bool reserve_context(const std::shared_ptr<const RuntimeContext>&,graph_core::MemoryRequirements) const noexcept;
    Status retain_prepared_context(const std::shared_ptr<RuntimeContext>&,graph_core::MemoryRequirements) noexcept;
    Status clone_preparation_snapshot(PreparationBase&) const;
    PreparationBase capture_preparation_base() const noexcept;
    std::size_t retired_bytes() const noexcept;
    bool admit_cutover(const PreparedGraph&) const noexcept;
    bool admit_refresh(const PreparedGraph&) const noexcept;
    bool retire_context() noexcept;
};
} // namespace dataflow_runtime
