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

namespace dataflow_runtime {
using signal_contracts::Status;
struct DeliveryStamp {std::uint64_t graph_revision=0,epoch=0;};
using NodeStats=graph_core::frames::NodeStats;
struct MixerInputStats {domain::PortId port=0;std::size_t depth=0,capacity=0;std::uint64_t dropped_samples=0,underrun_samples=0;};
// Optional synchronous observer at the existing operation boundary. Inclusive
// times nest and must never be summed. The caller owns bounded sample storage.
struct NumericExecutionSample {
    domain::NodeId node=-1;
    signal_contracts::FrameStamp stamp;
    std::uint64_t self_nanoseconds=0,inclusive_nanoseconds=0;
    bool analysis_frame=false;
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
    // One explicitly chosen independent batch node. With no executor the
    // same graph processes and publishes synchronously.
    domain::NodeId ready_task_node=-1;
    ReadyTaskExecutor* ready_task_executor=nullptr;
    std::size_t ready_task_slots=2;
    std::size_t ready_task_workers=1; // Additional to the serialized graph owner.
    bool drop_packet_on_ready_task_overload=false;
    domain::NodeId ready_task_trace_fft_node=-1;
};
struct NumericPortFrameView {
    std::string_view graph_id;
    domain::PortIdentity identity;
    domain::PortDirection direction=domain::PortDirection::Output;
    std::string_view kind;
    signal_contracts::DataContract contract;
    signal_contracts::DataFrameView frame;
    Status status=Status::ok;
    DeliveryStamp delivery;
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
};
using NumericPortFrameCallback=void (*)(void*,const NumericPortFrameView&);
using NumericHistoryCallback=void (*)(void*,const NumericHistoryRowView&);
struct NumericRuntimeCallbacks {
    NumericPortFrameCallback output=nullptr,sink_input=nullptr;
    NumericHistoryCallback history=nullptr;
    void* user=nullptr;
};
class PreparedGraph;
class NumericPreparation;
class RuntimeContext final:public graph_core::RuntimeContext {
public:
    RuntimeContext();~RuntimeContext();
    RuntimeContext(const RuntimeContext&);RuntimeContext& operator=(const RuntimeContext&);
    RuntimeContext(RuntimeContext&&) noexcept;RuntimeContext& operator=(RuntimeContext&&) noexcept;
    ReadyTaskQueue* ready_task_queue() noexcept;
    std::uint64_t dropped_ready_task_packets() const noexcept;
    std::uint64_t failed_ready_task_commits() const noexcept;
    Status last_ready_task_commit_error() const noexcept;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
    friend class PreparedGraph;friend class GraphExecutor;friend class NumericPreparation;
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
    // Borrowed immutable ring, no payload copy.
    Status history(domain::NodeId,std::uint16_t,const RuntimeContext&,signal_contracts::DataFrameView&,std::uint64_t* filled_count=nullptr,std::uint64_t* ordinal=nullptr) const noexcept;
    std::vector<domain::NodeId> clear_ingress(domain::NodeId,RuntimeContext&) const;
    void reset_history(domain::NodeId,RuntimeContext&) const noexcept;
    bool marker_current(domain::NodeId,const signal_contracts::FrameStamp&,const RuntimeContext&) const noexcept;
    void rebase_local_producers(RuntimeContext&,std::uint64_t previous_epoch,std::uint64_t next_epoch,std::uint64_t generation) const noexcept;
    std::vector<domain::NodeId> reset_nodes() const;
    std::optional<NodeStats> node_stats(domain::NodeId,const RuntimeContext&) const noexcept;
    void inspect_numeric_buffers(const RuntimeContext&,NumericBufferAllocationCallback,void*) const;
    std::optional<MixerInputStats> mixer_input_stats(domain::NodeId,domain::PortId,const RuntimeContext&) const noexcept;
private:
    struct Impl;PreparedGraph();std::unique_ptr<Impl> impl_;
    void refresh_state(RuntimeContext&,const PreparedGraph&,const RuntimeContext&) const noexcept;
    Status process_numeric_impl(domain::NodeId,const signal_contracts::DataFrameView&,RuntimeContext&,DeliveryStamp,
        NumericRuntimeCallbacks,const signal_contracts::OwnedDataFrame*,std::optional<std::uint64_t>,std::shared_ptr<const void>,std::optional<std::uint64_t>,domain::PortId=0) const noexcept;
    Status process_numeric_source(std::size_t,signal_contracts::DataFrameView&,RuntimeContext&,DeliveryStamp,
        NumericRuntimeCallbacks,const signal_contracts::OwnedDataFrame*,std::optional<std::uint64_t>,
        std::shared_ptr<const void>&,std::optional<std::uint64_t>,domain::PortId) const noexcept;
    Status publish_ready_task(RuntimeContext&,std::size_t,DeliveryStamp,NumericRuntimeCallbacks) const noexcept;
    friend class GraphExecutor;friend class NumericPreparation;
};
// One executor. All control and processing calls require serialized owner access.
class GraphExecutor final:public graph_core::NumericGraphPreparationPort,public graph_core::GraphRuntimePort,
    public graph_core::frames::Runtime {
public:
    explicit GraphExecutor(NumericRuntimeProfile);
    struct PreparationBase {
        std::shared_ptr<const PreparedGraph> plan;
        std::unique_ptr<RuntimeContext> context;
    private:
        const GraphExecutor* owner=nullptr;
        mutable std::weak_ptr<const PreparedGraph> prepared;
        mutable const graph_core::RuntimeContext* prepared_context=nullptr;
        const RuntimeContext* borrowed_context=nullptr;
        friend class GraphExecutor;
    };
    // Snapshot/register require serialized owner access. Detached preparation
    // only reads its owning snapshot and may run outside the processing lock.
    PreparationBase snapshot_preparation_base() const;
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
    Status process_clock(domain::NodeId,const signal_contracts::FrameStamp&,DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    Status commit_ready_tasks(DeliveryStamp,NumericRuntimeCallbacks={}) noexcept;
    void cancel_ready_tasks() noexcept;
    graph_core::frames::Status process_frame(domain::NodeId,domain::PortId,const graph_core::frames::View&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status process_owned_frame(domain::NodeId,const graph_core::frames::OwnedFrame&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={},std::optional<std::uint64_t> history_ordinal={},
        std::shared_ptr<const void> retention_owner={},std::optional<std::uint64_t> history_filled={}) noexcept override;
    graph_core::frames::Status process_frame_clock(domain::NodeId,const graph_core::frames::Stamp&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status advance_missing_frame(domain::NodeId,const graph_core::frames::Stamp&,
        graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status commit_frames(graph_core::frames::Delivery,graph_core::frames::Callbacks={}) noexcept override;
    graph_core::frames::Status history_frame(domain::NodeId,domain::PortId,graph_core::frames::View&,
        std::uint64_t* filled=nullptr,std::uint64_t* ordinal=nullptr) const noexcept override;
    Status advance_unavailable_source(domain::NodeId,const signal_contracts::FrameStamp&,DeliveryStamp,NumericRuntimeCallbacks={},domain::PortId=0) noexcept;
    std::optional<NodeStats> node_stats(domain::NodeId) const noexcept;
    std::optional<MixerInputStats> mixer_input_stats(domain::NodeId,domain::PortId) const noexcept;
    bool running() const noexcept {return running_;}
    const PreparedGraph* plan() const noexcept {return plan_.get();}
    const RuntimeContext* context() const noexcept {return context_.get();}
    RuntimeContext* context() noexcept {return context_.get();}
private:
    bool retained_streams_fit(const PreparedGraph&,const RuntimeContext&) const noexcept;
    NumericRuntimeProfile numeric_profile_;
    std::shared_ptr<const PreparedGraph> plan_;
    std::unique_ptr<RuntimeContext> context_;
    std::weak_ptr<const PreparedGraph> prepared_;
    const graph_core::RuntimeContext* prepared_context_=nullptr;
    const PreparedGraph* prepared_base_plan_=nullptr;
    bool running_=false;
};
} // namespace dataflow_runtime
