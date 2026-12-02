#include "sdkconfig.h"
#include "host_hooks.h"
#include <embedded_support/synthetic_pipeline.h>
#include <graph_core/control_exchange.h>
#include <graph_core/frame_exchange.h>
#include <graph_core/frame_contract.h>
#include <embedded_support/session.h>
#include <esp_idf_adapter/byte_transport.h>
#include <esp_idf_adapter/nvs_persistence.h>
#include <nvs_flash.h>
#include <esp_timer.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <array>
#include <memory>
#include <new>
#include <atomic>
#include <mutex>
#include <numeric>
#include <utility>
#if defined(CONFIG_STREAMER_READY_WORKER) && CONFIG_STREAMER_READY_WORKER
#include "ready_worker.h"
#define BARELIEF_STREAMER_READY_WORKER 1
#endif
using graph_core::Status;
extern "C" bool __attribute__((weak)) streamer_host_setup() {
    return true;
}
extern "C" int __attribute__((weak)) streamer_host_acquire_socket() {
    return -1;
}
extern "C" void __attribute__((weak)) streamer_host_release_socket(int) {}
extern "C" graph_core::frames::Status __attribute__((weak)) streamer_host_read_pcm(graph_core::frames::View *) {
    return graph_core::frames::Status::would_block;
}
extern "C" void __attribute__((weak)) streamer_host_report_processing(std::uint64_t, std::uint64_t, std::uint64_t,
                                                                      std::uint64_t) {}
extern "C" void __attribute__((weak)) streamer_host_report_processing_errors(std::uint64_t, graph_core::frames::Status) {}
extern "C" void __attribute__((weak)) streamer_host_report_ready_tasks(std::uint64_t,std::uint64_t,
                                                                      graph_core::frames::Status) {}
extern "C" void __attribute__((weak)) streamer_host_report_node_stats(const graph_core::frames::NodeStats *,
                                                                      std::size_t) {}
