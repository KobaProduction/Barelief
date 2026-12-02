#pragma once
#include "numeric_engine_execution.h"
#include "numeric_snapshot_arena.h"
#include <QUdpSocket>
#include <QPointer>
#include <graph_core/wled_output.h>
#include <array>
#include <atomic>
#include <tuple>
#include <string_view>
#include <cstdint>
#include <unordered_map>

namespace pipeline::numeric_engine_detail {
struct DeliveryArena {
    static constexpr std::size_t slot_count=128,payload_bytes=262144,metadata_bytes=48*1024;
    frames::Pool pool{slot_count,::desktop::numeric_profile::frame_limits,payload_bytes,metadata_bytes};
};
using EndpointView=std::tuple<std::string_view,std::int32_t,PortDirection,std::uint16_t>;
struct EndpointLess {
    using is_transparent=void;
    static EndpointView view(const EndpointIdentity& value) {return {value.graph_id,value.node,value.direction,value.port};}
    bool operator()(const EndpointIdentity& a,const EndpointIdentity& b) const {return view(a)<view(b);}
    bool operator()(const EndpointIdentity& a,const EndpointView& b) const {return view(a)<b;}
    bool operator()(const EndpointView& a,const EndpointIdentity& b) const {return a<view(b);}
};
// Owns all asynchronous leases, subscriptions, cancellation identities and
// presentation deadlines. The executor only calls the synchronous callback view.
struct DeliveryHub {
    ExecutionBoundary& execution;
    NumericEngine& owner;
    std::mutex& mutex;
    EngineSnapshot& state;
    std::shared_ptr<DeliveryArena> arena=std::make_shared<DeliveryArena>(),preview_arena=std::make_shared<DeliveryArena>();
    std::shared_ptr<HistorySnapshotArena> history_snapshot_arena=std::make_shared<HistorySnapshotArena>(::desktop::numeric_profile::frame_limits);
    std::shared_ptr<const void> retention_arenas=std::make_shared<std::tuple<std::shared_ptr<DeliveryArena>,std::shared_ptr<DeliveryArena>,std::shared_ptr<HistorySnapshotArena>>>(arena,preview_arena,history_snapshot_arena);
    static constexpr std::size_t projection_slots=16;
    struct ProjectionState;
    struct ProjectionSlot {
        DeliveryHub* hub=nullptr;ProjectionState* state=nullptr;
        std::shared_ptr<const NumericDeliveryContext> context;
        DeliveryStamp delivery;
        std::variant<DeliveredNumericFrame,DeliveredNumericHistoryRow> result;
        std::uint64_t generation=0,capacity=0,filled=0,ordinal=0,gap_version=0;
        bool active=false,preview=false,tap=false,row=false;
    };
    struct ProjectionState {
        std::array<ProjectionSlot,projection_slots> entries;
        std::shared_ptr<DeliveryArena> small;
        std::shared_ptr<HistorySnapshotArena> large;
        NumericEngine::ProjectionHooks hooks;
        std::atomic_uint64_t copies=0,completed=0,dropped=0;
    };
    std::shared_ptr<ProjectionState> projections=std::make_shared<ProjectionState>();
    struct OutputRateCounter {
        int priority=0;
        const char* basis=nullptr;
        std::uint64_t published=0,sampled=0;
    };
    using OutputRateCounters=std::unordered_map<domain::NodeId,OutputRateCounter>;
    OutputRateCounters output_rates;
    std::map<EndpointIdentity,std::shared_ptr<const NumericDeliveryContext>,EndpointLess> contexts;
    std::map<EndpointIdentity,std::uint64_t> history_ordinals;
    std::map<EndpointIdentity,DeliveredNumericFrame> latest_matrices; // Prepared keys; shares bounded retained delivery ownership.
    struct Gap {bool pending=false,tap_pending=false;std::uint64_t version=0;};
    std::map<EndpointIdentity,Gap> delivery_gaps;
    struct WledOutput {
        QHostAddress destination,interface;quint16 port=11988;
        graph_core::WledOutput policy;
        std::shared_ptr<QUdpSocket> socket;
    };
    std::map<domain::NodeId,WledOutput> wled_outputs;
    NumericDeliveryMailbox<DeliveredNumericFrame,128> frames,previews;
    NumericDeliveryMailbox<DeliveredNumericHistoryRow,128> rows,preview_rows;
    std::vector<EndpointIdentity> subscriptions;
    struct Tap {
        std::shared_ptr<std::atomic_bool> active=std::make_shared<std::atomic_bool>(true);
        std::vector<EndpointIdentity> endpoints;
        std::shared_ptr<const std::function<void(DeliveredNumericFrame)>> frame;
        std::shared_ptr<const std::function<void(DeliveredNumericHistoryRow)>> history;
    };
    std::map<std::uint64_t,Tap> taps;
    std::uint64_t next_tap=0;
    std::uint64_t transport_frame_drops=0,transport_row_drops=0,preview_coalesced=0,preview_row_drops=0;
    std::size_t tap_queue_depth=128;
    QTimer preview_timer,wled_timer;
    bool preview_scheduled=false,preview_flushing=false;
    int preview_interval_ms=16;
    std::uint64_t preview_last_flush_ns=0,preview_timer_armed_ns=0,delivery_generation=0;
    std::shared_ptr<const std::function<void(DeliveredNumericFrame)>> frame_handler;
    std::shared_ptr<const std::function<void(DeliveredNumericHistoryRow)>> history_handler;
    std::shared_ptr<std::atomic_bool> frame_active=std::make_shared<std::atomic_bool>(true),history_active=std::make_shared<std::atomic_bool>(true);
    using ContextIterator=decltype(contexts)::iterator;
    using LatestIterator=decltype(latest_matrices)::iterator;
    explicit DeliveryHub(ExecutionBoundary&,NumericEngine::ProjectionHooks={});
    void configure_publication_timers();
    void bind_projection(ProjectionSlot&,ContextIterator,const frames::PortFrame&,bool);
    ProjectionSlot* claim_projection(ContextIterator,const frames::PortFrame&,bool);
    void publish_frame(ContextIterator,const frames::PortFrame&);
    void publish_history(ContextIterator,const frames::HistoryRow&);
    void publish_inline_frame(ProjectionSlot&,const frames::PortFrame&);
    void publish_inline_history(ProjectionSlot&,const frames::HistoryRow&);
    DeliveredNumericHistoryRow retain_inline_history(const ProjectionSlot&,const frames::HistoryRow&,frames::Pool&);
    DeliveredNumericFrame retain_inline_frame(const ProjectionSlot&,const frames::PortFrame&,frames::Pool&);
    void queue_inline_preview(ProjectionSlot&,const frames::PortFrame&,DeliveredNumericFrame&);
    void defer_frame(ContextIterator,const frames::PortFrame&);
    void defer_history(ContextIterator,const frames::HistoryRow&);
    static frames::Status project_frame(void*,const frames::PortFrame&) noexcept;
    static frames::Status project_history(void*,const frames::HistoryRow&) noexcept;
    static void projection_finished(void*,frames::ProjectionResult) noexcept;
    void finish_projection(ProjectionSlot&,frames::Status);
    bool projection_current(const ProjectionSlot&) const;
    bool projection_gap(const ProjectionSlot&) const;
    static void release_projection(ProjectionSlot&);
    void finish_projected_row(ProjectionSlot&,frames::Status);
    void acknowledge_projection_gap(const ProjectionSlot&,bool);
    bool projection_pending(const EndpointIdentity&) const;
    void share_projected_frame(ProjectionSlot&,DeliveredNumericFrame);
    void share_projected_row(ProjectionSlot&,DeliveredNumericHistoryRow);
    void queue_tap_frame(ContextIterator,DeliveredNumericFrame);
    void queue_tap_row(ContextIterator,DeliveredNumericHistoryRow);
    void queue_preview_row(const DeliveredNumericHistoryRow&);
    void record_projection_drop(ContextIterator);
    void projection_drop(ContextIterator,const frames::PortFrame&,frames::Status);
    void history_projection_drop(ContextIterator,const frames::HistoryRow&);
    struct Staged {
        OutputRateCounters output_rates_candidate;
        decltype(contexts) contexts_candidate;
        decltype(history_ordinals) history_ordinals_candidate;
        decltype(latest_matrices) latest_matrices_candidate;
        decltype(delivery_gaps) delivery_gaps_candidate;
        decltype(wled_outputs) wled_outputs_candidate;
    };
    Status stage(const domain::NumericProcessingGraph&,const domain::ProcessingAdmissionLimits&,Staged&);
    void stage_history_port(const std::shared_ptr<NumericDeliveryContext>&,const frames::DataContract&,Staged&);
    void stage_node_ports(const domain::NumericProcessingGraph&,const domain::ConfiguredProcessingNode&,domain::NodeRole,Staged&);
    Status assign_wled_address(domain::NodeId,const char*,std::string_view,WledOutput&);
    Status assign_wled_parameter(domain::NodeId,const char*,const domain::ProcessingParameterView&,WledOutput&,std::uint32_t&);
    void stage_port(const domain::NumericProcessingGraph&,const domain::ConfiguredProcessingNode&,
                    const domain::ProcessingPort&,Staged&);
    Status stage_wled(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,Staged&);
    Status configure_wled_output(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,
                                 WledOutput&,std::uint32_t& cadence);
    void commit(Staged&&);
    void clear();
    frames::Callbacks callbacks() noexcept;
    bool tap_selected(const EndpointIdentity& endpoint) const;
    bool selected(const EndpointIdentity& endpoint) const;
    void record_output_rate(const frames::PortFrame&) noexcept;
    ContextIterator find_context(const frames::PortFrame& borrowed);
    void update_wled_input(const frames::PortFrame& borrowed);
    std::size_t count_preview_matches(const EndpointIdentity&);
    bool discard_preview(const DeliveredNumericFrame&,const EndpointIdentity&,const frames::Stamp&,bool,std::size_t&,std::size_t) const;
    ContextIterator history_context(const frames::HistoryRow&);
    void record_transport_drop(ContextIterator);
    void update_tap_budget();
    void update_wled_timer();
    std::size_t queued_tap_frames(const EndpointIdentity&);
    static NumericHistoryEvent history_event(frames::HistoryEvent);
    bool delivery_current(std::uint64_t,const DeliveryStamp&) const;
    bool generation_current(std::uint64_t) const;
    template<class Frame> struct PendingCallback {
        std::shared_ptr<const std::function<void(Frame)>> callback;
        std::shared_ptr<std::atomic_bool> active;
    };
    struct PreviewFrameDispatch {
        std::optional<DeliveredNumericFrame> next;
        PendingCallback<DeliveredNumericFrame> handler;
        std::uint64_t generation=0;
        bool duplicate=false;
    };
    struct PreviewRowDispatch {
        std::optional<DeliveredNumericHistoryRow> next;
        PendingCallback<DeliveredNumericHistoryRow> handler;
        std::uint64_t generation=0;
    };
    bool dispatch_preview_frame(const PreviewFrameDispatch&,QPointer<NumericEngine>);
    using PreviewContexts=std::array<std::shared_ptr<const NumericDeliveryContext>,128>;
    PreviewFrameDispatch pop_preview_frame(PreviewContexts&,std::size_t&);
    PreviewRowDispatch pop_preview_row();
    bool preview_subscribed(const NumericDeliveryContext*,const DeliveryStamp&) const;
    using FrameCallbacks=std::array<PendingCallback<DeliveredNumericFrame>,9>;
    using RowCallbacks=std::array<PendingCallback<DeliveredNumericHistoryRow>,9>;
    std::size_t select_frame_callbacks(const DeliveredNumericFrame&,FrameCallbacks&) const;
    std::size_t select_row_callbacks(const DeliveredNumericHistoryRow&,RowCallbacks&) const;
    bool dispatch_frame_callbacks(const DeliveredNumericFrame&,const FrameCallbacks&,std::size_t,std::uint64_t,QPointer<NumericEngine>);
    bool dispatch_row_callbacks(const DeliveredNumericHistoryRow&,const RowCallbacks&,std::size_t,std::uint64_t,QPointer<NumericEngine>);
    void coalesce_preview_frames(const EndpointIdentity&,const frames::Stamp&,frames::Status);
    using PreviewSlots=std::array<std::optional<DeliveredNumericFrame>,128>;
    static void mark_latest_previews(const PreviewSlots&,std::array<bool,128>&,std::size_t count,std::size_t depth,
                                     const std::vector<EndpointIdentity>& subscriptions);
    void restore_previews(PreviewSlots&,const std::array<bool,128>&,std::size_t count);
    bool begin_preview_flush();
    bool preview_cadence_ready();
    void drain_preview_frames(QPointer<NumericEngine> lifetime);
    void drain_preview_rows(QPointer<NumericEngine> lifetime);
    void drain_frames(QPointer<NumericEngine> lifetime);
    void drain_rows(QPointer<NumericEngine> lifetime);
    struct WledSend {
        domain::NodeId node;
        std::shared_ptr<QUdpSocket> socket;
        QHostAddress destination,interface;
        quint16 port;
        graph_core::WledDatagram packet;
    };
    std::size_t collect_due_wled(std::array<WledSend,512>& pending);
    void send_wled_packet(WledSend& output);
    void output(const frames::PortFrame& borrowed);
    void history(const frames::HistoryRow& borrowed);
    std::size_t preview_depth_locked() const;
    void normalize_previews_locked();
    void schedule_preview_locked();
    void dispatch_previews();
    void drain_previews();
    void drain();
    void flush_wled();
};
}
