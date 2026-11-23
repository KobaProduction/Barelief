#include <graph_core/control_exchange.h>
#include <control/detail/control_limits.h>
#include <control/numeric_control_session.h>
#include <control/numeric_processing_message_mapper.h>
#include <limits>
#include <new>

namespace graph_core::control_exchange {
namespace {
namespace wire=bdsp_protocol::numeric_control;
namespace mapper=control::numeric;
static_assert(SchemaVersion==wire::SchemaVersion);

using control::detail::wire_limits;
template<class To,class From> To resources(const From& value) noexcept {
    return {value.plan,value.payload,value.scratch,value.stack,value.peak};
}
CodecResult codec_result(const wire::Result& value) noexcept {
    return {CodecStatus(value.status),value.consumed,value.produced,value.required_wire,
        value.required_scratch,value.required_arena,value.required_text};
}

struct CapabilityProjection {
    mapper::GraphProjection graph;
    std::vector<wire::CapabilityRow> rows;
    wire::Capabilities wire_value;
    void project_rows(const Capabilities& source) {
        rows.reserve(source.rows.size());
        for(std::size_t index=0;index<source.rows.size();++index) {
            const auto& row=source.rows[index];
            rows.push_back({graph.wire().nodes[index],row.kernel,row.backend,signal_contracts::ValueDomain(row.values),
                resources<wire::Resources>(row.resources)});
        }
    }
    wire::Result assign(const Capabilities& source,const wire::Limits& limits) {
        if(source.rows.size()>limits.capability_rows)return {wire::Status::Limit};
        if(!source.rows.empty()) {
            domain::NumericProcessingGraph content;
            content.graph_id="capabilities";
            content.nodes.reserve(source.rows.size());
            for(const auto& row:source.rows)content.nodes.push_back(row.combination);
            const auto result=graph.assign(content,limits);
            if(!result)return result;
            project_rows(source);
        }
        wire_value={source.control_version,source.data_version,source.codec_mask,rows,
            resources<wire::Resources>(source.maximum)};
        return {};
    }
};
bool account(std::size_t& total,std::size_t amount) noexcept {
    if(amount>SIZE_MAX-total)return false;
    total+=amount;
    return true;
}
std::optional<std::size_t> capability_storage(const SessionConfig& config) noexcept {
    const auto* caps=config.advertised_capabilities;
    if(!caps)return 0;
    const auto& limits=config.codec_limits;
    if(caps->rows.size()>limits.capability_rows || caps->rows.size()>limits.nodes)return {};
    const domain::ProcessingAdmissionLimits nodes{limits.nodes,limits.edges,limits.ports,limits.parameters,
        limits.string_bytes,limits.arena_bytes,frames::detail::wire_limits(limits.frame)};
    constexpr auto row_overhead=sizeof(wire::CapabilityRow)+sizeof(wire::Node)+sizeof(domain::ConfiguredProcessingNode)+
        4*sizeof(std::vector<std::byte>)+16*sizeof(void*);
    std::size_t persistent=sizeof(CapabilityProjection);
    for(const auto& row:caps->rows) {
        std::size_t owned=0;
        if(!processing_node_owned_bytes(row.combination,nodes,owned) ||
           !account(owned,row.kernel.size()) || !account(owned,row.backend.size()) || owned>SIZE_MAX/4 ||
           !account(persistent,owned*4) || !account(persistent,row_overhead))return {};
    }
    return persistent;
}
struct ReplyStorage {
    std::vector<CapabilityRow> rows;
    Message value;
    bool own_capabilities(const wire::Capabilities&,const wire::Limits&,Capabilities&);
    bool own_graph(const wire::Reply&,const wire::Limits&,Reply&);
    bool assign(const wire::Message&,const wire::Limits&);
};
bool ReplyStorage::own_capabilities(const wire::Capabilities& source,const wire::Limits& limits,Capabilities& out) {
    rows.reserve(source.rows.size());
    for(const auto& row:source.rows) {
        wire::Graph view;
        view.graph_id="capability";
        view.nodes=std::span(&row.combination,1);
        domain::NumericProcessingGraph owned;
        if(!mapper::own_graph(view,limits,owned))return false;
        rows.push_back({std::move(owned.nodes.front()),std::string(row.kernel),std::string(row.backend),frames::ValueDomain(row.values),
            resources<Resources>(row.resources)});
    }
    out={source.control_version,source.data_version,source.codec_mask,rows,resources<Resources>(source.maximum)};
    return true;
}
bool ReplyStorage::own_graph(const wire::Reply& source,const wire::Limits& limits,Reply& reply) {
    if(source.state.applied && !mapper::own_graph(*source.state.applied,limits,reply.state.applied.emplace()))
        return false;
    return !source.capabilities || own_capabilities(*source.capabilities,limits,reply.capabilities.emplace());
}
std::uint64_t revision(std::span<const std::uint8_t> bytes) noexcept {
    std::uint64_t value=0;
    for(unsigned index=0;index<8;++index)value|=std::uint64_t(bytes[index])<<(8*index);
    return value;
}
void reply_revisions(const wire::Message& source,Message& out) noexcept {
    for(const auto& extension:source.extensions) {
        if(extension.tag!=1024 || extension.bytes.size()!=16)continue;
        out.graph_revision=revision(extension.bytes.first(8));
        out.persisted_graph_revision=revision(extension.bytes.last(8));
        return;
    }
}
bool ReplyStorage::assign(const wire::Message& source,const wire::Limits& limits) {
    const auto* reply=std::get_if<wire::Reply>(&source.body);
    if(!reply)return false;
    value.client=source.client;value.session=source.session;value.epoch=source.epoch;
    value.request=source.request;value.expected_revision=source.expected_revision;
    reply_revisions(source,value);
    auto& out=value.body.emplace<Reply>();
    out.command=CommandId(reply->command);
    out.error=Error(reply->error);
    const auto& diagnostic=reply->diagnostic;
    out.diagnostic={diagnostic.node,diagnostic.port,diagnostic.edge,diagnostic.parameter,
        mapper::own_diagnostic_reason(diagnostic.reason),mapper::processing_diagnostic_category(source)};
    const auto& state=reply->state;
    out.state={Lifecycle(state.lifecycle),state.run_intent,state.revision,state.token,{},resources<Resources>(state.resources)};
    return own_graph(*reply,limits,out);
}

struct StagingProjection {
    explicit StagingProjection(const SessionConfig& config) noexcept
        :acquire(config.acquire_staging),release(config.release_staging),context(config.staging_context){}
    decltype(SessionConfig::acquire_staging) acquire;
    decltype(SessionConfig::release_staging) release;
    void* context;
    static signal_contracts::Status get(void* user,std::size_t bytes,std::span<std::byte>& out) noexcept {
        const auto& self=*static_cast<StagingProjection*>(user);
        return signal_contracts::Status(self.acquire(self.context,bytes,out));
    }
    static void put(void* user) noexcept {
        const auto& self=*static_cast<StagingProjection*>(user);
        self.release(self.context);
    }
};
mapper::SessionConfig wire_config(SessionConfig value,const wire::Capabilities* capability,StagingProjection& staging) {
    return {value.endpoint_authorized,value.allow_mutations,std::move(value.device_identity),value.client_identity,
        value.codec_mask,value.schema_version,value.application_capabilities,capability,wire_limits(value.codec_limits),
        value.peer_budget_bytes,value.storage_budget_bytes,value.max_packet_bytes,value.read_chunk_bytes,
        staging.acquire?StagingProjection::get:nullptr,staging.release?StagingProjection::put:nullptr,&staging,value.runtime_preflights_reply_envelope,value.timeout_ms};
}
struct CommandProjection {
    wire::Command value;
    mapper::GraphProjection graph;
    mapper::ParametersProjection parameters;
    wire::Result assign(const Command&,const wire::Limits&);
};
wire::Result CommandProjection::assign(const Command& source,const wire::Limits& limits) {
    value={wire::CommandId(source.id),{},{},source.graph_id,source.token,source.graph_revision,source.node,source.enabled};
    if(source.graph) {
        const auto assigned=graph.assign(*source.graph,limits);
        if(!assigned)return assigned;
        value.graph=graph.wire();
    }
    if(source.parameters) {
        const auto assigned=parameters.assign(*source.parameters,limits);
        if(!assigned)return assigned;
        value.parameters=parameters.wire;
    }
    return {};
}
frames::Status status(wire::Status status) noexcept {
    switch(status) {
    case wire::Status::Ok:return frames::Status::ok;
    case wire::Status::Limit:return frames::Status::exhausted;
    case wire::Status::BufferTooSmall:return frames::Status::buffer_too_small;
    case wire::Status::UnsupportedVersion:return frames::Status::unsupported_version;
    case wire::Status::Overflow:return frames::Status::overflow;
    default:return frames::Status::invalid_argument;
    }
}
}

struct Session::Impl {
    wire::Limits limits;
    StagingProjection staging;
    std::unique_ptr<CapabilityProjection> capability;
    std::unique_ptr<mapper::ControlSession> wire_session;
    ReplyHandler handler=nullptr;
    void* handler_context=nullptr;
    bool failed_mapping=false;
    bool callback_active=false;
    Impl(SessionConfig,ControlClock&,ProcessingControlService*);
    bool install_capabilities(const Capabilities*);
    bool prepare_capabilities(const Capabilities*,std::unique_ptr<CapabilityProjection>&);
    static void reply(const wire::Message&,void*);
    void notify(const wire::Message&);
};
bool Session::Impl::prepare_capabilities(const Capabilities* source,std::unique_ptr<CapabilityProjection>& out) {
    if(!source)return true;
    auto projection=std::make_unique<CapabilityProjection>();
    if(!projection->assign(*source,limits))return false;
    out=std::move(projection);
    return true;
}
Session::Impl::Impl(SessionConfig config,ControlClock& clock,ProcessingControlService* service)
    :limits(wire_limits(config.codec_limits)),staging(config) {
    const auto reserved=Session::storage_requirements(config);
    config.endpoint_authorized=config.endpoint_authorized && reserved && reserved->persistent_bytes<=config.storage_budget_bytes;
    if(config.endpoint_authorized && !prepare_capabilities(config.advertised_capabilities,capability))config.endpoint_authorized=false;
    wire_session=std::make_unique<mapper::ControlSession>(
        wire_config(std::move(config),capability?&capability->wire_value:nullptr,staging),clock,service);
    wire_session->set_reply_handler(Impl::reply,this);
}
bool Session::Impl::install_capabilities(const Capabilities* source) {
    std::unique_ptr<CapabilityProjection> next;
    if(!source || !prepare_capabilities(source,next))return false;
    if(wire_session->update_capabilities(&next->wire_value)!=Status::ok)return false;
    capability=std::move(next);
    return true;
}
void Session::Impl::notify(const wire::Message& message) {
    if(!handler)return;
    ReplyStorage storage;
    if(!storage.assign(message,limits)){failed_mapping=true;return;}
    callback_active=true;
    handler(storage.value,handler_context);
    callback_active=false;
}
void Session::Impl::reply(const wire::Message& message,void* owner) {
    auto& self=*static_cast<Impl*>(owner);
#if defined(__cpp_exceptions)
    try {
#endif
    self.notify(message);
#if defined(__cpp_exceptions)
    }catch(const std::bad_alloc&){self.failed_mapping=true;self.callback_active=false;}
#endif
}

CodecResult reply_envelope_fits(const domain::NumericProcessingGraph& graph,const Limits& limits,const Capabilities& caps) {
    CapabilityProjection projection;
    const auto bounds=wire_limits(limits);
    const auto result=projection.assign(caps,bounds);
    if(!result)return codec_result(result);
    return codec_result(mapper::reply_envelope_fits(graph,bounds,projection.wire_value));
}

Session::Session(SessionConfig config,ControlClock& clock,ProcessingControlService* service)
    :impl_(std::make_unique<Impl>(std::move(config),clock,service)){}
Session::~Session()=default;
std::optional<SessionStorageRequirements> Session::storage_requirements(const SessionConfig& config) noexcept {
#if defined(__cpp_exceptions)
    try {
#endif
    StagingProjection staging(config);
    const auto result=mapper::ControlSession::storage_requirements(wire_config(config,nullptr,staging));
    const auto projection=capability_storage(config);
    if(!result || !projection)return {};
    auto persistent=result->persistent_bytes;
    if(!account(persistent,sizeof(Impl)+sizeof(mapper::ControlSession)) || !account(persistent,*projection))return {};
    auto scratch=result->validation_scratch_bytes;
    if(!account(scratch,*projection))return {};
    return SessionStorageRequirements{persistent,scratch,result->external_staging_bytes};
#if defined(__cpp_exceptions)
    }catch(const std::bad_alloc&){return {};}
#endif
}
frames::Status Session::open(std::uint64_t nonce) {return frames::Status(impl_->wire_session->open(nonce));}
frames::Status Session::send(const Command& command,std::uint64_t request,std::uint64_t expected_revision) {
    if(impl_->callback_active)return frames::Status::invalid_argument;
    CommandProjection projection;
    const auto prepared=projection.assign(command,impl_->limits);
    return prepared?frames::Status(impl_->wire_session->send(projection.value,request,expected_revision)):status(prepared.status);
}
frames::Status Session::poll(ByteTransport& transport,std::int64_t pending) {
    if(impl_->failed_mapping)return frames::Status::malformed;
    const auto result=impl_->wire_session->poll(transport,pending);
    return impl_->failed_mapping?frames::Status::malformed:frames::Status(result);
}
void Session::reset() noexcept {
    if(impl_->callback_active)return;
    impl_->failed_mapping=false;
    impl_->wire_session->reset();
}
void Session::set_reply_handler(ReplyHandler handler,void* context) noexcept {
    if(impl_->callback_active)return;
    impl_->handler=handler;
    impl_->handler_context=context;
}
void Session::set_command_commit_handler(CommandCommitHandler handler,void* context) noexcept {
    impl_->wire_session->set_command_commit_handler(handler,context);
}
void Session::set_packet_handler(PacketHandler handler,void* context) noexcept {
    impl_->wire_session->set_platform_packet_handler(handler,context);
}
frames::Status Session::send_packet(std::uint8_t id,std::span<const std::uint8_t> bytes) {
    return frames::Status(impl_->wire_session->send_packet(id,bytes));
}
frames::Status Session::discard_outbound_data() noexcept {return frames::Status(impl_->wire_session->discard_outbound_data());}
frames::Status Session::update_capabilities(const Capabilities* value) {
    return impl_->install_capabilities(value)?frames::Status::ok:frames::Status::invalid_argument;
}
SessionState Session::state() const noexcept {
    return impl_->failed_mapping?SessionState::Failed:SessionState(impl_->wire_session->state());
}
SessionError Session::error() const noexcept {
    return impl_->failed_mapping?SessionError::Mapping:SessionError(impl_->wire_session->error());
}
bool Session::allows_mutations() const noexcept {return !impl_->failed_mapping && impl_->wire_session->allows_mutations();}
SessionIdentity Session::identity() const noexcept {return impl_->wire_session->identity();}
std::uint64_t Session::nonce() const noexcept {return impl_->wire_session->nonce();}
std::size_t Session::packet_payload_capacity() const noexcept {return impl_->wire_session->packet_payload_capacity();}
std::optional<CodecId> Session::codec() const noexcept {
    const auto codec=impl_->wire_session->codec();
    return codec?std::optional(CodecId(*codec)):std::nullopt;
}
std::size_t Session::pending_bytes() const noexcept {return impl_->wire_session->pending_bytes();}
std::size_t Session::assembly_bytes() const noexcept {return impl_->wire_session->assembly_bytes();}
}
