#pragma once
#include <pipeline/engine_port.h>
#include <pipeline/audio_source.h>
#include <graph_core/processing_control.h>
#include <graph_core/frame.h>
#include <QObject>
#include <memory>
#include <optional>
#include <map>
#include <utility>

namespace dataflow_runtime {struct NumericRuntimeProfile;struct NumericBufferAllocation;}
namespace pipeline {
namespace numeric_engine_detail {struct SourceIngress;}
// Builds an admitted execution candidate with native endpoint formats.
// The requested graph stays available to the document owner.
bool resolve_native_capture_graph(const domain::NumericProcessingGraph&,domain::NumericProcessingGraph&,
    const domain::ProcessingAdmissionLimits& admission,
    const std::map<domain::NodeId,QString>& devices={},QString* error=nullptr);
// Desktop resources surround the same portable executor and application service.
// Capture packets enter bounded admission; committed GUI delivery contains owners.
class NumericEngine final : public QObject, public EnginePort {
public:
    using ProfileDecorator=std::function<dataflow_runtime::NumericRuntimeProfile(dataflow_runtime::NumericRuntimeProfile)>;
    // Optional platform worker setup after the required numeric environment.
    // Called on each new worker with its index and the requested pool size.
    using ComputeWorkerSetup=std::function<bool(unsigned,unsigned)>;
    // Local cold reply projection only. Active remote peers retain their own
    // registered envelopes. Trusted composition may select4..16MiB; the extra
    // four-buffer reservation is charged to the selected process profile.
    struct ProjectionHooks {
        using Before=void (*)(void*,std::size_t) noexcept;
        using After=void (*)(void*,std::size_t,graph_core::frames::Status) noexcept;
        // Observes a delivery gate on the owner without blocking or calling back into the engine.
        using PreviewReady=bool (*)(void*) noexcept;
        Before before_copy;
        After after_copy;
        void* user;
        std::shared_ptr<const void> lifetime;
        PreviewReady preview_ready;
        ProjectionHooks(Before before=nullptr,void* data=nullptr,std::shared_ptr<const void> owner={},After after=nullptr,PreviewReady preview=nullptr)
            :before_copy(before),after_copy(after),user(data),lifetime(std::move(owner)),preview_ready(preview){}
    };
    explicit NumericEngine(AudioSourceFactory = {}, QObject* parent=nullptr,ProfileDecorator = {},
        std::size_t local_control_envelope_bytes=4*1024*1024,unsigned worker_budget=DefaultComputeWorkers,ProjectionHooks hooks={},
        ComputeWorkerSetup compute_worker_setup={});
    ~NumericEngine() override;
    struct AdapterHandlers {
        std::function<bool(const QJsonObject&,QString*)> validate_graph;
        std::function<void(const QJsonObject&)> commit_graph;
        std::function<bool(const QJsonObject&,QString*)> configure_network;
        std::function<QString()> warning;
    };
    // Composition owns cold platform routing. Its lifetime ends before the
    // executor implementation so adapter teardown can retire subscriptions.
    void set_adapter_handlers(std::unique_ptr<QObject> owner,AdapterHandlers);
    PortDeliveryMode port_delivery_mode() const noexcept override;
    bool subscribe_numeric_frames(std::vector<EndpointIdentity>,QString* error=nullptr) override;
    void set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)>) override;
    void set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)>) override;
    void set_numeric_preview_cadence_hz(int);
    // Cold owner-thread diagnostics for the effective Qt timer policy.
    int numeric_preview_interval_ms() const;
    QJsonObject scheduler_diagnostics() const;
    // Cold inspection of prepared Core buffers. The callback must not re-enter the engine.
    bool inspect_numeric_buffers(void (*)(void*,const dataflow_runtime::NumericBufferAllocation&),void*) const;
    quint64 submit(EngineCommand) override;
    void set_snapshot_handler(std::function<void(EngineSnapshot)>) override;
    void set_reply_handler(std::function<void(EngineReply)>) override;
    EngineSnapshot snapshot() const override;
    bool configure_network(QJsonObject,QString* error=nullptr) override;
    QString network_warning() const override;
    void connect_remote() override {}
    void disconnect_remote() override {}
    // A bounded adapter FIFO owns each slot at a stable address. Release it on
    // admission, terminal refusal, cancellation or adapter teardown.
    class ExternalIngressHead {
    public:
        ExternalIngressHead()=default;
        ExternalIngressHead(const ExternalIngressHead&)=delete;
        ExternalIngressHead& operator=(const ExternalIngressHead&)=delete;
        std::uint64_t accepted_receipt() const noexcept{return receipt;}
    private:
        friend struct numeric_engine_detail::SourceIngress;
        ExternalIngressHead* previous=nullptr;
        ExternalIngressHead* next=nullptr;
        std::uint64_t generation=0;
        mutable std::uint64_t receipt=0;
        domain::NodeId node=-1;
        domain::PortId port=0;
    };
    graph_core::frames::Status feed_frame(domain::NodeId,const graph_core::frames::View&,domain::PortId port=0,
        const ExternalIngressHead* head=nullptr);
    graph_core::frames::Status feed_owned_frame(domain::NodeId,const graph_core::frames::OwnedFrame&,
        std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},
        std::optional<std::uint64_t> history_filled_count={},domain::PortId port=0,const ExternalIngressHead* head=nullptr);
    graph_core::frames::Status mark_external_unavailable(domain::NodeId,domain::PortId,const graph_core::frames::Stamp&,
        const ExternalIngressHead* head=nullptr,std::optional<std::uint64_t> expected_receipt={});
    void reserve_external_head(ExternalIngressHead&,domain::NodeId,domain::PortId);
    void release_external_head(ExternalIngressHead&);
    // The callback must project borrowed service replies before returning.
    void with_control_service(const std::function<void(graph_core::ProcessingControlService&)>&);
    // Owner-loop CONTROL reply boundary: publish committed runtime revision before the next packet.
    void synchronize_control_state(const graph_core::ProcessingReply&);
    // Cold CONTROL owner only: register/unregister inside with_control_service.
    // Each check pins a peer reply capability snapshot through its session lifetime.
    std::uint64_t register_control_reply_check(std::function<bool(const domain::NumericProcessingGraph&)>);
    void unregister_control_reply_check(std::uint64_t);
    graph_core::ProcessingCapabilities capabilities() const;
    std::optional<SessionAdmissionLimits> admission_limits() const override;
    std::optional<EngineDiagnostic> check_node(SessionNodeView) const override;
    std::vector<AudioCaptureDevice> capture_devices(int,QString* error=nullptr) const override;
    std::optional<AudioCaptureDevice> capture_device(int,const QString&,QString* error=nullptr) const override;
    std::uint64_t subscribe_numeric_tap(std::vector<EndpointIdentity>,
        std::function<void(DeliveredNumericFrame)>,std::function<void(DeliveredNumericHistoryRow)>);
    void unsubscribe_numeric_tap(std::uint64_t);
    void update_numeric_tap(std::uint64_t,std::vector<EndpointIdentity>);
    struct QueryIdentity {
        graph_core::SessionIdentity session;
        std::uint64_t request=0;
        bool operator==(const QueryIdentity&) const=default;
    };
    SessionStatus query_numeric(const EndpointIdentity&,DeliveredNumericFrame&,std::uint64_t* history_ordinal=nullptr,
        std::uint64_t* filled_count=nullptr,bool* is_history=nullptr,std::optional<QueryIdentity> identity={});
    SessionStatus query_preview_numeric(const EndpointIdentity&,DeliveredNumericFrame&,std::uint64_t* history_ordinal,
        std::uint64_t* filled_count,bool* is_history,QueryIdentity);
    void cancel_numeric_queries(std::optional<QueryIdentity> identity={});
    void cancel_preview_numeric_query(QueryIdentity);
private:
    SessionStatus query_numeric_impl(const EndpointIdentity&,DeliveredNumericFrame&,std::uint64_t*,std::uint64_t*,bool*,
        std::optional<QueryIdentity>,bool latest);
    domain::ProcessingDiagnostic validate_numeric_node(const domain::ConfiguredProcessingNode&) const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    AdapterHandlers adapter_handlers_;
    std::unique_ptr<QObject> adapter_owner_;
};
}
