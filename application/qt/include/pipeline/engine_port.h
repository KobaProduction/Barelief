#pragma once
#include "pipeline/engine_models.h"
#include <application/compute_settings.h>
#include <pipeline/session_graph.h>
#include <optional>
#include <QJsonObject>
#include <QJsonArray>
#include <functional>
#include <limits>
#include <utility>
namespace application::editor_graph { struct ConfiguredProcessingNode; }
namespace pipeline {
struct GraphSubmission {
    SessionGraph definition;
    QJsonObject node_adapters;
};
struct EngineCommand {
    enum Kind {
        Snapshot = 0,
        ApplyGraph = 1,
        // Retired lifecycle command values remain reserved.
        Subscribe = 8,
        Capabilities,
        ValidateGraph,
        PrepareGraph,
        ApplyPrepared,
        ReleasePrepared,
        ConfigureComputeWorkers
    } kind = Snapshot;
    unsigned compute_workers=DefaultComputeWorkers;
    GraphSubmission processing;
    // A cold resync can address a subset of existing port subscriptions.
    std::vector<EndpointIdentity> snapshot_endpoints;
    quint64 expected_revision = std::numeric_limits<quint64>::max();
    std::uint64_t prepared_token=0;
    // ApplyPrepared and ReleasePrepared use the epoch from the Prepare reply.
    std::uint64_t prepared_epoch=0;
};
struct SessionResources {
    std::uint64_t plan_bytes=0,payload_bytes=0,scratch_bytes=0,stack_bytes=0,peak_bytes=0;
};
struct SessionCapabilityRow {
    std::shared_ptr<const application::editor_graph::ConfiguredProcessingNode> combination;
    std::string kernel,backend;
    bool finite_values_only=true;
    SessionResources resources;
};
struct SessionCapabilities {
    bool full_profile_available=false;
    std::uint64_t plan_bytes=0,payload_bytes=0,scratch_bytes=0,stack_bytes=0,peak_bytes=0;
    bool prepare_available=false;
    std::shared_ptr<const std::vector<SessionCapabilityRow>> advertised_combinations;
};
struct EngineSnapshot {
    unsigned compute_workers=0; // Zero when the local pool is unavailable or a peer does not advertise it.
    quint64 epoch = 0, revision = 0, graph_revision = 0;
    SessionGraph processing;
    QMap<std::int32_t,QString> capture_devices;
    std::optional<SessionCapabilities> capabilities;
    QMap<QString, ComponentStatus> statuses;
    // Cold adapter/runtime telemetry; never part of graph parameters.
    QJsonObject diagnostics;
    // Explicit control-plane query owners. Full History here is a cold snapshot;
    // realtime History is delivered exclusively through compact row callbacks.
    std::vector<DeliveredNumericFrame> numeric_frames;
    std::vector<DeliveredNumericHistoryRow> numeric_history_rows;
};
enum class GraphError {None,UnsupportedVersion,Limit,InvalidNode,UnknownKind,InvalidParameters,
    InvalidPort,InvalidContract,IncompatiblePorts,MultipleInputs,MissingEndpoint,Cycle,
    UnsupportedCombination,ResourceLimit,InsufficientWorkspace,PreparationValueUnavailable,
    PreparationTypeMismatch,FrontendMismatch,PreparationValueInvalid,PreparationValueOutOfRange};
enum class GraphReason : std::uint8_t {None,FftSize,SampleRate,SpectrumLayout,SpectrumRepresentation,
    WindowFunction,CoherentGain,PowerGain,Frontend,Resampler,GainCount,GainValue,ProfileEncoding};
struct EngineDiagnostic {
    GraphError error=GraphError::None;
    std::int32_t node=-1;
    std::uint16_t port=0;
    std::optional<std::size_t> edge;
    GraphReason reason=GraphReason::None;
    std::string parameter;
};

struct EngineReply {
    quint64 request_id = 0;
    bool accepted = false;
    QString error;
    EngineSnapshot snapshot;
    std::optional<EngineDiagnostic> numeric_diagnostic;
    std::uint64_t prepared_token=0;
    std::optional<SessionResources> preparation_resources;
};
// Callbacks follow the desktop event-loop delivery contract. Owners destroy
// endpoints before their callback targets; endpoint destruction cancels delivery.
class EnginePort {
public:
    enum class PortDeliveryMode { Unsupported,CanonicalNumericPortsV2 };
    virtual PortDeliveryMode port_delivery_mode() const noexcept {return PortDeliveryMode::Unsupported;}
    // An endpoint advertises NumericPortsV2 only after implementing subscription,
    // ownership and both callbacks.
    virtual bool subscribe_numeric_frames(std::vector<EndpointIdentity>,QString *error=nullptr) {
        if(error)*error=QStringLiteral("Canonical numeric delivery unsupported");return false;
    }
    using SubscriptionRejection=std::function<void(QString)>;
    // The presentation requests its latest complete set. A host on a separate
    // event loop applies it there and reports rejection on the caller's loop.
    virtual void request_numeric_frame_subscription(std::vector<EndpointIdentity> endpoints,SubscriptionRejection rejected={}) {
        QString error;
        if(!subscribe_numeric_frames(std::move(endpoints),&error) && rejected)rejected(std::move(error));
    }
    virtual void set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)>) {}
    virtual void set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)>) {}
    // Explicit cold full History resynchronization, with its exact row ordinal.
    // Full History payload may include zero padding. Occupancy is explicit and
    // independent from the matrix's displayed capacity and producer ordinal.
    virtual void set_numeric_history_snapshot_handler(std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)>) {}
    // Presentation requests complete current values; processing owns all history.
    virtual void request_numeric_snapshots() {}
    // Refresh one changed endpoint without re-querying unrelated subscribers.
    // Endpoints without selective resync retain their full-snapshot fallback.
    virtual void request_numeric_snapshot(const EndpointIdentity&) {request_numeric_snapshots();}
    // A routine presentation refresh may use the latest committed history.
    virtual void request_numeric_preview_snapshot(const EndpointIdentity& endpoint) {request_numeric_snapshot(endpoint);}
    // An unavailable profile means validation will be authoritative at Apply.
    virtual std::optional<SessionAdmissionLimits> admission_limits() const {return {};}
    // Synchronous query. A node view borrows the editor draft until return.
    virtual std::optional<EngineDiagnostic> check_node(SessionNodeView) const {return {};}
    virtual std::vector<AudioCaptureDevice> capture_devices(int,QString* error=nullptr) const {
        if(error)*error=QStringLiteral("Capture device discovery is unavailable for this session");
        return {};
    }
    // An empty ID follows the default endpoint of the requested capture kind.
    virtual std::optional<AudioCaptureDevice> capture_device(int kind,const QString& id,QString* error=nullptr) const {
        for(const auto& device:capture_devices(kind,error))
            if(id.isEmpty()?device.is_default:device.id==id)return device;
        return {};
    }
    virtual ~EnginePort() = default;
    virtual quint64 submit(EngineCommand command) = 0;
    virtual void set_snapshot_handler(std::function<void(EngineSnapshot)> handler) = 0;
    virtual void set_reply_handler(std::function<void(EngineReply)> handler) = 0;
    virtual EngineSnapshot snapshot() const = 0;
    virtual bool configure_network(QJsonObject config, QString *error = nullptr) = 0;
    virtual QString network_warning() const = 0;
    virtual void connect_remote() = 0;
    virtual void disconnect_remote() = 0;
};
// Empty host selects the local endpoint. Implementations are assembled by the app.
class EngineProvider {
public:
    virtual ~EngineProvider() = default;
    virtual std::unique_ptr<EnginePort> create(const QString &host, quint16 port) = 0;
};
} // namespace pipeline
