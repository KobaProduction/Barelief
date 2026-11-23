#pragma once
#include <graph_core/packet_stream.h>
#include <graph_core/processing_control.h>
#include <graph_core/frame.h>
#include <memory>

namespace graph_core::control_exchange {
inline constexpr std::uint32_t SchemaVersion=4;
enum class CodecId {Cbor,Protobuf};
enum class CommandId {Capabilities,State,Prepare,Apply,SetParameters,Start,Stop,Persist,Release};
enum class Error {None,Conflict,Validation,Unsupported,Limits,Busy,Expired,Foreign,Internal};
enum class Lifecycle {Empty,Prepared,Stopped,Running};
enum class SessionState {Disconnected,Negotiating,Ready,Failed};
enum class SessionError {None,InvalidConfiguration,Malformed,Unsupported,WrongDevice,ReadOnly,
    Busy,LimitExceeded,Timeout,Disconnected,Identity,Replay,Mapping,Codec,Transport};
struct Limits {
    std::size_t wire_bytes=0,arena_bytes=0,string_bytes=0,total_text_bytes=0,records=0,nodes=0,
        edges=0,ports=0,parameters=0,channels=0,capability_rows=0,extensions=0,extension_bytes=0,depth=0;
    frames::Limits frame{};
};
constexpr Limits desktop_limits() noexcept {
    return {524288,524288,256,131072,8192,128,256,2048,2048,16,256,64,4096,32,
        {16,800000,800000,65536,256,32768}};
}
constexpr Limits device_limits() noexcept {
    return {16384,16384,64,2048,128,10,16,32,32,2,4,8,128,32,
        {2,4096,32768,2048,64,256}};
}
struct Command {
    CommandId id=CommandId::State;
    // Borrowed only for send(), which encodes the request before returning.
    const domain::NumericProcessingGraph* graph=nullptr;
    const domain::ProcessingParameters* parameters=nullptr;
    std::string_view graph_id;
    std::uint64_t token=0,graph_revision=0;
    domain::NodeId node=-1;
    bool enabled=true;
};
struct Resources {std::uint64_t plan=0,payload=0,scratch=0,stack=0,peak=0;};
struct CapabilityRow {
    domain::ConfiguredProcessingNode combination;
    std::string kernel,backend;
    frames::ValueDomain values=frames::ValueDomain::FiniteOnly;
    Resources resources;
};
struct Capabilities {
    std::uint32_t control_version=SchemaVersion,data_version=7,codec_mask=3;
    std::span<const CapabilityRow> rows;
    Resources maximum;
};
struct Diagnostic {
    std::optional<domain::NodeId> node;
    std::optional<domain::PortId> port;
    std::optional<std::uint64_t> edge;
    std::string_view parameter;
    domain::ProcessingReason reason=domain::ProcessingReason::None;
    std::optional<domain::ProcessingError> category;
};
struct State {
    Lifecycle lifecycle=Lifecycle::Empty;
    bool run_intent=false;
    std::uint64_t revision=0,token=0;
    std::optional<domain::NumericProcessingGraph> applied;
    Resources resources;
};
struct Reply {
    CommandId command=CommandId::State;
    Error error=Error::None;
    Diagnostic diagnostic;
    State state;
    std::optional<Capabilities> capabilities;
};
struct Message {
    std::uint64_t client=0,session=0,epoch=0,request=0,expected_revision=0;
    std::uint64_t graph_revision=0,persisted_graph_revision=0;
    std::variant<Command,Reply> body;
};
struct SessionConfig {
    bool endpoint_authorized=false,allow_mutations=true;
    std::string device_identity;
    std::uint64_t client_identity=0;
    std::uint32_t codec_mask=3,schema_version=SchemaVersion;
    // Immutable capability descriptions and their referenced text outlive the session.
    const ProcessingCapabilities* application_capabilities=nullptr;
    const Capabilities* advertised_capabilities=nullptr;
    Limits codec_limits=desktop_limits();
    std::size_t peer_budget_bytes=2*1024*1024,storage_budget_bytes=8*1024*1024;
    std::size_t max_packet_bytes=65535,read_chunk_bytes=4096;
    frames::Status (*acquire_staging)(void*,std::size_t,std::span<std::byte>&) noexcept=nullptr;
    void (*release_staging)(void*) noexcept=nullptr;
    void* staging_context=nullptr;
    bool runtime_preflights_reply_envelope=false;
    std::uint64_t timeout_ms=5000;
};
using CommandCommitHandler=void (*)(const ProcessingReply&,void*);
// Reply views, including capability text, are valid for the callback.
using ReplyHandler=void (*)(const Message&,void*);
struct SessionStorageRequirements {
    std::size_t persistent_bytes=0,validation_scratch_bytes=0,external_staging_bytes=0;
};
enum class CodecStatus {Ok,Malformed,UnsupportedVersion,UnsupportedField,Limit,BufferTooSmall,
    InvalidArgument,Overflow,CodecFailure};
struct CodecResult {
    CodecStatus status=CodecStatus::Ok;
    std::size_t consumed=0,produced=0,required_wire=0,required_scratch=0,required_arena=0,required_text=0;
    explicit operator bool() const noexcept {return status==CodecStatus::Ok;}
};
CodecResult reply_envelope_fits(const domain::NumericProcessingGraph&,const Limits&,const Capabilities&);

class Session {
public:
    Session(SessionConfig,ControlClock&,ProcessingControlService* =nullptr);
    ~Session();
    Session(const Session&)=delete;
    Session& operator=(const Session&)=delete;
    static std::optional<SessionStorageRequirements> storage_requirements(const SessionConfig&) noexcept;
    frames::Status open(std::uint64_t nonce);
    frames::Status send(const Command&,std::uint64_t request,std::uint64_t expected_revision=0);
    frames::Status poll(ByteTransport&,std::int64_t device_pending_bytes=0);
    void reset() noexcept;
    void set_reply_handler(ReplyHandler,void* =nullptr) noexcept;
    void set_command_commit_handler(CommandCommitHandler,void* =nullptr) noexcept;
    void set_packet_handler(PacketHandler,void* =nullptr) noexcept;
    frames::Status send_packet(std::uint8_t,std::span<const std::uint8_t>);
    frames::Status discard_outbound_data() noexcept;
    frames::Status update_capabilities(const Capabilities*);
    SessionState state() const noexcept;
    SessionError error() const noexcept;
    bool allows_mutations() const noexcept;
    SessionIdentity identity() const noexcept;
    std::uint64_t nonce() const noexcept;
    std::size_t packet_payload_capacity() const noexcept;
    std::optional<CodecId> codec() const noexcept;
    std::size_t pending_bytes() const noexcept;
    std::size_t assembly_bytes() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