extern "C" graph_core::ProcessingPersistencePort *__attribute__((weak)) streamer_host_persistence() {
    return nullptr;
}
extern "C" Status __attribute__((weak)) streamer_host_restore_processing(domain::NumericProcessingGraph *) {
    return Status::unavailable;
}
extern "C" std::size_t __attribute__((weak)) streamer_host_memory_budget() {
    return heap_caps_get_free_size(MALLOC_CAP_8BIT);
}
namespace {
namespace nd = graph_core::frame_exchange;
namespace nc = graph_core::control_exchange;
namespace frames = graph_core::frames;
constexpr const char *Tag = "numeric-stream";
constexpr std::size_t BlockSamples = 256, FrameBytes = 4096;
// The stock composition admits bounded graph metadata independently of DSP
// samples/state and of the smaller borrowed CONTROL decode arena.
constexpr std::size_t GraphMetadataBytes=32*1024;
// Acquisition and transport have separate RTOS stacks. Admission charges the
// full allocation and rejects kernels whose stack reservation exceeds it.
// CONTROL uses externally allocated staging rather than large stack arrays.
constexpr std::size_t AcquisitionStackBytes = 32 * 1024, TaskStackBytes = 16 * 1024;
#ifdef CONFIG_ESP_MAIN_TASK_STACK_SIZE
// Bootstrap constructs and validates graphs before the runtime tasks exist.
// Its nested CONTROL/DATA sizing calls exceed the IDF default main stack.
constexpr std::size_t MinimumMainStackBytes = 16 * 1024;
static_assert(CONFIG_ESP_MAIN_TASK_STACK_SIZE >= MinimumMainStackBytes,
              "CONFIG_ESP_MAIN_TASK_STACK_SIZE must be at least 16384 bytes for stock bootstrap");
#endif
#ifdef CONFIG_STREAMER_CONTROL_WIRE_KIB
constexpr std::size_t ControlWire = CONFIG_STREAMER_CONTROL_WIRE_KIB * 1024;
#else
constexpr std::size_t ControlWire = 8 * 1024;
#endif
#ifdef CONFIG_STREAMER_CONTROL_ARENA_KIB
constexpr std::size_t ControlArena = CONFIG_STREAMER_CONTROL_ARENA_KIB * 1024;
#else
constexpr std::size_t ControlArena = 16 * 1024;
#endif
constexpr std::size_t PacketBytes = 1024;
#ifdef CONFIG_STREAMER_SPECTRAL
constexpr bool Spectral = true;
#else
constexpr bool Spectral = false;
#endif
#ifdef CONFIG_STREAMER_FFT_SIZE
constexpr std::uint32_t FftSize = CONFIG_STREAMER_FFT_SIZE;
#else
constexpr std::uint32_t FftSize = std::min(2048, PORTABLE_DSP_MAX_FFT_SIZE);
#endif
#ifdef CONFIG_STREAMER_MEMORY_KIB
constexpr std::size_t MemoryBytes = CONFIG_STREAMER_MEMORY_KIB * 1024;
#else
constexpr std::size_t MemoryBytes = 320 * 1024;
#endif
constexpr const char *StreamId = Spectral ? "esp32-mel" : "esp32-raw";
embedded_support::Profile example_profile(std::size_t available_memory) {
    embedded_support::Profile p;
    p.spectral = Spectral;
    p.fft_size = FftSize;
    p.memory_bytes = std::min(MemoryBytes, available_memory);
    p.block_samples = BlockSamples;
    p.channels = 1;
#ifdef CONFIG_STREAMER_SAMPLE_RATE
    p.sample_rate = CONFIG_STREAMER_SAMPLE_RATE;
#endif
#if defined(CONFIG_STREAMER_ANALYSIS_RATE_NUMERATOR) && defined(CONFIG_STREAMER_ANALYSIS_RATE_DENOMINATOR)
    constexpr auto divisor =
        std::gcd(CONFIG_STREAMER_ANALYSIS_RATE_NUMERATOR, CONFIG_STREAMER_ANALYSIS_RATE_DENOMINATOR);
    p.execution_interval = {CONFIG_STREAMER_ANALYSIS_RATE_DENOMINATOR / divisor,
                            std::uint64_t(CONFIG_STREAMER_ANALYSIS_RATE_NUMERATOR / divisor)};
#else
    p.execution_interval = {1, 120};
#endif
    // prepare derives the codec/replay/cold-workspace reservations from their
    // actual compiled ABI before allocating them or opening NVS.
    p.control_bytes = 0;
    p.adapter_bytes = 40 * 1024;
    p.task_stack_bytes = AcquisitionStackBytes;
    p.packet_payload_capacity = PacketBytes;
#ifdef CONFIG_STREAMER_UART
    p.link = embedded_support::Link::uart_8n1;
    p.uart_baud = CONFIG_STREAMER_UART_BAUD;
#else
    p.link = embedded_support::Link::tcp;
    p.tcp_bytes_per_second = CONFIG_STREAMER_TCP_BUDGET;
#endif
    return p;
}
struct Clock final : graph_core::ControlClock {
    std::uint64_t now_ms() const noexcept override {
        return std::uint64_t(esp_timer_get_time() / 1000);
    }
};
// Cold codec staging and persistence never overlap. Primary decoded CONTROL
// views remain separate while the synchronous service performs ExplicitPersist.
struct AlignedWorkspaceDelete {
    void operator()(std::max_align_t* memory) const noexcept {
        ::operator delete(memory,std::align_val_t{alignof(std::max_align_t)});
    }
};
struct ColdWorkspace {
    std::unique_ptr<std::max_align_t,AlignedWorkspaceDelete> storage;
    std::size_t bytes = 0;
    bool leased = false;
    Status prepare(std::size_t requested) {
        storage.reset(static_cast<std::max_align_t*>(
            ::operator new(requested,std::align_val_t{alignof(std::max_align_t)},std::nothrow)));
        if (!storage)
            return Status::exhausted;
        bytes = requested;
        return Status::ok;
    }
    Status acquire(std::size_t requested, std::span<std::byte> &out) noexcept {
        out = {};
        if (leased)
            return Status::would_block;
        if (requested > bytes || !storage)
            return Status::exhausted;
        leased = true;
        out = {reinterpret_cast<std::byte *>(storage.get()), requested};
        return Status::ok;
    }
    void release() noexcept {
        leased = false;
    }
};
struct Buffers {
    std::array<std::uint8_t, FrameBytes> tx{}, scratch{};
    std::array<std::uint8_t, PacketBytes + 8> fragment{};
    alignas(8) std::array<std::byte, 2048> decoded{};
    alignas(8) std::array<std::byte, PacketBytes> handshake{}, handshake_scratch{};
    std::array<char, 256> text{};
    std::array<std::uint32_t, 2> channels{};
    std::array<frames::PlaneLayout, 2> planes{};
    nd::Arena arena() {
        return {decoded, text, channels, planes};
    }
    embedded_support::NumericSessionBuffers spans() {
        return {{}, {}, {}, tx, scratch, fragment, {}, arena()};
    }
};
// Acquisition owns its sample clock and bounded PCM storage independently of
// slow CONTROL, persistence and transport. Its owner is the sole executor task;
// the bounded queue carries immutable output to the transport consumer.
struct OutputQueue {
    static constexpr std::size_t Capacity = 2, Slots = Capacity + 1;
    static frames::Limits retention_limits(frames::Limits limits) noexcept {
        limits.max_payload_bytes=std::min(limits.max_payload_bytes,FrameBytes);
        limits.max_metadata_bytes=std::min(limits.max_metadata_bytes,std::size_t{1024});
        return limits;
    }
    explicit OutputQueue(frames::Limits limits) : pool(Slots,retention_limits(limits)) {}
    frames::Pool pool;
    std::array<frames::OwnedFrame, Slots> retained;
    std::array<graph_core::frames::Delivery, Slots> deliveries{};
    std::array<domain::NodeId, Slots> nodes{};
    std::array<domain::PortId, Slots> ports{};
    std::atomic_size_t read{0}, write{0};
    bool gap = false; // producer only
    std::atomic_uint64_t dropped{0};
    void push(graph_core::frames::View view, domain::NodeId node,
              domain::PortId port, graph_core::frames::Delivery delivery) noexcept {
        const auto cursor = write.load(std::memory_order_relaxed), next = (cursor + 1) % Slots;
        if (next == read.load(std::memory_order_acquire)) {
            gap = true;
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        view.stamp.discontinuity |= gap;
        if (pool.retain(view, retained[cursor]) != graph_core::frames::Status::ok) {
            gap = true;
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        nodes[cursor] = node;
        ports[cursor] = port;
        deliveries[cursor] = delivery;
        gap = false;
        write.store(next, std::memory_order_release);
    }
    bool pop(graph_core::frames::OwnedFrame &out, domain::NodeId &node, domain::PortId &port,
             graph_core::frames::Delivery &delivery) noexcept {
        const auto cursor = read.load(std::memory_order_relaxed);
        if (cursor == write.load(std::memory_order_acquire))
            return false;
        node = nodes[cursor];
        port = ports[cursor];
        delivery = deliveries[cursor];
        out = std::move(retained[cursor]);
        read.store((cursor + 1) % Slots, std::memory_order_release);
        return true;
    }
};
struct Device final : graph_core::NumericGraphPreparationPort {
    embedded_support::Profile profile;
    embedded_support::DeviceProfile effective;
    nd::Limits data_limits;
    explicit Device(std::size_t available_memory = streamer_host_memory_budget())
        : profile(example_profile(available_memory)), effective(embedded_support::device_profile(profile)),
          data_limits(embedded_support::frame_data_limits(effective)),output_queue(data_limits.frame) {}
    Clock clock;
    Buffers buffers;
    OutputQueue output_queue;
    std::atomic_uint64_t processed_frames{0}, processing_us{0}, maximum_processing_us{0};
    std::atomic_uint64_t processing_errors{0};
    std::atomic<frames::Status> last_processing_error{frames::Status::ok};
    std::atomic_uint64_t dropped_ready_pcm{0},failed_ready_commits{0};
    std::atomic<frames::Status> last_ready_commit_error{frames::Status::ok};
    std::uint64_t clock_samples = 0, clock_sequence = 0; // acquisition owner only
    bool clock_discontinuity=false;
#ifdef BARELIEF_STREAMER_READY_WORKER
    FreeRtosReadyWorker ready_worker;
#endif
    std::unique_ptr<dataflow_runtime::GraphExecutor> executor;
    std::mutex processing_mutex;
    std::unique_lock<std::mutex> pending_commit;
    bool admission_closed=false,retire_applied_output=false;
    std::atomic_uint64_t delivery_revision{0}, delivery_epoch{0}, selected_endpoint{UINT64_MAX};
    struct Runtime final : graph_core::GraphRuntimePort {
        Device &owner;
        explicit Runtime(Device &value) : owner(value) {}
        Status apply(graph_core::PreparedExecution &&prepared) override {
            auto lock = owner.pending_commit.owns_lock() ? std::move(owner.pending_commit)
                                                         : std::unique_lock<std::mutex>(owner.processing_mutex);
            owner.admission_closed=true;
            owner.drain_ready(lock);
            const auto status = owner.executor->apply(std::move(prepared));
            if (status == Status::ok) {
                owner.selected_endpoint.store(UINT64_MAX,std::memory_order_release);
                owner.retire_applied_output=true;
                owner.pending_commit = std::move(lock);
            } else owner.admission_closed=false;
            return status;
        }
        Status shutdown() override {
            std::unique_lock lock(owner.processing_mutex);
            owner.admission_closed=true;
            owner.executor->cancel_ready_tasks();
            owner.drain_ready(lock);
            const auto status=owner.executor->shutdown();
            owner.admission_closed=false;
            return status;
        }
    };
    std::unique_ptr<Runtime> delivery;
    std::unique_ptr<graph_core::GraphLifecycle> lifecycle;
    std::unique_ptr<graph_core::GraphLifecycleControlPort> runtime;
    graph_core::ProcessingCapabilities caps;
    std::array<graph_core::ControlSessionSlot, 1> slots_{};
    std::unique_ptr<graph_core::ProcessingControlService> service;
    static constexpr std::size_t PersistWire = ControlWire, PersistArena = ControlArena;
    struct PersistenceBuffers {
        std::array<std::uint8_t, PersistWire + embedded_support::ProcessingPersistence::record_header_bytes> first{},
            second{};
        std::array<std::uint8_t, PersistWire> scratch{};
        alignas(std::max_align_t) std::array<std::byte, PersistArena> arena{}, staging{};
        std::array<std::size_t, 2 * nc::device_limits().nodes> workspace{};
    };
    ColdWorkspace cold;
    nvs_handle_t nvs_handle = 0;
    std::unique_ptr<esp_idf_adapter::NvsProcessingStorage> storage;
    struct StockPersistence final : graph_core::ProcessingPersistencePort {
        Device &owner;
        explicit StockPersistence(Device &d) : owner(d) {}
        Status persist_applied(const graph_core::ProcessingDTO &dto, std::uint64_t) override {
            if (!dto.numeric)
                return Status::invalid_argument;
            return owner.with_persistence([&](auto &persistence) { return persistence.save(*dto.numeric); });
        }
    } persistence_port{*this};
    graph_core::SessionIdentity local;
    std::uint64_t request = 0;
    graph_core::ControlState state;
    nc::Capabilities advertised;
    std::unique_ptr<nc::Session> control;
    embedded_support::SyntheticPipeline source;
    struct Subscription {
        domain::OwnedProcessingContract contract;
        std::string graph,stream;
        embedded_support::NumericSessionBinding binding;
        std::unique_ptr<embedded_support::NumericSession> data;
        std::uint64_t generation=0;
    };
    std::unique_ptr<Subscription> active_subscription,pending_subscription;
    std::optional<nd::ClearSelection> clear_ack;
    std::uint64_t selection_generation=0,delivery_sequence=0;
    std::size_t graph_metadata_ceiling=SIZE_MAX;
    embedded_support::NumericSessionBinding binding;
    std::unique_ptr<embedded_support::NumericSession> data;
    bool retire = false, ack_pending = false, gap = true;
    bool clear_pending=false,selection_is_clear=false;
    nc::Limits control_limits() const noexcept {
        auto limits = embedded_support::numeric_control_limits(profile);
        limits.wire_bytes = ControlWire;
        limits.arena_bytes = ControlArena;
        limits.total_text_bytes = 4096;
        limits.records = 1024;
        limits.ports = 32;
        limits.parameters = 32;
        return limits;
    }
    nc::SessionConfig session_config() {
        nc::SessionConfig config;
        config.endpoint_authorized = true;
        config.device_identity = "numeric-esp32";
        config.client_identity = 2;
        config.application_capabilities = &caps;
        config.advertised_capabilities = &advertised;
        config.codec_limits = control_limits();
        config.runtime_preflights_reply_envelope = true;
        config.max_packet_bytes = PacketBytes;
        config.read_chunk_bytes = 512;
        config.peer_budget_bytes = std::max<std::size_t>(96 * 1024, 4 * ControlWire);
        config.acquire_staging = [](void *context, std::size_t bytes, std::span<std::byte> &output) noexcept {
            return frames::Status(static_cast<ColdWorkspace *>(context)->acquire(bytes, output));
        };
        config.release_staging = [](void *context) noexcept { static_cast<ColdWorkspace *>(context)->release(); };
        config.staging_context = &cold;
        return config;
    }
    void configure_runtime() {
        auto &r = effective.runtime;
#ifdef BARELIEF_STREAMER_READY_WORKER
        r.ready_task_executor=&ready_worker;
#endif
        r.admission.max_text_bytes = 64;
        r.admission.max_owned_metadata_bytes=std::min(r.admission.max_owned_metadata_bytes,graph_metadata_ceiling);
        r.monotonic_nanoseconds = [](void *) noexcept { return std::uint64_t(esp_timer_get_time()) * 1000; };
        r.admission.frame.max_payload_bytes = std::min<std::size_t>(
            r.admission.frame.max_payload_bytes, std::max<std::size_t>(FftSize, BlockSamples) * sizeof(float));
        const auto m = r.resources;
        advertised.maximum = {m.maximum.plan_bytes, m.maximum.payload_bytes, m.maximum.scratch_bytes,
                              m.maximum.stack_bytes, m.max_peak_bytes};
        caps.numeric = graph_core::NumericProcessingCapabilities{capabilities(), {r.admission, r.resources,{}}};
    }
    domain::NumericDeviceCapabilities capabilities() const noexcept {
        return {this, query_support, embedded_support::numeric_capabilities(effective).profile};
    }
    bool accepts_source(const domain::ResolvedProcessingNode &node) const noexcept {
        if (node.kind == "SampleClock") {
            const auto *clock = std::get_if<domain::SampleClockProcessingParameters>(node.parameters);
            return clock && clock->sample_rate == profile.sample_rate;
        }
        if (node.kind == "SignalGenerator") {
            if (node.outputs.size() != 1)
                return false;
            const auto contract = frames::describe(node.outputs.front().contract);
            const auto *numeric = std::get_if<frames::NumericContract>(&contract);
            return numeric && numeric->clock.sample_rate == profile.sample_rate &&
                   numeric->shape.extents[0].minimum <= BlockSamples &&
                   numeric->shape.extents[0].maximum >= BlockSamples;
        }
        return node.role != domain::NodeRole::Source ||
               (node.kind == "AudioSource" && node.id == 0 && node.outputs.size() == 1 &&
                frames::same_contract(frames::describe(node.outputs.front().contract), source.input_frame_contract()));
    }
    static domain::ProcessingSupport query_support(const void *context, const domain::ResolvedProcessingNode &node,
                                                   const domain::ProcessingResourceProfile &resources) noexcept {
        const auto &owner = *static_cast<const Device *>(context);
        if (node.kind == "NetworkInput" || !owner.accepts_source(node))
            return {};
        const auto actual = embedded_support::numeric_capabilities(owner.effective);
        auto support = actual.query(actual.context, node, resources);
        // The stock task owns its entire allocated stack, even when a
        // particular graph's reference dispatch estimate is smaller.
        if (support.supported)
            support.resources.stack_bytes = std::max(support.resources.stack_bytes, owner.profile.task_stack_bytes);
        return support;
    }
    bool discard_data = false;
    void fence() noexcept {
        selected_endpoint.store(UINT64_MAX, std::memory_order_release);
        if(data)delivery_sequence=data->last_delivery_sequence();
        if (data)
            data->stop();
        data.reset();
        active_subscription.reset();
        pending_subscription.reset();
        clear_ack.reset();clear_pending=selection_is_clear=false;
        ack_pending = false;
        discard_data = true;
        gap = true;
    }
    ~Device() {
        if(pending_commit.owns_lock())pending_commit.unlock();
        if(delivery)delivery->shutdown();
        service.reset();
        storage.reset();
        if (nvs_handle)
            nvs_close(nvs_handle);
    }
    template <class Operation> Status with_persistence(Operation &&operation) {
        std::span<std::byte> workspace;
        const auto acquired = cold.acquire(sizeof(PersistenceBuffers), workspace);
        if (acquired != Status::ok)
            return acquired;
        struct Release {
            ColdWorkspace &owner;
            ~Release() {
                owner.release();
            }
        } release{cold};
        auto *buffers = new (workspace.data()) PersistenceBuffers{};
        auto limits = control_limits();
        limits.wire_bytes = PersistWire;
        limits.arena_bytes = PersistArena;
        embedded_support::ProcessingPersistence persistence(
            *storage,
            {buffers->first, buffers->second, buffers->scratch, buffers->arena, buffers->staging, buffers->workspace},
            limits, effective.runtime.admission, capabilities());
        return operation(persistence);
    }
    void publish_state(const graph_core::ControlState &projected) {
        state = projected;
        delivery_revision.store(state.graph_revision, std::memory_order_relaxed);
        delivery_epoch.store(state.epoch, std::memory_order_relaxed);
        if (pending_commit.owns_lock()) {
            admission_closed=false;
            pending_commit.unlock();
        }
        if(std::exchange(retire_applied_output,false))fence();
    }
    void publish_state(const graph_core::ProcessingReply &reply) {
        publish_state(reply.state);
    }
    graph_core::ProcessingReply submit(const graph_core::ProcessingCommand &command) {
        // The stock adapter has one wire session. Bootstrap/maintenance borrow
        // its slot only while idle; prepared local ownership spans Prepare/Apply.
        if (!local.session) {
            const auto opened = service->open_session(1);
            if (!opened) {
                graph_core::ProcessingReply busy;
                busy.state = state;
                busy.error = opened.error;
                busy.status = Status::would_block;
                return busy;
            }
            local = opened.identity;
            request = 0;
        }
        auto reply = service->submit(local, {++request, state.revision}, command);
        publish_state(reply);
        if (!reply.state.own_prepared_token) {
            service->close_session(local);
            local = {};
        }
        return reply;
    }
    Status snapshot_base(dataflow_runtime::GraphExecutor::PreparationBase& base) {
        std::lock_guard lock(processing_mutex);
        return executor->snapshot_preparation_base(base);
    }
    Status register_candidate(const graph_core::PreparedExecution &prepared,
                              const dataflow_runtime::GraphExecutor::PreparationBase &base) {
        std::lock_guard lock(processing_mutex);
        return executor->register_prepared(prepared, base);
    }
    Status prepare_numeric(const domain::NumericProcessingGraph &graph, const graph_core::NumericRuntimeLimits &limits,
                           graph_core::PreparedExecution &prepared) override {
        graph_core::ProcessingPreparationDefinition definition;
        const auto result=graph_core::resolve_processing_graph(graph,limits,definition);
        return result?prepare_resolved(definition,limits,prepared):result.status;
    }
    Status prepare_resolved(const graph_core::ProcessingPreparationDefinition& definition,
                            const graph_core::NumericRuntimeLimits& limits,graph_core::PreparedExecution& prepared) override {
        const auto admission = admit_candidate_link(definition.configured());
        if (admission != Status::ok)
            return admission;
        dataflow_runtime::GraphExecutor::PreparationBase base;
        if(const auto snapshot=snapshot_base(base);snapshot!=Status::ok)return snapshot;
        const auto status = executor->prepare_resolved_detached(definition, limits, base, prepared);
        if (status != Status::ok)
            return status;
        return register_candidate(prepared, base);
    }
    Status admit_candidate_link(const domain::NumericProcessingGraph &graph) const {
        const auto packet_capacity = control && control->state() == nc::SessionState::Ready
                                         ? control->packet_payload_capacity()
                                         : profile.packet_payload_capacity;
        const auto admitted = embedded_support::graph_link_admission(profile, graph, packet_capacity);
        if (admitted.status != Status::ok)
            return admitted.status;
        if (!nc::reply_envelope_fits(graph, control_limits(), advertised))
            return Status::exhausted;
        return Status::ok;
    }
    Status prepare() {
        if (embedded_support::admit(profile, std::char_traits<char>::length(StreamId)).status != Status::ok)
            return Status::exhausted;
        configure_runtime();
        auto config = session_config();
        std::size_t cold_bytes = 0;
        const auto runtime_status = prepare_runtime(config, cold_bytes);
        if (runtime_status != Status::ok)
            return runtime_status;
        domain::NumericProcessingGraph restored;
        Status restore_status = Status::unavailable;
        auto *host_persistence = streamer_host_persistence();
        const auto activation = restore_and_activate(restored, restore_status, host_persistence);
        if (activation != Status::ok)
            return activation;
        return configure_control(config);
    }
    Status prepare_runtime(nc::SessionConfig &config, std::size_t &cold_bytes) {
        const auto budget = prepare_control_budget(config, cold_bytes);
        if (budget != Status::ok)
            return budget;
        const auto runtime_status = create_runtime(cold_bytes);
        if (runtime_status != Status::ok)
            return runtime_status;
        return Status::ok;
    }
    Status restore_and_activate(domain::NumericProcessingGraph &restored, Status &restore_status,
                                decltype(streamer_host_persistence()) host_persistence) {
        const auto restore = restore_graph(restored, restore_status, host_persistence);
        if (restore != Status::ok)
            return restore;
        const auto activation = activate_graph(restored, restore_status, host_persistence);
        if (activation != Status::ok)
            return activation;
        return Status::ok;
    }
    Status configure_control(nc::SessionConfig &config) {
        config.codec_limits = control_limits();
        control = std::make_unique<nc::Session>(config, clock, service.get());
        control->set_command_commit_handler(
            [](const graph_core::ProcessingReply &reply, void *c) { static_cast<Device *>(c)->publish_state(reply); },
            this);
        control->set_packet_handler([](graph_core::PacketView p, void *c) { static_cast<Device *>(c)->packet(p); },
                                    this);
        retire = false;
        discard_data = false;
        return control->state() == nc::SessionState::Failed ? Status::exhausted : Status::ok;
    }
    std::optional<std::size_t> reserve_control_snapshots(std::size_t metadata_limit=SIZE_MAX) {
        caps.control.max_sessions = slots_.size();
        caps.control.max_field_string_bytes = 64;
        caps.control.max_graph_identity_bytes = 64;
        auto& metadata=caps.numeric->runtime.admission.max_owned_metadata_bytes;
        metadata=std::min(metadata,metadata_limit);
        const auto snapshot_bytes = graph_core::control_snapshot_bytes(caps);
        if (!snapshot_bytes)
            return {};
        caps.control.max_replay_bytes_per_session = *snapshot_bytes;
        caps.control.max_replay_bytes_total = slots_.size() * *snapshot_bytes;
        caps.control.max_control_scratch_bytes = *snapshot_bytes;
        return snapshot_bytes;
    }
    std::size_t subscription_storage_bytes() const noexcept {
        // Active and prepared sessions share DATA buffers and immutable contract
        // owners. Their objects and copied graph/stream identities are distinct.
        const auto identities=caps.control.max_graph_identity_bytes+data_limits.identity_bytes+2;
        return 2*(sizeof(Subscription)+sizeof(embedded_support::NumericSession)+identities);
    }
    void charge_control_storage(std::size_t persistent_bytes,std::size_t cold_bytes,std::size_t snapshot_bytes) {
        // DTO replay slots include their own objects. DATA tx/scratch are exactly
        // the two max_frame_bytes owners already charged by Profile::admit.
        profile.adapter_bytes = sizeof(Device) - sizeof(slots_) - 2 * FrameBytes +
                                BlockSamples * profile.channels * sizeof(float) + 8 * 1024 + 4096 + TaskStackBytes +
                                2 * sizeof(StaticTask_t) + subscription_storage_bytes() + output_queue.pool.reserved_bytes();
        profile.control_bytes = persistent_bytes + cold_bytes + (slots_.size() + 1) * snapshot_bytes +
                                sizeof(graph_core::ProcessingControlService) + sizeof(graph_core::GraphLifecycle) +
                                sizeof(graph_core::GraphLifecycleControlPort) +
                                sizeof(dataflow_runtime::GraphExecutor) + sizeof(Runtime) +
                                sizeof(esp_idf_adapter::NvsProcessingStorage) + 4096;
        effective = embedded_support::device_profile(profile);
        data_limits = embedded_support::frame_data_limits(effective);
    }
    static bool detached_replacement_peak(const dataflow_runtime::PreparedGraph& plan,std::size_t& bytes) {
        const auto admission=plan.numeric_admission();
        if(!admission)return false;
        const auto memory=plan.memory_requirements();
        if(memory.state_bytes>SIZE_MAX-memory.buffer_bytes)return false;
        const auto owned=memory.state_bytes+memory.buffer_bytes;
        if(owned>SIZE_MAX-memory.scratch_bytes)return false;
        const auto retained=owned+memory.scratch_bytes;
        if(retained>(SIZE_MAX-admission->peak_bytes)/2)return false;
        // Both the live context and its detached snapshot remain owned while
        // the candidate is prepared. Keep both conservative old-plan charges.
        bytes=admission->peak_bytes+2*retained;
        return true;
    }
    struct StockGraphBudget {
        std::size_t initial_peak=0,detached_peak=0,metadata_bytes=0;
    };
    static bool account_stock_task_stack(const dataflow_runtime::PreparedGraph& plan,StockGraphBudget& budget,std::size_t task_stack_bytes) {
        const auto admission=plan.numeric_admission();
        if(!admission)return false;
        const auto stack=admission->resources.stack_bytes;
        const auto extra=task_stack_bytes>stack?task_stack_bytes-stack:0;
        if(budget.initial_peak>SIZE_MAX-extra || budget.detached_peak>SIZE_MAX-extra)return false;
        budget.initial_peak+=extra;
        budget.detached_peak+=extra;
        return true;
    }
    bool stock_graph_budget(StockGraphBudget& budget) {
        auto graph=embedded_support::default_processing_graph(profile,StreamId);
        graph.graph_id.assign(caps.control.max_graph_identity_bytes,'g');
        if(domain::processing_graph_owned_bytes(graph,effective.runtime.admission,budget.metadata_bytes)!=Status::ok)return false;
        std::shared_ptr<const dataflow_runtime::PreparedGraph> plan;
        std::unique_ptr<dataflow_runtime::RuntimeContext> context;
        const auto status=dataflow_runtime::PreparedGraph::prepare_numeric(graph,effective.runtime,plan,context);
        if(status!=Status::ok || !plan)return false;
        const auto admission=plan->numeric_admission();
        if(!admission || !detached_replacement_peak(*plan,budget.detached_peak))return false;
        budget.initial_peak=admission->peak_bytes;
        return account_stock_task_stack(*plan,budget,profile.task_stack_bytes);
    }

    bool stock_replacement_peak(std::size_t& bytes) {
        StockGraphBudget budget;
        if(!stock_graph_budget(budget))return false;
        bytes=budget.detached_peak;
        return true;
    }

    bool reserve_graph_metadata() {
        const auto remaining_bytes=effective.runtime.admission.max_owned_metadata_bytes;
        configure_runtime();
        StockGraphBudget budget;
        if(!stock_graph_budget(budget))return false;
        constexpr auto metadata_owners=2*(std::tuple_size_v<decltype(slots_)>+1);
        if(budget.metadata_bytes>remaining_bytes/metadata_owners)return false;
        const auto execution_bytes=remaining_bytes-metadata_owners*budget.metadata_bytes;
        const auto floor=budget.detached_peak<=execution_bytes?budget.detached_peak:budget.initial_peak;
        if(floor>execution_bytes)return false;
        // Keep admitted stock DTOs in every request/reply snapshot. Prefer a
        // detached replacement reserve; viable initial graphs may use less.
        graph_metadata_ceiling=std::min(GraphMetadataBytes,(remaining_bytes-floor)/metadata_owners);
        return graph_metadata_ceiling>=budget.metadata_bytes;
    }
    Status reserve_graph_and_control(std::size_t persistent_bytes,std::size_t cold_bytes,std::size_t fixed_snapshot_bytes) {
        charge_control_storage(persistent_bytes,cold_bytes,fixed_snapshot_bytes);
        if(!reserve_graph_metadata())return Status::exhausted;
        configure_runtime();
        const auto snapshot_bytes=reserve_control_snapshots();
        if(!snapshot_bytes)return Status::exhausted;
        charge_control_storage(persistent_bytes,cold_bytes,*snapshot_bytes);
        if(embedded_support::admit(profile,std::char_traits<char>::length(StreamId)).status!=Status::ok)return Status::exhausted;
        configure_runtime();return Status::ok;
    }
    Status prepare_control_budget(nc::SessionConfig &config, std::size_t &cold_bytes) {
        const auto snapshot_bytes=reserve_control_snapshots(0);
        if(!snapshot_bytes)return Status::exhausted;
        config = session_config();
        const auto session_bytes = nc::Session::storage_requirements(config);
        if (!session_bytes)
            return Status::exhausted;
        config.storage_budget_bytes = session_bytes->persistent_bytes;
        cold_bytes = std::max(sizeof(PersistenceBuffers), session_bytes->external_staging_bytes);
        return reserve_graph_and_control(session_bytes->persistent_bytes,cold_bytes,*snapshot_bytes);
    }
    Status create_runtime(std::size_t cold_bytes) {
        auto &r = effective.runtime;
        executor = std::make_unique<dataflow_runtime::GraphExecutor>(r);
        delivery = std::make_unique<Runtime>(*this);
        const graph_core::NumericRuntimeLimits limits{r.admission, r.resources,{}};
        const auto query = capabilities();
        lifecycle = std::make_unique<graph_core::GraphLifecycle>(*this, *delivery, query, limits);
        runtime = std::make_unique<graph_core::GraphLifecycleControlPort>(*lifecycle);
        caps.numeric = graph_core::NumericProcessingCapabilities{query, limits};
        if (cold.prepare(cold_bytes) != Status::ok)
            return Status::exhausted;
        if (source.prepare_source(profile, StreamId) != Status::ok)
            return Status::exhausted;
        return Status::ok;
    }
    Status restore_graph(domain::NumericProcessingGraph &restored, Status &restore_status,
                         graph_core::ProcessingPersistencePort *&host_persistence) {
        if (!host_persistence) {
            // Entrypoint owns NVS lifecycle. Never erase or repair a partition.
            if (nvs_flash_init() != ESP_OK || nvs_open("numeric", NVS_READWRITE, &nvs_handle) != ESP_OK)
                return Status::disconnected;
            storage = std::make_unique<esp_idf_adapter::NvsProcessingStorage>(
                nvs_handle, PersistWire + embedded_support::ProcessingPersistence::record_header_bytes);
            host_persistence = &persistence_port;
            restore_status = with_persistence([&](auto &persistence) { return persistence.restore(restored); });
        } else
            restore_status = streamer_host_restore_processing(&restored);
        if (restore_status != Status::ok && restore_status != Status::unavailable)
            return restore_status;
        return Status::ok;
    }
    Status activate_graph(domain::NumericProcessingGraph &restored, Status restore_status,
                          graph_core::ProcessingPersistencePort *host_persistence) {
        caps.explicit_persist = true;
        service = std::make_unique<graph_core::ProcessingControlService>(*runtime, clock, caps, slots_,
                                                                          clock.now_ms() + 1, host_persistence);
        submit(graph_core::GetState{});
        graph_core::ProcessingDTO dto;
        dto.numeric = restore_status == Status::ok ? std::move(restored)
                                                   : embedded_support::default_processing_graph(profile, StreamId);
        auto reply = submit(graph_core::PrepareProcessing{&dto});
        if (!reply.accepted)
            return reply.status;
        reply = submit(graph_core::ApplyProcessing{reply.prepared_token, dto.numeric->graph_id});
        if (!reply.accepted)
            return reply.status;
        // No speculative Cartesian inventory. Prepare queries actual combinations.
        return Status::ok;
    }
    bool valid_subscription_message(const nd::Message& selected,const graph_core::SessionIdentity& identity) const {
        return !(selected.kind != nd::Kind::Unavailable || selected.frame.stamp.available || !selected.delivery.request ||
            selected.delivery.request > UINT32_MAX || selected.delivery.nonce != control->nonce() ||
            selected.delivery.session != identity.session || selected.delivery.delivery_epoch != identity.epoch ||
            selected.delivery.revision != state.graph_revision || selected.delivery.delivery_sequence != 1 ||
            !selected.delivery.delivery_generation || selected.frame.stamp.generation ||
            selected.delivery.delivery_generation<selection_generation ||
            !state.applied_numeric || selected.endpoint.graph != state.applied_numeric->graph_id ||
            selected.endpoint.direction != nd::Direction::Input);
    }
    void packet(graph_core::PacketView packet) {
        if(packet.id==nd::ClearSelectionId){request_clear_selection(packet.payload);return;}
        if (packet.id != nd::SubscribeId || packet.payload.size() > FrameBytes || ack_pending || discard_data || pending_subscription || clear_ack)
            return;
        nd::Message selected;
        if (!nd::decode(std::as_bytes(packet.payload), selected, buffers.arena(), data_limits))
            return;
        const auto identity = control->identity();
        if(!valid_subscription_message(selected,identity))return;
        if (embedded_support::graph_link_admission(profile, *state.applied_numeric, control->packet_payload_capacity())
                .status != Status::ok)
            return;
        select_subscription_output(selected,identity);
    }
    bool current_clear_selection(const nd::ClearSelection& request) const {
        const auto identity=control->identity();
        return request.nonce==control->nonce() && request.session==identity.session && request.epoch==identity.epoch &&
            request.revision==state.graph_revision;
    }
    bool accepts_clear_generation(std::uint64_t generation) const {
        if(generation<selection_generation)return false;
        if(clear_ack && generation<clear_ack->generation)return false;
        if(pending_subscription && generation<=pending_subscription->generation)return false;
        return generation!=selection_generation || selection_is_clear;
    }
    void request_clear_selection(std::span<const std::uint8_t> bytes) {
        const auto request=nd::decode_clear_selection(bytes);
        if(discard_data || !request || !current_clear_selection(*request) || !accepts_clear_generation(request->generation))return;
        clear_ack=request;
        if(request->generation==selection_generation)return;
        const std::lock_guard lock(processing_mutex);
        selected_endpoint.store(UINT64_MAX,std::memory_order_release);
        pending_subscription.reset();ack_pending=false;clear_pending=true;
    }
    bool select_node_subscription(const domain::ConfiguredProcessingNode& node,const nd::Message& selected,const graph_core::SessionIdentity& identity) {
        for(const auto& port:node.inputs) {
            if(port.id!=selected.endpoint.port || !frames::same_contract(frames::describe(port.contract),selected.contract))continue;
            install_subscription(selected,identity,node,port);return true;
        }
        return false;
    }
    void select_subscription_output(const nd::Message& selected,const graph_core::SessionIdentity& identity) {
        for(const auto& node:state.applied_numeric->nodes)
            if(node.id==selected.endpoint.node && node.kind=="NetworkOutput")
                if(select_node_subscription(node,selected,identity))return;
    }
    bool begin_output_session(Subscription& next) {
        next.data = std::make_unique<embedded_support::NumericSession>(
            embedded_support::Role::publisher, next.binding, buffers.spans(), data_limits,
            [](void *c, std::uint8_t id, std::span<const std::uint8_t> bytes) {
                return Status(static_cast<Device *>(c)->control->send_packet(id, bytes));
            },
            this, control->packet_payload_capacity());
        // begin validates metadata and resets only the candidate's cursors. It
        // does not overwrite the shared encoded frame still owned by old DATA.
        return next.data->begin()==Status::ok;
    }
    void install_subscription(const nd::Message& selected,const graph_core::SessionIdentity& identity,const domain::ConfiguredProcessingNode& node,const domain::ProcessingPort& port) {
        if(selected.delivery.delivery_generation==selection_generation) {
            if(same_subscription(selected))ack_pending=true;
            return;
        }
        auto next=std::make_unique<Subscription>();
        next->contract=port.contract;next->graph=state.applied_numeric->graph_id;
        next->stream=std::string(selected.frame.stamp.stream_id);next->generation=selected.delivery.delivery_generation;
        next->binding = {{{std::uint32_t(selected.delivery.request), 1},
                    {next->graph, node.id, nd::Direction::Input, port.id},
                    next->stream,
                    frames::describe(next->contract),
                    {},
                    selected.values},
                   {nd::PayloadVersion, unsigned(nd::Feature::Numeric)},
                   control->nonce(),
                   identity.session,
                   state.graph_revision,
                   identity.epoch,data?data->last_delivery_sequence():delivery_sequence};
        if(!begin_output_session(*next))return;
        std::lock_guard lock(processing_mutex);
        selected_endpoint.store(UINT64_MAX,std::memory_order_release);
        pending_subscription=std::move(next);
    }
    bool same_subscription(const nd::Message& selected) const {
        const auto& old=binding.binding;
        return data && old.reference.binding==selected.delivery.request &&
            old.endpoint.graph==selected.endpoint.graph && old.endpoint.node==selected.endpoint.node &&
            old.endpoint.direction==selected.endpoint.direction && old.endpoint.port==selected.endpoint.port &&
            old.stream==selected.frame.stamp.stream_id && old.values==selected.values &&
            frames::same_contract(old.contract,selected.contract);
    }
    void discard_queued_outputs() {
        frames::OwnedFrame frame;domain::NodeId node;domain::PortId port;
        graph_core::frames::Delivery delivery;
        while(output_queue.pop(frame,node,port,delivery)){}
    }
    void advance_subscription() {
        if(data) {
            const auto status=data->drain_packets();
            if(status!=Status::ok && status!=Status::would_block){fence();retire=true;return;}
        }
        if(clear_pending)complete_clear_selection();
        else if(pending_subscription && (!data || !data->pending_bytes()))complete_subscription();
    }
    void complete_subscription() {
        discard_queued_outputs();
        data=std::move(pending_subscription->data);
        active_subscription=std::move(pending_subscription);
        binding=active_subscription->binding;selection_generation=active_subscription->generation;
        selection_is_clear=false;
        const auto& endpoint=binding.binding.endpoint;
        selected_endpoint.store((std::uint64_t(std::uint32_t(endpoint.node))<<16)|endpoint.port,std::memory_order_release);
        ack_pending = true;
        gap = true;
    }
    void complete_clear_selection() {
        if(data && data->pending_bytes())return;
        discard_queued_outputs();
        if(data){delivery_sequence=data->last_delivery_sequence();data->stop();}
        data.reset();active_subscription.reset();binding={};
        selection_generation=clear_ack->generation;
        clear_pending=false;selection_is_clear=true;gap=true;
    }
    nd::Message acknowledgement_message() const {
        nd::Message ack;
        ack.kind = nd::Kind::Unavailable;
        ack.endpoint = binding.binding.endpoint;
        ack.contract = binding.binding.contract;
        ack.frame.stamp.available = false;
        ack.frame.stamp.stream_id = binding.binding.stream;
        ack.delivery = {binding.nonce,
                        binding.session,
                        1,
                        binding.publisher_epoch,
                        selection_generation,
                        binding.revision,
                        binding.binding.reference.binding};
        return ack;
    }
    void acknowledge() {
        if(clear_ack){acknowledge_clear_selection();return;}
        if (!ack_pending || !data)
            return;
        const auto ack=acknowledgement_message();
        const auto result = nd::encode(ack, buffers.handshake, buffers.handshake_scratch, data_limits);
        if (!result) {
            fence();
            return;
        }
        send_acknowledgement(result.produced);
    }
    void acknowledge_clear_selection() {
        if(clear_pending)return;
        const auto bytes=nd::encode_clear_selection(*clear_ack);
        const auto sent=control->send_packet(nd::ClearSelectionAckId,bytes);
        if(sent==frames::Status::ok)clear_ack.reset();
        else if(sent!=frames::Status::would_block){fence();retire=true;}
    }
    void send_acknowledgement(std::size_t bytes) {
        const auto sent = control->send_packet(
            nd::AckId, {reinterpret_cast<const std::uint8_t *>(buffers.handshake.data()), bytes});
        if (sent == frames::Status::ok)
            ack_pending = false;
        else if (sent != frames::Status::would_block)
            fence();
    }
    void record_processing_status(frames::Status status) noexcept {
        if (status == frames::Status::ok)
            processed_frames.fetch_add(1, std::memory_order_relaxed);
        else {
            processing_errors.fetch_add(1, std::memory_order_relaxed);
            last_processing_error.store(status, std::memory_order_relaxed);
        }
    }
    void commit_ready_locked() noexcept {
        const auto* context=executor->context();
        if(!context)return;
        const auto before=context->failed_ready_task_commits();
        executor->commit_frames(frame_delivery(),frame_callbacks());
        const auto failed=context->failed_ready_task_commits()-before;
        if(failed) {
            failed_ready_commits.fetch_add(failed,std::memory_order_relaxed);
            last_ready_commit_error.store(frames::Status(context->last_ready_task_commit_error()),std::memory_order_relaxed);
        }
    }
    void drain_ready(std::unique_lock<std::mutex>& lock) {
        while(executor->has_pending_tasks()) {
            commit_ready_locked();
            if(!executor->has_pending_tasks())return;
            lock.unlock();
            vTaskDelay(1);
            lock.lock();
        }
    }
    frames::Delivery frame_delivery() const noexcept {
        return {delivery_revision.load(std::memory_order_relaxed),delivery_epoch.load(std::memory_order_relaxed)};
    }
    frames::Callbacks frame_callbacks() noexcept {return {nullptr,enqueue_frame,nullptr,this};}
    bool pcm_admission_open() const noexcept {
        if(admission_closed || !executor->running())return false;
        const auto *graph = executor->plan()->numeric_definition();
        return graph && std::ranges::any_of(graph->nodes,
            [](const auto& node){return node.id==0 && node.kind=="AudioSource";});
    }
    void process(const frames::View& input) noexcept {
        std::lock_guard lock(processing_mutex);
        if(pcm_admission_open())process_timed_pcm(input,frames::IngressDelivery::Retryable);
    }
    template<class Read> std::optional<frames::Status> acquire_external_pcm(Read read) noexcept {
        std::lock_guard lock(processing_mutex);
        if(!pcm_admission_open())return std::nullopt;
        frames::View input;
        const auto received=read(&input);
        if(received==frames::Status::ok)process_timed_pcm(input,frames::IngressDelivery::RealtimeDropNew);
        return received;
    }
    void process_timed_pcm(const frames::View& input,frames::IngressDelivery policy) noexcept {
        const auto began = esp_timer_get_time();
        process_pcm(input,policy);
        const auto elapsed = std::uint64_t(esp_timer_get_time() - began);
        record_processing_time(elapsed);
    }
    void process_pcm(const frames::View& input,frames::IngressDelivery policy) noexcept {
        if(!effective.runtime.ready_task_executor) {
            record_processing_status(executor->process_frame(0,domain::processing_output,input,frame_delivery(),frame_callbacks()));
            return;
        }
        const auto before=ready_pcm_drops();
        const auto submitted=executor->submit_frame(0,domain::processing_output,input,frame_delivery(),frame_callbacks(),policy);
        if(submitted.admission!=frames::Admission::NotAccepted || !record_ready_pcm_drops(before))
            record_processing_status(submitted.status);
    }
    std::uint64_t ready_pcm_drops() const noexcept {
        const auto* context=executor->context();
        return context?context->dropped_ready_task_packets():0;
    }
    bool record_ready_pcm_drops(std::uint64_t before) noexcept {
        const auto dropped=ready_pcm_drops()-before;
        if(dropped)dropped_ready_pcm.fetch_add(dropped,std::memory_order_relaxed);
        return dropped!=0;
    }
    void record_processing_time(std::uint64_t elapsed) noexcept {
        processing_us.fetch_add(elapsed, std::memory_order_relaxed);
        auto prior = maximum_processing_us.load(std::memory_order_relaxed);
        while (prior < elapsed &&
               !maximum_processing_us.compare_exchange_weak(prior, elapsed, std::memory_order_relaxed)) {
        }
    }
    void tick_clocks(bool missing_input) noexcept {
        std::lock_guard lock(processing_mutex);
        if (!executor->running() || clock_sequence == UINT64_MAX ||
            clock_samples > std::uint64_t(INT64_MAX) - BlockSamples)
            return;
        auto event=next_clock_stamp();
        clock_samples+=BlockSamples;
        if(admission_closed){clock_discontinuity=true;return;}
        event.discontinuity=std::exchange(clock_discontinuity,false);
        const graph_core::frames::Delivery delivery{event.graph_revision, event.epoch};
        const auto callbacks=frame_callbacks();
        const auto *graph = executor->plan()->numeric_definition();
        if (graph)
            advance_clocks(*graph, missing_input, event, delivery, callbacks);
    }
    frames::Stamp next_clock_stamp() noexcept {
        frames::Stamp event;
        event.sequence = event.source_sequence = ++clock_sequence;
        event.epoch = event.producer_epoch = delivery_epoch.load(std::memory_order_relaxed);
        event.generation = event.epoch;
        event.graph_revision = delivery_revision.load(std::memory_order_relaxed);
        event.timestamp_ticks = event.sample_begin = std::int64_t(clock_samples);
        event.sample_count = BlockSamples;
        event.has_sample_interval = true;
        event.stream_id = "esp32-clock";
        return event;
    }
    static void enqueue_frame(void* context,const frames::PortFrame& out) noexcept {
        auto& owner=*static_cast<Device*>(context);
        const auto selected=(std::uint64_t(std::uint32_t(out.node))<<16)|out.port;
        if(owner.selected_endpoint.load(std::memory_order_acquire)==selected)
            owner.output_queue.push(out.frame,out.node,out.port,out.delivery);
    }
    void advance_clocks(const domain::NumericProcessingGraph &graph, bool missing_input,
                        const frames::Stamp &event, const graph_core::frames::Delivery &delivery,
                        const frames::Callbacks &callbacks) noexcept {
        auto observe = [&](frames::Status status) {
            if (status != frames::Status::ok) {
                processing_errors.fetch_add(1, std::memory_order_relaxed);
                last_processing_error.store(status, std::memory_order_relaxed);
            }
        };
        if (missing_input)
            for (const auto &node : graph.nodes)
                if (node.kind == "AudioSource" && node.id == 0)
                    observe(executor->advance_missing_frame(node.id,event,delivery,callbacks));
        for (const auto &node : graph.nodes)
            if (node.kind == "SampleClock")
                observe(executor->process_frame_clock(node.id, event, delivery, callbacks));
    }
    void transmit_outputs() {
        for (std::size_t i = 0; i < OutputQueue::Capacity; ++i) {
            frames::OwnedFrame retained;
            domain::NodeId node;
            domain::PortId port;
            graph_core::frames::Delivery delivery;
            if (!output_queue.pop(retained, node, port, delivery))
                break;
            transmit_output(retained.view(), node, port, delivery);
        }
    }
    nd::Message output_message(const frames::View& frame) const {
        nd::Message message;
        message.endpoint=binding.binding.endpoint;
        message.contract=binding.binding.contract;
        message.values=binding.binding.values;
        message.frame=frame;
        message.frame.stamp.stream_id=binding.binding.stream;
        message.frame.stamp.discontinuity|=gap;
        message.kind=frame.stamp.available ? nd::Kind::Frame : nd::Kind::Unavailable;
        message.delivery.delivery_generation=frame.stamp.generation;
        return message;
    }
    void transmit_output(const frames::View& frame,domain::NodeId node,domain::PortId port,
                         const frames::Delivery& delivery) {
        if (!data || pending_subscription || clear_pending || ack_pending || retire || discard_data || node != binding.binding.endpoint.node ||
            port != binding.binding.endpoint.port || delivery.graph_revision != state.graph_revision ||
            delivery.epoch != state.epoch)
            return;
        const auto selected = std::find_if(state.applied_numeric->nodes.begin(), state.applied_numeric->nodes.end(),
                                           [&](const auto &value) { return value.id == node; });
        if (selected == state.applied_numeric->nodes.end() || !selected->enabled)
            return;
        const auto message=output_message(frame);
        const auto sent = data->publish(message);
        gap = sent != Status::ok && sent != Status::would_block;
    }

    void report_nodes() {
        // Bounded telemetry snapshot. Host callback runs after serialized access,
        // so diagnostics never call arbitrary firmware code while holding DSP.
        std::array<graph_core::frames::NodeStats, 8> stats{};
        std::size_t count = 0;
        {
            std::lock_guard lock(processing_mutex);
            const auto *plan = executor ? executor->plan() : nullptr;
            const auto *graph = plan ? plan->numeric_definition() : nullptr;
            if (graph)
                for (const auto &node : graph->nodes) {
                    if (count == stats.size())
                        break;
                    if (const auto value = executor->node_stats(node.id))
                        stats[count++] = *value;
                }
        }
        streamer_host_report_node_stats(stats.data(), count);
    }
};
std::unique_ptr<Device> device;
StaticTask_t acquisition_control;
std::unique_ptr<StackType_t[]> acquisition_stack;
std::atomic_bool acquisition_stopping=false,acquisition_stopped=false;
void acquire_source(Device& d) {
#ifdef CONFIG_STREAMER_EXTERNAL_PCM
    const auto received=d.acquire_external_pcm(streamer_host_read_pcm);
    d.tick_clocks(received && *received!=frames::Status::ok);
#else
    d.source.tick_frame(
        [](void* context,const frames::View& source){static_cast<Device*>(context)->process(source);},&d);
    d.tick_clocks(false);
#endif
}
void advance_acquisition_deadline(const embedded_support::Profile& profile,std::int64_t& next,
    std::uint64_t& remainder) {
    // Absolute sample deadlines retain fractional periods across task wakes.
    next+=BlockSamples*1000000LL/profile.sample_rate;
    remainder+=BlockSamples*1000000LL%profile.sample_rate;
    if(remainder>=profile.sample_rate){
        next+=remainder/profile.sample_rate;
        remainder%=profile.sample_rate;
    }
}
void acquire(void *) {
    auto &d = *device;
#ifdef BARELIEF_STREAMER_READY_WORKER
    d.ready_worker.attach_owner();
#endif
    auto next = esp_timer_get_time();
    std::uint64_t remainder = 0;
    while(!acquisition_stopping.load(std::memory_order_acquire)) {
#ifdef BARELIEF_STREAMER_READY_WORKER
        {std::lock_guard lock(d.processing_mutex);if(!d.admission_closed)d.commit_ready_locked();}
#endif
        const auto now = esp_timer_get_time();
        if (now >= next) {
            acquire_source(d);
            advance_acquisition_deadline(d.profile,next,remainder);
        }
#ifdef BARELIEF_STREAMER_READY_WORKER
        ulTaskNotifyTake(pdTRUE,1);
#else
        vTaskDelay(1);
#endif
    }
    acquisition_stopped.store(true,std::memory_order_release);
    // Startup owns the task handle and deletes it after the DSP worker joins.
    for(;;)vTaskDelay(portMAX_DELAY);
}
StaticTask_t task_control;
std::unique_ptr<StackType_t[]> task_stack;

// Fixed ERROR reports call IDF's public log entrypoint without its dynamic-level
// dispatch. Keep the SDK local/master/tag gates and version-specific formatting.
void report_uart_setup_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("UART setup failed; processing remains active") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"UART setup failed; processing remains active"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"UART setup failed; processing remains active"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"UART setup failed; processing remains active"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_host_setup_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Host setup failed") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Host setup failed"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Host setup failed"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Host setup failed"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_device_storage_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Device storage unavailable") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Device storage unavailable"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Device storage unavailable"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Device storage unavailable"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_task_storage_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Task storage unavailable") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Task storage unavailable"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Task storage unavailable"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Task storage unavailable"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_acquisition_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Acquisition task creation failed") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Acquisition task creation failed"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Acquisition task creation failed"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Acquisition task creation failed"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_task_creation_failure() {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Task creation failed") ESP_LOG_ARGS());
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Task creation failed"),esp_log_timestamp(),Tag);
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Task creation failed"),esp_log_timestamp(),Tag);
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Task creation failed"),esp_log_system_timestamp(),Tag);
#endif
    }
#endif
}
void report_admission_failure(Status status) {
#if ESP_LOG_VERSION == 2
    if(ESP_LOG_ENABLED(ESP_LOG_ERROR))
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR | ESP_LOG_CONFIGS_DEFAULT),Tag,
                ESP_LOG_ATTR_STR("Numeric profile/control admission refused: %d") ESP_LOG_ARGS(int(status)));
#elif NON_OS_BUILD
    if(_ESP_LOG_EARLY_ENABLED(ESP_LOG_ERROR))
        esp_rom_printf(LOG_FORMAT(E,"Numeric profile/control admission refused: %d"),esp_log_timestamp(),Tag, int(status));
#else
    if(_ESP_LOG_ENABLED(ESP_LOG_ERROR)) {
#if CONFIG_LOG_TIMESTAMP_SOURCE_RTOS
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_FORMAT(E,"Numeric profile/control admission refused: %d"),esp_log_timestamp(),Tag, int(status));
#elif CONFIG_LOG_TIMESTAMP_SOURCE_SYSTEM
        esp_log(ESP_LOG_CONFIG_INIT(ESP_LOG_ERROR),Tag,LOG_SYSTEM_TIME_FORMAT(E,"Numeric profile/control admission refused: %d"),esp_log_system_timestamp(),Tag, int(status));
#endif
    }
