#pragma once
#include "numeric_engine_delivery.h"
#if BARELIEF_DEV_TELEMETRY
#include "numeric_capture_pressure_trace.h"
#endif
#include <dataflow_runtime/pcm_packet_queue.h>
#include <atomic>
#include <optional>
#include <utility>

namespace pipeline::numeric_engine_detail {
// Owns capture resources and source time advancement. Prepared execution is
// borrowed through the shared boundary; this is never an alternate DSP executor.
struct SourceIngress {
    ExecutionBoundary& execution;
    DeliveryHub& delivery;
    NumericEngine& owner;
    std::mutex& mutex;
    EngineSnapshot& state;
    dataflow_runtime::GraphExecutor& executor;
    std::atomic_bool capture_drain_posted=false;
    std::size_t capture_cursor=0;
    struct CaptureInput {
        domain::NodeId node=-1;
        domain::PortId port=0;
        std::size_t lane=0,source_lanes=1;
        bool select_native_lanes=false;
        AudioSourceKind source=AudioSourceKind::SystemOutput;
        QJsonObject configuration;
        domain::OwnedProcessingContract owned;
        frames::NumericContract contract;
        std::array<frames::PlaneLayout,1> planes{};
        std::vector<std::byte> bytes;
        dataflow_runtime::PcmPacketQueue packets;
        dataflow_runtime::PcmPacketProvenance provenance=dataflow_runtime::PcmPacketProvenance::Samples;
        std::vector<float> packet_scratch;
        std::uint64_t packet_sequence=0,dropped_samples=0;
        std::size_t block=0,filled=0;
        std::int64_t ticks=0;
        std::uint64_t sequence=0,generation=0;
        std::uint64_t producer_epoch=0;
        bool gap=true;
        std::optional<frames::Stamp> retry_stamp; // Owned block pinned in bytes until admission.
#if BARELIEF_DEV_TELEMETRY
        std::optional<std::size_t> pressure_episode;
#endif
        bool admission_failed=false;
        std::uint64_t next_sample=0,last_frame_ns=0,clock_origin_ns=0,clock_base_sample=0;
        bool synthetic=false;
        frames::IngressDelivery admission() const noexcept {
            return source==AudioSourceKind::SystemOutput && provenance==dataflow_runtime::PcmPacketProvenance::Samples?
                frames::IngressDelivery::CapturedLoopback:frames::IngressDelivery::Retryable;
        }
    };
    std::vector<CaptureInput> inputs;
    std::map<domain::NodeId,QString> capture_devices;
    struct ActiveSource {AudioSourceKind kind;QJsonObject configuration;std::unique_ptr<IAudioSource> source;};
    std::map<domain::NodeId,ActiveSource> sources;
    std::map<domain::NodeId,std::uint64_t> source_tokens;
    std::map<domain::NodeId,ComponentStatus> source_states;
    struct ClockInput {
        domain::NodeId node=-1;std::uint32_t rate=0;std::size_t block=0;
        std::uint64_t origin_ns=0,next_sample=0,sequence=0,producer_epoch=0;bool failed=false;
        std::uint64_t lag_samples=0,max_lag_samples=0,catchup_limits=0;
    };
    std::map<domain::NodeId,ClockInput> clocks;
    struct ExternalInput {
        domain::PortId port=0;
        domain::OwnedProcessingContract contract;
        frames::Ratio cadence{1,120};std::uint32_t rate=0;std::size_t block=0;
        frames::Stamp stamp;std::uint64_t origin_ns=0,ordinal=0,zero_frames=0;
        bool missing=true,initial=true,failed=false,yield_missing=false;
    };
    std::map<std::pair<domain::NodeId,domain::PortId>,ExternalInput> external_inputs;
    using ExternalIterator=decltype(external_inputs)::iterator;
    using ExternalHead=NumericEngine::ExternalIngressHead;
    struct ExternalAdmission {
        ExternalHead* first=nullptr;
        ExternalHead* last=nullptr;
        domain::PortId next_clock_port=0;
        bool clock_turn=false;
    };
    std::map<domain::NodeId,ExternalAdmission> external_admission;
    std::map<std::pair<domain::NodeId,domain::PortId>,std::uint64_t> external_receipts;
    std::uint64_t external_generation=1;
    std::uint64_t next_external_receipt=0;
    void reserve_external_head(ExternalHead&,domain::NodeId,domain::PortId);
    void release_external_head(ExternalHead&);
    bool external_head_pending(domain::NodeId,domain::PortId) const noexcept;
    bool external_admitted(domain::NodeId,const ExternalHead*) const;
    bool external_receipt_current(domain::NodeId,domain::PortId,std::uint64_t) const noexcept;
    void note_external_admission(domain::NodeId,domain::PortId,const ExternalHead*,bool available);
    AudioSourceFactory factory;
    bool native_capture_backend=false,capture_requested=false;
    std::size_t working_capture_bytes=0;
    std::uint64_t capture_fence=1;
    QTimer clock_timer;
    std::function<void()> snapshot_changed;
#if BARELIEF_DEV_TELEMETRY
    std::unique_ptr<NumericCapturePressureTrace> capture_pressure;
    NumericCapturePressureTrace::Witness capture_witness(const CaptureInput&) const noexcept;
    void trace_capture_submission(CaptureInput&,const frames::Stamp&,const frames::Submission&,
                                  NumericCapturePressureTrace::SubmitTime) noexcept;
    void trace_capture_result(CaptureInput&,const frames::Stamp&,const frames::Submission&,std::uint64_t started) noexcept;
    NumericCapturePressureTrace::OriginKey capture_origin_key(const CaptureInput&,std::uint64_t producer,
                                                              std::uint64_t generation) const noexcept;
    Status push_capture_packet(CaptureInput&,std::span<const float>,const frames::Stamp&,dataflow_runtime::PcmPacketProvenance) noexcept;
    void trace_capture_overflow(const CaptureInput&,const NumericCapturePressureTrace::OriginKey&,
        const frames::Stamp&,const NumericCapturePressureTrace::QueueStats&,unsigned) noexcept;
    void trace_capture_visit(const CaptureInput&) noexcept;
    void abandon_capture_pressure(CaptureInput&) noexcept;
#endif
    SourceIngress(ExecutionBoundary&,DeliveryHub&,AudioSourceFactory);
    struct Staged {
        std::vector<CaptureInput> inputs_candidate;
        decltype(clocks) clocks_candidate;
        decltype(external_inputs) external_inputs_candidate;
        decltype(external_admission) external_admission_candidate;
        decltype(external_receipts) external_receipts_candidate;
        std::size_t capture_bytes=0;
    };
    static bool physical_supported(const domain::ResolvedProcessingNode&) noexcept;
    static bool physical_output_supported(const domain::ProcessingPort&,std::uint32_t& rate) noexcept;
    static Status capture_reservation(const domain::NumericProcessingGraph&,std::size_t&) noexcept;
    static Status reserve_capture_node(const domain::ConfiguredProcessingNode&,std::size_t&) noexcept;
    static Status reserve_capture_port(const domain::ProcessingPort&,std::size_t&) noexcept;
    Status stage(const domain::NumericProcessingGraph&,const domain::ProcessingAdmissionLimits&,Staged&);
    static bool physical_rate_supported(const domain::ResolvedProcessingNode&,std::uint32_t) noexcept;
    static Status reserve_capture_ports(const domain::ConfiguredProcessingNode&,std::size_t&) noexcept;
    Status stage_unbound_generator(const domain::ConfiguredProcessingNode&,Staged&);
    static std::size_t reserved_capture_lanes(const domain::ConfiguredProcessingNode&) noexcept;
    void configure_external_cadence(ExternalInput&,const frames::NumericContract&);
    void stage_external_node(const domain::NumericProcessingGraph&,const domain::ConfiguredProcessingNode&,const domain::ProcessingPort&,Staged&,bool compatible);
    ExternalInput make_external_lane(domain::NodeId,const domain::ProcessingPort&,const frames::NumericContract&,
        const domain::NumericProcessingGraph&,bool compatible);
    Status limit_clock_block(const domain::NumericProcessingGraph&,const domain::ConfiguredProcessingNode&,ClockInput&);
    void retain_staged_clock(domain::NodeId,ClockInput,Staged&);
    Status prepare_capture_storage(CaptureInput&,std::uint32_t);
    Status stage_timelines(const domain::NumericProcessingGraph&,Staged&);
    void stage_external_inputs(const domain::NumericProcessingGraph&,Staged&);
    bool stage_external_receipts(const domain::NumericProcessingGraph&,const domain::ConfiguredProcessingNode&,Staged&);
    Status stage_sample_clocks(const domain::NumericProcessingGraph&,Staged&);
    Status stage_unbound_generators(const domain::NumericProcessingGraph&,Staged&);
    void stage_constants(const domain::NumericProcessingGraph&,Staged&);
    Status stage_capture_inputs(const domain::NumericProcessingGraph&,const domain::ProcessingAdmissionLimits&,Staged&);
    Status stage_capture_node(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,Staged&);
    Status configure_capture_input(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,
                                   std::size_t lane,CaptureInput&);
    Status configure_capture_parameters(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,
                                        CaptureInput&);
    Status configure_audio_capture(const domain::ConfiguredProcessingNode&,const domain::ResolvedProcessingNode&,
                                   CaptureInput&);
    static Status configure_test_signal(const domain::ConfiguredProcessingNode&,
                                        const domain::ResolvedProcessingNode&,CaptureInput&);
    static Status configure_capture_source(const domain::ConfiguredProcessingNode&,CaptureInput&);
    void retain_capture_state(CaptureInput&);
    void commit(Staged&&);
    void clear();
    Status process(domain::NodeId,const frames::View&,domain::PortId port=0);
    Status emit_input(CaptureInput& input);
    static Status finish_capture_submission(CaptureInput&,const frames::Stamp&,const frames::Submission&);
    frames::Stamp input_stamp(const CaptureInput&,std::int64_t ticks,std::size_t samples,bool gap) const;
    void capture(domain::NodeId node,std::uint64_t fence,const AudioFrame& frame);
    void process_admitted_capture(domain::NodeId,std::uint64_t,const AudioFrame&,bool finite);
    void post_capture_drain() noexcept;
    void run_capture_drain(std::uint64_t posted,std::uint64_t entered);
    void service_capture_drain(std::uint64_t posted,std::uint64_t entered);
    void resume_capture_after_ready() noexcept;
    void drain_capture_turn();
    bool capture_pending() const noexcept;
    bool capture_retry_ready(const CaptureInput&) const noexcept;
    bool capture_admitted(domain::NodeId node,std::uint64_t fence) const;
    void drop_capture(domain::NodeId node,std::size_t packet_samples);
    std::uint64_t resumed_capture_epoch(domain::NodeId node,const AudioFrame& frame);
    bool capture_contract_matches(const CaptureInput& input,const AudioFrame& frame) const;
    void reject_capture(CaptureInput& input,domain::NodeId node,std::uint64_t fence,const AudioFrame& frame);
    void restore_capture_admission(CaptureInput&,domain::NodeId,std::uint64_t);
    void process_capture_samples(CaptureInput&,const AudioFrame&,bool);
    frames::Stamp capture_packet_stamp(CaptureInput&,const AudioFrame&,std::size_t,std::size_t,bool);
    void append_capture_samples(CaptureInput&,std::size_t,const frames::Stamp&,dataflow_runtime::PcmPacketProvenance);
    frames::Stamp clock_frame_stamp(ClockInput&);
    bool emit_clock_frame(domain::NodeId,ClockInput&);
    bool advance_missing_stamp(domain::NodeId,ExternalInput&,std::uint64_t,frames::Stamp&);
    bool emit_failed_source_frame(CaptureInput&);
    void update_capture_timeline(CaptureInput&,const AudioFrame&,std::uint64_t);
    void catch_up_failed_source(CaptureInput&,std::uint64_t);
    void process_capture_input(CaptureInput& input,domain::NodeId node,std::uint64_t fence,
                               const AudioFrame& frame,std::uint64_t resumed_epoch);
    void enqueue_capture_packets(CaptureInput& input,const AudioFrame& frame,const float* samples,bool capture_gap);
    static void abandon_unstaged_capture(CaptureInput&);
    static void reject_capture_packet(CaptureInput&,std::size_t samples);
    void drain_capture_packets(CaptureInput& input);
    frames::Stamp current_delivery(frames::Stamp) const noexcept;
    void gather_capture_samples(CaptureInput&,std::size_t minimum);
    bool append_queued_capture(CaptureInput&);
    void note_external(domain::NodeId node,const frames::View& frame,Status status,domain::PortId port=0);
    void note_available_external(domain::NodeId node,ExternalInput& input,const frames::View& frame);
    static void note_missing_external(ExternalInput&,const frames::Stamp&);
    bool adjust_external_interval(ExternalInput& input,const frames::Stamp& stamp);
    void advance_clocks();
    void advance_sample_clocks(std::uint64_t now);
    void advance_sample_clock(domain::NodeId node,ClockInput& clock,std::uint64_t now);
    void advance_missing_inputs(std::uint64_t now);
    void advance_missing_node(domain::NodeId,ExternalIterator,ExternalIterator,std::uint64_t);
    static bool yield_missing_turn(ExternalIterator,ExternalIterator);
    struct ExternalLaneOrder {ExternalIterator first,end,start;};
    void advance_missing_lanes(domain::NodeId,ExternalAdmission&,ExternalLaneOrder,std::uint64_t,bool waiting);
    bool advance_missing_input(domain::NodeId,ExternalInput&,std::uint64_t,std::size_t);
    bool emit_missing_frame(domain::NodeId node,ExternalInput& input);
    bool record_missing_clock_failure(domain::NodeId,ExternalInput&,QString);
    void advance_failed_sources(std::uint64_t now);
    void advance_failed_source(CaptureInput& input,std::uint64_t now);
    void stop_sources();
    void update_capture_status();
    void source_status(domain::NodeId node,std::uint64_t fence,bool running,const QString& error);
    void mark_source_inputs_failed(domain::NodeId node);
    void reconcile_sources();
    using NeededSources=std::map<domain::NodeId,std::pair<AudioSourceKind,QJsonObject>>;
    NeededSources needed_sources();
    void reconcile_existing_sources(const NeededSources&);
    bool reconfigure_source(decltype(sources)::iterator,const NeededSources&);
    void start_needed_sources(const NeededSources&);
    void start_source(domain::NodeId node,AudioSourceKind kind,const QJsonObject& settings);
    std::uint64_t start_source_fence(domain::NodeId node,bool available);
    void reproject_failed_sources();
};
}