#endif
}

struct WorkerConnection {
    Device &d;
    esp_idf_adapter::TcpTransport tcp{};
    esp_idf_adapter::UartTransport uart{};
    QueueHandle_t events = nullptr;
    graph_core::ByteTransport *transport = &tcp;
    int descriptor = -1;
    std::uint64_t fence_at = 0, reconnect_at = 0, report_at = 0;
    bool install_uart_driver() {
#ifdef CONFIG_STREAMER_UART
        if(uart_driver_install(UART_NUM_1,8192,0,8,&events,0)!=ESP_OK)return false;
#ifdef CONFIG_STREAMER_UART_RX_FULL_THRESHOLD
        constexpr auto threshold=CONFIG_STREAMER_UART_RX_FULL_THRESHOLD;
#else
        constexpr auto threshold=120;
#endif
        if(uart_set_rx_full_threshold(UART_NUM_1,threshold)==ESP_OK)return true;
        uart_driver_delete(UART_NUM_1);
        events=nullptr;
        return false;
#else
        return false;
#endif
    }

    void initialize_uart() {
#ifdef CONFIG_STREAMER_UART
        uart_config_t config{};
        config.baud_rate = CONFIG_STREAMER_UART_BAUD;
        config.data_bits = UART_DATA_8_BITS;
        config.parity = UART_PARITY_DISABLE;
        config.stop_bits = UART_STOP_BITS_1;
        config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        config.source_clk = UART_SCLK_DEFAULT;
        if (uart_param_config(UART_NUM_1, &config) != ESP_OK ||
            uart_set_pin(UART_NUM_1, CONFIG_STREAMER_UART_TX, CONFIG_STREAMER_UART_RX, UART_PIN_NO_CHANGE,
                         UART_PIN_NO_CHANGE) != ESP_OK || !install_uart_driver())
            report_uart_setup_failure();
#endif
    }
    void initialize() {
#ifdef CONFIG_STREAMER_UART
        initialize_uart();
        transport = &uart;
#endif
    }
    void report() {
        if (d.clock.now_ms() >= report_at) {
            report_at = d.clock.now_ms() + 1000;
            streamer_host_report_processing(d.processed_frames.load(std::memory_order_relaxed),
                                            d.processing_us.load(std::memory_order_relaxed),
                                            d.maximum_processing_us.load(std::memory_order_relaxed),
                                            d.output_queue.dropped.load(std::memory_order_relaxed));
            streamer_host_report_processing_errors(d.processing_errors.load(std::memory_order_relaxed),
                                                   d.last_processing_error.load(std::memory_order_relaxed));
            streamer_host_report_ready_tasks(d.dropped_ready_pcm.load(std::memory_order_relaxed),
                                             d.failed_ready_commits.load(std::memory_order_relaxed),
                                             d.last_ready_commit_error.load(std::memory_order_relaxed));
            d.report_nodes();
        }
    }
    void discard_outbound() {
        if (!d.discard_data)
            return;
        const auto discarded = d.control->discard_outbound_data();
        if (discarded == frames::Status::ok)
            d.discard_data = false;
        else if (discarded != frames::Status::would_block)
            d.retire = true;
    }
    bool flush_retiring_reply() {
        if (!d.retire || transport->state() != graph_core::TransportState::Connected ||
            d.control->state() == nc::SessionState::Failed)
            return true;
        // Finish the accepted CONTROL reply while acquisition/processing continues.
        if (!fence_at)
            fence_at = d.clock.now_ms() + 1000;
        d.control->poll(*transport);
        if (!d.control->pending_bytes() || d.clock.now_ms() >= fence_at)
            return true;
        vTaskDelay(1);
        return false;
    }
    bool disconnected() const noexcept {
        return transport->state() != graph_core::TransportState::Connected ||
               d.control->state() == nc::SessionState::Failed || d.retire;
    }
    bool reconnect() {
        d.fence();
        d.control->reset();
        d.selection_generation=d.delivery_sequence=0;
        tcp.detach();
        uart.detach();
        if (descriptor >= 0) {
            streamer_host_release_socket(descriptor);
            descriptor = -1;
        }
        if (!attach_transport())
            return false;
        d.retire = false;
        d.discard_data = false;
        fence_at = 0;
        return true;
    }
    bool ensure_uart_driver() {
#ifdef CONFIG_STREAMER_UART
        if (!events) {
            if (d.clock.now_ms() < reconnect_at) {
                vTaskDelay(1);
                return false;
            }
            reconnect_at = d.clock.now_ms() + 100;
            if (!install_uart_driver()) {
                vTaskDelay(1);
                return false;
            }
        }
#endif
        return true;
    }
    bool attach_transport() {
#ifdef CONFIG_STREAMER_UART
        if (!ensure_uart_driver())
            return false;
        uart_flush_input(UART_NUM_1);
        xQueueReset(events);
        if (uart.attach(UART_NUM_1, events) != graph_core::frames::Status::ok) {
            vTaskDelay(1);
            return false;
        }
        constexpr std::array<std::uint8_t, 1> delimiter{0};
        if (uart.write(delimiter).transferred != 1) {
            vTaskDelay(1);
            return false;
        }
#else
        if (d.clock.now_ms() < reconnect_at) {
            vTaskDelay(1);
            return false;
        }
        reconnect_at = d.clock.now_ms() + 100;
        descriptor = streamer_host_acquire_socket();
        if (descriptor < 0) {
            vTaskDelay(1);
            return false;
        }
        if (tcp.attach(descriptor) != graph_core::frames::Status::ok) {
            streamer_host_release_socket(descriptor);
            descriptor = -1;
            return false;
        }
#endif
        return true;
    }
    void poll_connected() {
        const auto status = d.control->poll(*transport);
        d.publish_state(d.service->observe_state());
        if (status != frames::Status::ok && status != frames::Status::would_block) {
            d.retire = true;
            return;
        }
        if (d.retire || d.discard_data)
            return;
        d.advance_subscription();
        d.acknowledge();
        vTaskDelay(1);
    }
    void cycle() {
        report();
        d.transmit_outputs();
        discard_outbound();
        if (!flush_retiring_reply())
            return;
        if (disconnected() && !reconnect())
            return;
        poll_connected();
    }
};
void worker(void *) {
    WorkerConnection connection{*device};
    connection.initialize();
    for (;;)
        connection.cycle();
}
bool prepare_device() {
    if (!streamer_host_setup()) {
        report_host_setup_failure();
        return false;
    }
    const auto available_memory = streamer_host_memory_budget();
    device.reset(new (std::nothrow) Device(available_memory));
    if (!device) {
        report_device_storage_failure();
        return false;
    }
    const auto status = device->prepare();
    if (status != Status::ok) {
        report_admission_failure(status);
        device.reset();
        return false;
    }
    return true;
}
void release_task_storage() {
    device.reset();
    task_stack.reset();
    acquisition_stack.reset();
}
bool prepare_task_storage() {
    acquisition_stack.reset(new (std::nothrow) StackType_t[AcquisitionStackBytes / sizeof(StackType_t)]);
    task_stack.reset(new (std::nothrow) StackType_t[TaskStackBytes / sizeof(StackType_t)]);
    if (task_stack && acquisition_stack)
        return true;
    report_task_storage_failure();
    release_task_storage();
    return false;
}
void stop_failed_startup(TaskHandle_t producer) {
    acquisition_stopping.store(true,std::memory_order_release);
    if(device->delivery)device->delivery->shutdown();
#ifdef BARELIEF_STREAMER_READY_WORKER
    // A completion may already have loaded the acquisition task handle.
    // Keep that task alive until no DSP worker can still notify it.
    device->ready_worker.stop();
#endif
    while(!acquisition_stopped.load(std::memory_order_acquire))vTaskDelay(1);
    vTaskDelete(producer);
}
void start_tasks() {
#ifdef BARELIEF_STREAMER_READY_WORKER
    if(!device->ready_worker.start()){
        report_task_creation_failure();release_task_storage();return;
    }
#endif
    const auto producer = xTaskCreateStatic(acquire, "numeric-acquisition", AcquisitionStackBytes, nullptr, 6,
                                            acquisition_stack.get(), &acquisition_control);
    if (!producer) {
        report_acquisition_failure();
        release_task_storage();
        return;
    }
    if (!xTaskCreateStatic(worker, "numeric-device", TaskStackBytes, nullptr, 5, task_stack.get(), &task_control)) {
        stop_failed_startup(producer);
        report_task_creation_failure();
        release_task_storage();
    }
}
} // namespace
extern "C" void app_main() {
    if (!prepare_device() || !prepare_task_storage())
        return;
    start_tasks();
}
