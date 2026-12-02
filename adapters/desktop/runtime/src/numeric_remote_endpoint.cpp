#include <pipeline/graph_editor_access.h>
#include <control/numeric_remote_endpoint.h>
#include <control/numeric_remote_support.h>
#include <QTimer>
#include <QRandomGenerator>
#include <QJsonArray>
#include <optional>
#include <QPointer>

namespace pipeline {
using namespace remote_numeric;
struct NumericRemoteEndpoint::Impl {
    NumericRemoteEndpoint& owner;QString host,device="numeric-desktop",warning;quint16 port=0;
    std::optional<desktop::SerialEndpoint> serial_endpoint;
    QTcpSocket socket;std::unique_ptr<desktop::QtTcpByteTransport> tcp;
    std::unique_ptr<desktop::QtSerialByteTransport> serial;
    QTimer timer;Clock clock;std::unique_ptr<nc::Session> control;
    CodecStorage codec;std::shared_ptr<ArenaBudget> arena_budget=std::make_shared<ArenaBudget>();std::shared_ptr<Arena> arena,staged_arena;
    EngineSnapshot state;domain::NumericProcessingGraph graph;
    std::function<void(EngineSnapshot)> snapshot_handler;std::function<void(EngineReply)> reply_handler;
    std::function<void(DeliveredNumericFrame)> frame_handler;
    std::function<void(DeliveredNumericHistoryRow)> history_handler;
    std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> history_snapshot_handler;
    struct HistorySnapshot {DeliveredNumericFrame frame;std::uint64_t ordinal,filled_count;};
    using Received=std::variant<DeliveredNumericFrame,DeliveredNumericHistoryRow,HistorySnapshot>;
    std::vector<EndpointIdentity> desired;std::deque<Binding> bindings;
    bool desired_explicit=false,data_selection_sent=false;
    QString binding_warning;
    std::optional<nd::ClearSelection> clear_selection;
    std::uint64_t clear_deadline=0,clear_retry_at=0;
    struct Ingress {EndpointIdentity endpoint;DeliveredNumericFrame frame;std::optional<std::uint64_t> history_ordinal;std::uint64_t filled_count=0;};
    std::deque<Ingress> ingress;
    std::deque<Received> received;
    struct Work {quint64 id;EngineCommand command;};std::deque<Work> work;
    std::optional<Work> active;
    struct PublicPreparation {std::uint64_t token;std::string graph;};
    std::optional<PublicPreparation> public_preparation;
    std::optional<SessionResources> probe_resources;
    struct Query {EndpointIdentity endpoint;std::uint64_t request;bool sent=false;};std::deque<Query> queries;
    bool cold_snapshot=false,cold_selected=false;std::uint64_t cold_started=0,next_query=1;
    DeliveryLosses receive_losses,ingress_losses;
    bool discard_data=false;
    std::optional<nc::Command> unsent;std::uint64_t unsent_expected=0,unsent_request=0;
    std::optional<nc::Command> last_cold_command,cold_retry;
    std::uint64_t cold_expected=0,cold_request=0,cold_retry_at=0,cold_deadline=0;
    std::uint64_t nonce=0,next_request=1,next_public=1,waiting=0,token=0,next_binding=1,sequence=0,received_sequence=0,last_state=0,snapshot_generation=0;
    std::uint64_t selection_generation=0;
    std::uint64_t snapshot_handler_generation=0,reply_handler_generation=0,frame_handler_generation=0,history_handler_generation=0;
    nc::CommandId phase=nc::CommandId::Capabilities;
    bool connected=false,pumping=false,retiring=false,capabilities=false,bootstrapped=false,rebind=false,apply_next=false,release_next=false;
    Impl(NumericRemoteEndpoint& q):owner(q) {
        timer.setInterval(5);QObject::connect(&timer,&QTimer::timeout,&owner,[this]{pump();});
        QObject::connect(&socket,&QTcpSocket::connected,&owner,[this]{start();});
        QObject::connect(&socket,&QTcpSocket::disconnected,&owner,[this]{
            if(socket.state()==QAbstractSocket::UnconnectedState)retire(QStringLiteral("Remote disconnected"));
        },Qt::QueuedConnection);
        QObject::connect(&socket,&QTcpSocket::readyRead,&owner,[this]{pump();});
        QObject::connect(&socket,&QTcpSocket::errorOccurred,&owner,[this](auto){
            if(socket.state()==QAbstractSocket::UnconnectedState)retire(socket.errorString());
        },Qt::QueuedConnection);
    }
    void emit_reply(EngineReply reply) {
        QMetaObject::invokeMethod(&owner,[this,reply=std::move(reply),generation=snapshot_generation,handler_generation=reply_handler_generation]() mutable {
            if(handler_generation!=reply_handler_generation)return;
            if(generation!=snapshot_generation) {
                reply.accepted=false;reply.error=QStringLiteral("Remote session retired after command");reply.numeric_diagnostic.reset();reply.snapshot=state;
                reply.prepared_token=0;reply.preparation_resources.reset();
            } else reply.snapshot=state;
            if(reply_handler)reply_handler(std::move(reply));
        },Qt::QueuedConnection);
    }
    void emit_snapshot() {
        QMetaObject::invokeMethod(&owner,[this,generation=snapshot_generation,handler_generation=snapshot_handler_generation] {
            if(generation==snapshot_generation&&handler_generation==snapshot_handler_generation&&snapshot_handler)snapshot_handler(state);
        },Qt::QueuedConnection);
    }
    void finish(bool accepted,QString error={},std::optional<EngineDiagnostic> diagnostic={},std::uint64_t prepared_token=0) {
        cold_retry.reset();last_cold_command.reset();cold_deadline=0;
        if(active)emit_reply({active->id,accepted,std::move(error),state,std::move(diagnostic),prepared_token,
            accepted?probe_resources:std::nullopt});
        active.reset();apply_next=release_next=false;probe_resources.reset();
        cold_snapshot=cold_selected=false;queries.clear();
    }
    void retire_selection(bool retire_ingress=true) {
        bindings.clear();staged_arena.reset();received.clear();
        clear_selection.reset();
        if(retire_ingress){ingress.clear();ingress_losses.clear();}
        receive_losses.clear();queries.clear();cold_selected=false;
    }
    void fence() {retire_selection();codec.reset();discard_data=true;}
    void retire(QString error={}) {
        if(retiring)return;retiring=true;
        auto retired_bindings=std::move(bindings);
        retire_transport();
        if(!notify_retired_bindings(retired_bindings))return;
        retire_snapshot(std::move(error));
        retiring=false;
    }
    void retire_transport() {
        timer.stop();connected=false;fence();unsent.reset();waiting=0;capabilities=bootstrapped=rebind=false;
        arena.reset();
        if(control)control->reset();control.reset();
    }
    void notify_retired_binding(const Binding& binding,const std::function<void(DeliveredNumericFrame)>& on_frame,const std::function<void(DeliveredNumericHistoryRow)>& on_history,
        std::uint64_t frame_generation,std::uint64_t history_generation) {
            const auto contract=FrameLeaseAccess::contract(binding.context->contract);const auto* history=std::get_if<frames::NumericContract>(&contract);
            DeliveredNumericFrame unavailable{binding.context,{state.graph_revision,state.epoch},{},SessionStatus::unavailable};
            if(history&&binding.ring) {
                DeliveredNumericHistoryRow marker;marker.compact=std::move(unavailable);marker.event=NumericHistoryEvent::Unavailable;
                marker.capacity=history->shape.extents[0].maximum;if(on_history && history_generation==history_handler_generation)on_history(std::move(marker));
            } else if(on_frame && frame_generation==frame_handler_generation)on_frame(std::move(unavailable));
    }
    bool notify_retired_bindings(const std::deque<Binding>& retired_bindings) {
        QPointer<NumericRemoteEndpoint> lifetime(&owner);
        const auto on_frame=frame_handler;const auto on_history=history_handler;
        const auto frame_generation=frame_handler_generation,history_generation=history_handler_generation;
        for(const auto& binding:retired_bindings) {
            notify_retired_binding(binding,on_frame,on_history,frame_generation,history_generation);
            if(!lifetime)return false;
        }
        return true;
    }
    void reset_snapshot_state() {
        auto diagnostics=std::move(state.diagnostics);
        ++snapshot_generation;
        graph={};state={};state.diagnostics=std::move(diagnostics);
        token=0;nonce=0;public_preparation.reset();
    }
    void reject_pending_work(const QString& error) {
        while(!work.empty()) {
            auto pending=std::move(work.front());work.pop_front();
            emit_reply({pending.id,false,error,state});
        }
    }
    void retire_snapshot(QString error) {
        reset_snapshot_state();
        state.statuses[QStringLiteral("analyzer")]={State::Stopped,error,0};
        emit_snapshot();
        if(active)finish(false,error);
        reject_pending_work(error);
        if(!error.isEmpty())warning=std::move(error);
    }
    void initialize_remote_control() {
        auto config=desktop_session_config();
        config.endpoint_authorized=true;config.device_identity=device.toStdString();config.codec_limits=control_limits();
        control=std::make_unique<nc::Session>(config,clock);
        bind_control_handlers();
    }
    void reset_session_identity() {
        nonce=QRandomGenerator::global()->generate64();if(!nonce)nonce=1;
        next_request=1;next_binding=1;selection_generation=0;sequence=received_sequence=0;last_state=0;connected=true;
        data_selection_sent=false;binding_warning.clear();
    }
    void start() {
        if(control)retire();fence();warning.clear();state.diagnostics={};
        ++snapshot_generation;
        initialize_remote_control();
        reset_session_identity();
        if(control->open(nonce)!=Status::ok){retire(QStringLiteral("CONTROL2 negotiation failed"));return;}
        timer.start();
    }
    void bind_control_handlers() {
        control->set_reply_handler([](const nc::Message& message,void* context){static_cast<Impl*>(context)->reply(message);},this);
        control->set_packet_handler([](graph_core::PacketView packet,void* context){static_cast<Impl*>(context)->packet(packet);},this);
    }
    void finish_rejected(const nc::Reply& reply) {
        std::optional<EngineDiagnostic> diagnostic;
        const auto category=reply.diagnostic.category;
        if(category || reply.diagnostic.reason!=domain::ProcessingReason::None) {
            domain::ProcessingDiagnostic value;
            value.error=category.value_or(domain::ProcessingError::InvalidParameters);
            value.node=reply.diagnostic.node.value_or(-1);
            value.port=reply.diagnostic.port.value_or(0);
            if(reply.diagnostic.edge && *reply.diagnostic.edge<=std::numeric_limits<std::size_t>::max())
                value.edge=std::size_t(*reply.diagnostic.edge);
            value.reason=reply.diagnostic.reason;value.parameter=reply.diagnostic.parameter;
            diagnostic=own_diagnostic(value);
        }
        finish(false,QStringLiteral("Remote control rejected (%1)").arg(int(reply.error)),std::move(diagnostic));
    }

    void accept_reply_graph(const nc::Reply& value) {
        if(value.state.applied) {
            graph=*value.state.applied;
            state.processing=make_graph_submission(graph).definition;
        } else {graph={};state.processing={};}
    }
    void accept_capabilities_reply(const nc::Reply& value) {
        const auto* r=&value;
        const bool previously_ready=bootstrapped && capabilities;
            capabilities=r->error==nc::Error::None&&r->capabilities&&r->capabilities->control_version==nc::SchemaVersion&&
                r->capabilities->data_version==nd::PayloadVersion&&(r->capabilities->codec_mask&3);
            if(capabilities){
                const auto& limits=r->capabilities->maximum;
                SessionCapabilities profile{false,limits.plan,limits.payload,limits.scratch,limits.stack,limits.peak};
                profile.prepare_available=control->allows_mutations();
                profile.advertised_combinations=application_capability_rows(r->capabilities->rows);
                state.capabilities=std::move(profile);
            } else {
                state.capabilities.reset();warning=QStringLiteral("Remote numeric CONTROL2/DATA4 unsupported");
            }
            bootstrapped=true;
            if(previously_ready!=capabilities)rebind=true;
    }
    void complete_active_command(const nc::Reply& value) {
        if(phase==nc::CommandId::Prepare){complete_preparation(value.state);return;}
        if(phase==nc::CommandId::Apply || phase==nc::CommandId::Release)public_preparation.reset();
        finish(true);
    }
    void complete_preparation(const nc::State& prepared) {
        token=prepared.token;
        if(!token){finish(false,QStringLiteral("Missing preparation token"));return;}
        if(active->command.kind==EngineCommand::ApplyGraph){apply_next=true;return;}
        probe_resources=application_resources(prepared.resources);
        if(active->command.kind==EngineCommand::ValidateGraph){release_next=true;return;}
        public_preparation=PublicPreparation{token,std::string(active->command.processing.definition.id())};
        finish(true,{},std::nullopt,token);
    }
    void begin_cold_snapshot() {
        cold_snapshot=true;cold_started=clock.now_ms();
        cold_selected=false;state.numeric_frames.clear();
    }
    void complete_capabilities(const nc::Reply& reply) {
        accept_capabilities_reply(reply);emit_snapshot();
        if(active)finish(capabilities,capabilities?QString{}:warning);
    }
    void complete_control_reply(const nc::Reply& reply) {
        if(phase==nc::CommandId::Capabilities) {complete_capabilities(reply);return;}
        if(!active)return;
        if(schedule_cold_retry(reply))return;
        if(reply.error!=nc::Error::None) {finish_rejected(reply);return;}
        if(phase==nc::CommandId::State && active->command.kind==EngineCommand::Snapshot) {
            begin_cold_snapshot();return;
        }
        complete_active_command(reply);
    }
    bool schedule_cold_retry(const nc::Reply& reply) {
        if(reply.error!=nc::Error::Busy || !last_cold_command || clock.now_ms()>=cold_deadline)return false;
        cold_retry=std::move(last_cold_command);
        cold_retry_at=clock.now_ms()+10;
        return true;
    }
    void update_reply_state(const nc::Message& m,const nc::Reply& value) {
        const auto* r=&value;
        state.epoch=m.epoch;state.revision=r->state.revision;state.graph_revision=m.graph_revision;
        state.statuses[QStringLiteral("analyzer")]={r->state.run_intent?State::Running:State::Stopped,{},state.revision};
        if(public_preparation && value.state.token!=public_preparation->token)public_preparation.reset();
    }
    void reply(const nc::Message& m) {
        if(m.request!=waiting)return;waiting=0;
        const auto* r=std::get_if<nc::Reply>(&m.body);if(!r)return;
        // Both replies carry current applied graph/state. Pace observation from
        // completion so initial DATA binding gets a turn after either snapshot.
        if(phase==nc::CommandId::Capabilities || phase==nc::CommandId::State)last_state=clock.now_ms();
        apply_graph_reply(m,*r);
    }
    void apply_graph_reply(const nc::Message& m,const nc::Reply& reply) {
        const auto previous=state.graph_revision;
        const auto previous_epoch=state.epoch;
        update_reply_state(m,reply);
        const bool changed=previous!=state.graph_revision || previous_epoch!=state.epoch;
        if(changed || (!state.processing && reply.state.applied))accept_reply_graph(reply);
        if(changed) {fence();rebind=true;}
        emit_snapshot();
        complete_control_reply(reply);
    }
    bool send(nc::Command command,std::uint64_t expected,std::uint64_t retry_request=0) {
        const auto request=retry_request?retry_request:next_request;
        auto result=control->send(command,request,expected);
        if(result==Status::would_block){remember_unsent(command,expected,retry_request);return false;}
        if(result!=Status::ok) {warning=QStringLiteral("Remote CONTROL2 send failed");finish(false,warning);return false;}
        remember_sent(command,expected,request);
        if(!retry_request)++next_request;
        return true;
    }
    void remember_unsent(const nc::Command& command,std::uint64_t expected,std::uint64_t retry_request) {
        unsent=command;
        unsent_expected=expected;
        unsent_request=retry_request;
    }
    void remember_sent(const nc::Command& command,std::uint64_t expected,std::uint64_t request) {
        if(active && (command.id==nc::CommandId::Prepare || command.id==nc::CommandId::Apply)){
            last_cold_command=command;cold_expected=expected;cold_request=command.id==nc::CommandId::Prepare?request:0;
        }else last_cold_command.reset();
        unsent.reset();
        waiting=request;
        phase=command.id;
    }
    void replace_bindings(const std::vector<EndpointIdentity>& selected,std::shared_ptr<Arena> next_arena) {
        std::deque<Binding> next;
        auto next_id=next_binding;
        if(selection_generation==UINT64_MAX){warning=QStringLiteral("Remote selection generation exhausted");return;}
        if(!prepare_bindings(selected,next_arena,next,next_id))return;
        retire_selection(false);++selection_generation;
        codec.assembler.reset();
        arena=std::move(next_arena);bindings=std::move(next);next_binding=next_id;
        if(bindings.empty() && data_selection_sent)begin_clear_selection();
    }
    void begin_clear_selection() {
        const auto identity=control->identity();
        clear_selection=nd::ClearSelection{nonce,identity.session,state.epoch,state.graph_revision,selection_generation};
        clear_deadline=clock.now_ms()+2000;clear_retry_at=0;
    }
    void preserve_ingress_bindings(std::vector<EndpointIdentity>& selected) const {
        for(const auto& item:ingress)
            if(std::find(selected.begin(),selected.end(),item.endpoint)==selected.end())selected.push_back(item.endpoint);
    }
    void select_bindings() {
        rebind=false;
        if(!capabilities)return;
        binding_warning.clear();
        auto selected=desired_explicit?desired:default_endpoints(graph);
        preserve_ingress_bindings(selected);
        if(selected.size()>MaxBindings){binding_warning=QStringLiteral("Too many remote numeric ports");return;}
        if(selected.empty()){replace_bindings(selected,{});return;}
        rebind_selected_endpoints(selected);
    }
    void rebind_selected_endpoints(const std::vector<EndpointIdentity>& selected) {
        auto next_arena=select_binding_arena(selected.size());
        if(!next_arena){
            binding_warning=QStringLiteral("Remote numeric retention budget exhausted");
            rebind=true;
            return;
        }
        replace_bindings(selected,std::move(next_arena));
    }
    std::shared_ptr<Arena> select_binding_arena(std::size_t count) {
        if(staged_arena && staged_arena->slot_count>=Arena::DeliveryReserve+count)return staged_arena;
        return Arena::prepare_rebind(nd::desktop_limits().frame,count,arena_budget,arena);
    }
    bool prepare_binding(const EndpointIdentity& endpoint,const domain::ProcessingPort& port,
                         const std::shared_ptr<Arena>& next_arena,std::uint64_t& next_id,Binding& binding) {
        if(next_id>UINT32_MAX){warning=QStringLiteral("Remote binding identifiers exhausted");return false;}
        if(make_binding(endpoint,port.contract,std::uint32_t(next_id),next_arena,binding)!=Status::ok) {
            warning=QStringLiteral("Remote numeric binding preparation refused");return false;
        }
        ++next_id;return true;
    }
    bool prepare_bindings(const std::vector<EndpointIdentity>& selected,const std::shared_ptr<Arena>& next_arena,
                          std::deque<Binding>& next,std::uint64_t& next_id) {
        for(const auto& e:selected) {
            const auto* p=find_port(graph,e);if(!p){binding_warning=QStringLiteral("Remote numeric port missing");continue;}
            if(std::any_of(next.begin(),next.end(),[&](const auto& b){return b.context->endpoint==e;}))continue;
            Binding binding;
            if(!prepare_binding(e,*p,next_arena,next_id,binding))return false;
            next.push_back(std::move(binding));
        }
        return true;
    }
    void dispatch_data_message(std::uint8_t id,nd::Message& m) {
        auto found=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.context->endpoint==endpoint(m.endpoint);});
        if(found==bindings.end())return;
        if(id==nd::AckId){accept_ack(m,*found);return;}
        if(desired_explicit && std::find(desired.begin(),desired.end(),found->context->endpoint)==desired.end())return;
        if(!found->acknowledged||!m.delivery.delivery_sequence||m.delivery.delivery_sequence<=received_sequence)return;
        if(m.delivery.request)receive_snapshot(m,*found);
        else receive_delivery(m,*found);
    }
    bool decode_data_message(std::uint8_t id,std::span<const std::uint8_t> bytes,nd::Message& m) {
        const auto identity=control->identity();
        const auto decoded=codec.decode(bytes,m,codec.reference_context(bindings,nonce,identity.session,state.graph_revision));
        if(decoded!=Status::ok) {
            // The old encoded delivery precedes the new ACK on the same stream.
            // Its retired reference is expected while the selection is pending.
            if(id!=nd::AckId && std::any_of(bindings.begin(),bindings.end(),[](const auto& binding){return !binding.acknowledged;}))return false;
            warning=QStringLiteral("Remote numeric decode refused: status=%1").arg(int(decoded));return false;
        }
        if(m.delivery.nonce!=nonce||m.delivery.session!=identity.session||m.delivery.revision!=state.graph_revision||m.delivery.delivery_epoch!=state.epoch||
           (id!=nd::AckId&&m.delivery.delivery_generation!=m.frame.stamp.generation))return false;
        return true;
    }
    void packet(graph_core::PacketView p) {
        if(!capabilities||!control)return;
        if(p.id==nd::ClearSelectionAckId)accept_clear_selection_ack(p.payload);
        else if(!bindings.empty())numeric_packet(p);
    }
    void numeric_packet(graph_core::PacketView p) {
        auto bytes=p.payload;
        if(p.id==nd::FragmentId) {if(codec.assembler.accept(bytes,bytes)!=frames::Status::ok||bytes.empty())return;}
        else if(p.id!=nd::AckId&&p.id!=nd::EventsId&&p.id!=nd::SnapshotId)return;
        nd::Message m;if(!decode_data_message(p.id,bytes,m))return;
        dispatch_data_message(p.id,m);
    }
    void accept_clear_selection_ack(std::span<const std::uint8_t> bytes) {
        const auto received=nd::decode_clear_selection(bytes);
        if(!clear_selection || received!=clear_selection)return;
        clear_selection.reset();data_selection_sent=false;
    }
    void accept_ack(const nd::Message& m,Binding& binding) {
        if(m.kind==nd::Kind::Unavailable&&!m.frame.stamp.available&&m.delivery.delivery_sequence==1&&
           m.delivery.delivery_generation==selection_generation&&!m.frame.stamp.generation&&m.delivery.request==binding.id&&m.frame.stamp.stream_id==binding.stream&&
           frames::same_contract(m.contract,frames::describe(binding.wire_owner)))binding.acknowledged=true;
    }
    template<class T>
    void enqueue_received(T&& value,DeliveredNumericFrame& frame) {
        using Event=std::decay_t<T>;
        constexpr auto capacity=std::is_same_v<Event,DeliveredNumericFrame>?OrdinaryQueueSize:QueueSize;
        const auto same_kind=[](const Received& entry){return std::holds_alternative<Event>(entry);};
        const auto& endpoint=frame.context->endpoint;
        if(std::count_if(received.begin(),received.end(),same_kind)>=capacity){
            receive_losses.insert(endpoint);warning=QStringLiteral("Remote numeric delivery mailbox overflow");return;
        }
        if(receive_losses.erase(endpoint) && frame.frame)frame.frame=frame.frame.with_discontinuity();
        received.emplace_back(std::move(value));
    }
    void enqueue_snapshot(const nd::Message& m,const DeliveredNumericFrame& retained) {
        if(m.kind==nd::Kind::Frame || (m.kind==nd::Kind::Unavailable && !m.history.capacity)){
            auto ordinary=retained;
            enqueue_received(std::move(ordinary),ordinary);
        }else if(history_snapshot_handler){
            HistorySnapshot history{retained,m.history.ordinal,m.history.filled};
            enqueue_received(std::move(history),history.frame);
        }
    }
    void receive_snapshot(nd::Message& m,Binding& binding) {
        auto query=std::find_if(queries.begin(),queries.end(),[&](const auto& pending){
            return pending.sent&&pending.request==m.delivery.request&&pending.endpoint==binding.context->endpoint;});
        if(query==queries.end())return;
        DeliveredNumericFrame retained;if(retain_snapshot(m,binding,codec,arena,retained)!=Status::ok)return;
        binding.ring=m.history.capacity!=0;
        enqueue_snapshot(m,retained);
        received_sequence=m.delivery.delivery_sequence;
        state.numeric_frames.push_back(std::move(retained));queries.erase(query);
    }
    void receive_delivery(nd::Message& m,Binding& binding) {
        Queued retained;
        if(retain_delivery(m,binding,codec,arena,retained)!=Status::ok){
            receive_losses.insert(binding.context->endpoint);warning=QStringLiteral("Remote numeric delivery refused");return;}
        binding.ring=m.history.capacity!=0;
        received_sequence=m.delivery.delivery_sequence;
        if(auto* frame=std::get_if<DeliveredNumericFrame>(&retained))enqueue_received(std::move(*frame),*frame);
        else {
            auto& row=std::get<DeliveredNumericHistoryRow>(retained);
            enqueue_received(std::move(row),row.compact);
        }
    }
    void discard_outbound_if_ready() {
        if(discard_data&&control->state()==nc::SessionState::Ready)
            discard_data=control->discard_outbound_data()==Status::would_block;
    }
    void pump() {
        if(pumping||!connected||!control)return;pumping=true;
        QPointer<NumericRemoteEndpoint> lifetime(&owner);
        if(!poll_control())return;
        discard_outbound_if_ready();
        if(!drain_received(lifetime))return;
        if(control->state()!=nc::SessionState::Ready||waiting){pumping=false;return;}
        process_ready();
        if(lifetime)pumping=false;
    }
    bool poll_control() {
        auto* transport=serial?static_cast<graph_core::ByteTransport*>(serial.get()):tcp.get();
        const auto pending=serial?serial->device().bytesToWrite():socket.bytesToWrite();
        const auto result=control->poll(*transport,pending);
        if(result==Status::ok||result==Status::would_block)return true;
        const QJsonObject diagnostic{{"session_state",int(control->state())},{"session_error",int(control->error())},
                {"status",int(result)},{"command",int(phase)},{"request",QString::number(waiting)},
                {"wire_pending",QString::number(control->pending_bytes())},{"assembly_bytes",QString::number(control->assembly_bytes())},
                {"device_pending",QString::number(pending)},{"receive_buffered",QString::number(serial?serial->device().bytesAvailable():socket.bytesAvailable())}};
        const auto timeout=control->error()==nc::SessionError::Timeout;
        state.diagnostics["control_failure"]=diagnostic;
        pumping=false;retire(timeout?QStringLiteral("Remote control timed out"):QStringLiteral("Remote session failed"));
        return false;
    }
    void dispatch_received(DeliveredNumericFrame value) {
        if(frame_handler)frame_handler(std::move(value));
    }
    void dispatch_received(DeliveredNumericHistoryRow value) {
        if(history_handler)history_handler(std::move(value));
    }
    void dispatch_received(HistorySnapshot value) {
        if(value.frame.delivery.epoch==state.epoch && value.frame.delivery.graph_revision==state.graph_revision && history_snapshot_handler)
            history_snapshot_handler(std::move(value.frame),value.ordinal,value.filled_count);
    }
    bool drain_received(QPointer<NumericRemoteEndpoint> lifetime) {
        while(!received.empty()) {
            auto value=std::move(received.front());received.pop_front();
            std::visit([this](auto&& event){dispatch_received(std::move(event));},std::move(value));
            if(!lifetime)return false;
            if(!control||!connected){pumping=false;return false;}
        }
        return true;
    }
    void clear_history_snapshots() {
        std::erase_if(received,[](const Received& value){return std::holds_alternative<HistorySnapshot>(value);});
    }
    void send_capabilities_request() {
        nc::Command c;c.id=nc::CommandId::Capabilities;send(c,state.revision);
    }
    void send_prepared_apply() {
        nc::Command c;c.id=nc::CommandId::Apply;c.token=token;c.graph_id=active->command.processing.definition.id();send(c,state.revision);
    }
    void send_validation_release() {
        nc::Command c;c.id=nc::CommandId::Release;c.token=token;send(c,state.revision);
    }
    void send_periodic_state() {
            nc::Command command;command.id=nc::CommandId::State;
            if(send(command,state.revision))last_state=clock.now_ms();
    }
    bool process_control_work() {
        if(cold_retry){send_cold_retry();return true;}
        if(unsent) {auto command=*unsent;send(command,unsent_expected,unsent_request);}
        else if(!bootstrapped)send_capabilities_request();
        else if(active && release_next)send_validation_release();
        else if(active && apply_next)send_prepared_apply();
        else return false;
        return true;
    }
    void send_cold_retry() {
        const auto now=clock.now_ms();
        if(now>=cold_deadline){finish(false,QStringLiteral("Remote cold preparation remained busy"));return;}
        if(now<cold_retry_at)return;
        auto retry=std::move(*cold_retry);cold_retry.reset();send(std::move(retry),cold_expected,cold_request);
    }
    void process_ready() {
        if(process_control_work())return;
        if(!active && !work.empty())start_work();
        else if(!active && clock.now_ms()-last_state>=500)send_periodic_state();
        else if(capabilities)schedule_data();
    }
    static bool has_routing_adapter(const QJsonObject& graph) {
        const auto nodes=graph.value("nodes").toArray();
        for(const auto& value:nodes) {
            const auto node=value.toObject();
            for(const auto& adapter:{node.value("adapter"),node.value("internal-data").toObject().value("adapter")})
                if(!adapter.isUndefined()&&(!adapter.isObject()||!adapter.toObject().isEmpty()))return true;
        }
        return false;
    }
    QString preparation_error() const {
        const auto& processing=active->command.processing;
        if(!state.capabilities || !state.capabilities->prepare_available)return QStringLiteral("Remote preparation unavailable");
        if(public_preparation)return QStringLiteral("A preparation is already pending");
        if(has_routing_adapter(processing.node_adapters))return QStringLiteral("Remote adapter routing configuration is not supported by CONTROL2");
        if(active->command.expected_revision!=std::numeric_limits<quint64>::max() &&
           active->command.expected_revision!=state.graph_revision)return QStringLiteral("Graph revision conflict");
        if(!processing.definition)return QStringLiteral("Missing processing graph");
        return {};
    }
    bool prepare_work_graph(nc::Command& command) {
        const auto error=preparation_error();
        if(!error.isEmpty()){finish(false,error);return false;}
        command.id=nc::CommandId::Prepare;
        command.graph=CoreGraphAccess::definition(active->command.processing.definition);
        return true;
    }
    bool select_public_preparation(nc::Command& command) {
        const auto& request=active->command;
        if(!public_preparation || public_preparation->token!=request.prepared_token || state.epoch!=request.prepared_epoch){
            finish(false,QStringLiteral("Preparation unavailable"));return false;}
        if(request.expected_revision!=std::numeric_limits<quint64>::max() && request.expected_revision!=state.graph_revision){
            finish(false,QStringLiteral("Graph revision conflict"));return false;
        }
        command.id=request.kind==EngineCommand::ApplyPrepared?nc::CommandId::Apply:nc::CommandId::Release;
        command.token=request.prepared_token;
        if(command.id==nc::CommandId::Apply)command.graph_id=public_preparation->graph;
        return true;
    }
    bool complete_local_work() {
        if(active->command.kind==EngineCommand::Subscribe){rebind=true;finish(true);}
        else finish(false,QStringLiteral("Remote canonical command unsupported"));
        return false;
    }
    bool select_graph_command(nc::Command& command) {
        switch(active->command.kind) {
        case EngineCommand::ApplyGraph:case EngineCommand::ValidateGraph:case EngineCommand::PrepareGraph:
            return prepare_work_graph(command);
        case EngineCommand::ApplyPrepared:case EngineCommand::ReleasePrepared:
            return select_public_preparation(command);
        default:return complete_local_work();
        }
    }
    bool select_work_command(nc::Command& command) {
        const auto kind=active->command.kind;
        if(kind==EngineCommand::Snapshot)command.id=nc::CommandId::State;
        else if(kind==EngineCommand::Capabilities)command.id=nc::CommandId::Capabilities;
        else return select_graph_command(command);
        return true;
    }
    void start_work() {
        active=std::move(work.front());work.pop_front();
        cold_deadline=clock.now_ms()+30000;
        nc::Command command;
        const auto expected=state.revision;
        if(select_work_command(command))send(command,expected);
    }
    bool transmit_subscription(Binding& binding,std::uint64_t now) {
        auto* unbound=&binding;
        auto message=handshake(*unbound,nonce,control->identity().session,state.graph_revision,state.epoch);
        message.delivery.delivery_generation=selection_generation;
        if(codec.encode(message,nd::SubscribeId)==Status::ok){
            data_selection_sent=true;
            unbound->sent=true;unbound->sent_at=now;codec.flush(*control);}
        return true;
    }
    bool schedule_binding() {
        auto pending=std::find_if(bindings.begin(),bindings.end(),[](const auto& binding){return !binding.acknowledged&&binding.sent;});
        auto unbound=bindings.end();const auto now=clock.now_ms();
        if(pending!=bindings.end()) {
            if(now-pending->sent_at>=500)unbound=pending;
        } else unbound=std::find_if(bindings.begin(),bindings.end(),[](const auto& binding){return !binding.acknowledged&&!binding.sent;});
        if(unbound==bindings.end())return false;
        return transmit_subscription(*unbound,now);
    }
    void select_cold_queries() {
        if(cold_selected||!std::all_of(bindings.begin(),bindings.end(),[](const auto& binding){return binding.acknowledged;}))return;
        for(const auto& binding:bindings) {
            const auto& selected=active->command.snapshot_endpoints;
            if(!selected.empty()&&std::find(selected.begin(),selected.end(),binding.context->endpoint)==selected.end())continue;
            const auto contract=FrameLeaseAccess::contract(binding.context->contract);
            const auto* history=std::get_if<frames::NumericContract>(&contract);
            if(history&&snapshot_shape(*history))
                queries.push_back({binding.context->endpoint,next_query++,false});
        }
        cold_selected=true;
    }
    void send_cold_query() {
        auto query=std::find_if(queries.begin(),queries.end(),[](const auto& item){return !item.sent;});
        if(query==queries.end())return;
        auto binding=std::find_if(bindings.begin(),bindings.end(),[&](const auto& item){return item.context->endpoint==query->endpoint;});
        if(binding==bindings.end())return;
        auto message=handshake(*binding,nonce,control->identity().session,state.graph_revision,state.epoch);
        message.kind=nd::Kind::Query;
        message.history.capacity=std::get<frames::NumericContract>(message.contract).shape.extents[0].maximum;
        message.frame.stamp.available=true;message.delivery.request=query->request;message.delivery.delivery_sequence=++sequence;
        if(codec.encode(message,nd::QueryId)==Status::ok){query->sent=true;codec.flush(*control);}
    }
    void schedule_cold_snapshot() {
        select_cold_queries();
        if(queries.size()>QueueSize){finish(false,QStringLiteral("Cold snapshot query exceeds bounded queue"));return;}
        if(cold_selected&&queries.empty()){finish(true);return;}
        if(clock.now_ms()-cold_started>=5000){finish(false,QStringLiteral("Cold history snapshot timeout"));return;}
        send_cold_query();
    }
    void send_ingress() {
        const auto& next=ingress.front();
        auto binding=std::find_if(bindings.begin(),bindings.end(),[&](const auto& value){return value.context->endpoint==next.endpoint;});
        if(binding==bindings.end()){rebind=true;return;}
        if(!binding->acknowledged)return;
        auto item=std::move(ingress.front());ingress.pop_front();
        const auto encoded=encode_ingress(item,*binding,++sequence);
        if(encoded==Status::ok)codec.flush(*control);
        else warning=QStringLiteral("Remote numeric ingress exceeds DATA4 contract or limits");
    }
    Status encode_ingress(Ingress& item,const Binding& binding,std::uint64_t delivery_sequence) {
        const auto session=control->identity().session;
        if(item.history_ordinal)return encode_snapshot(codec,item.frame,binding,nonce,session,
            state.graph_revision,delivery_sequence,delivery_sequence,state.epoch,*item.history_ordinal,item.filled_count,nd::EventsId);
        Queued value=std::move(item.frame);
        return encode_delivery(codec,value,binding,nonce,session,state.graph_revision,delivery_sequence,false,state.epoch);
    }
    void schedule_data() {
        if(rebind)select_bindings();
        if(discard_data)return;
        if(codec.wire_bytes)codec.flush(*control);
        else schedule_selected_data();
    }
    void schedule_selected_data() {
        if(clear_selection)schedule_clear_selection();
        if(schedule_binding())return;
        if(cold_snapshot)schedule_cold_snapshot();
        else if(!ingress.empty())send_ingress();
    }
    void schedule_clear_selection() {
        const auto now=clock.now_ms();
        if(now>=clear_deadline) {
            binding_warning=QStringLiteral("Remote DATA selection clear was not acknowledged");
            clear_selection.reset();
            return;
        }
        if(now<clear_retry_at)return;
        const auto result=control->send_packet(nd::ClearSelectionId,nd::encode_clear_selection(*clear_selection));
        if(result==Status::ok)clear_retry_at=now+500;
    }
    bool reserve_subscription_arena(const std::vector<EndpointIdentity>& endpoints,QString* error) {
        if(capabilities) {
            auto selected=endpoints;
            preserve_ingress_bindings(selected);
            if(selected.empty())return true;
            auto prepared=Arena::prepare_rebind(nd::desktop_limits().frame,selected.size(),arena_budget,arena);
            if(!prepared){if(error)*error=QStringLiteral("Remote numeric retention budget exhausted");return false;}
            staged_arena=std::move(prepared);
        }
        return true;
    }
    bool select_subscriptions(std::vector<EndpointIdentity> endpoints,QString* error) {
        if(endpoints.size()>MaxBindings){if(error)*error=QStringLiteral("Too many numeric subscriptions");return false;}
        if(!reserve_subscription_arena(endpoints,error))return false;
        ++frame_handler_generation;++history_handler_generation;
        received.clear();
        desired=std::move(endpoints);desired_explicit=true;rebind=true;return true;
    }
    bool reconnect_serial(const desktop::SerialEndpoint& endpoint,const QString& next_device) {
        const bool changed=endpoint.port_name!=serial_endpoint->port_name||
                           endpoint.baud_rate!=serial_endpoint->baud_rate||next_device!=device;
        const bool reconnect=connected;
        if(changed){owner.disconnect_remote();serial_endpoint=endpoint;device=next_device;if(reconnect)owner.connect_remote();}
        return true;
    }
    bool configure_serial(const QJsonObject& config,QString* error) {
        auto endpoint=*serial_endpoint;endpoint.port_name=config.value("port_name").toString(endpoint.port_name);
        endpoint.baud_rate=config.value("baud_rate").toInt(endpoint.baud_rate);
        const auto next_device=config.value("device_identity").toString(device);
        if(endpoint.port_name.isEmpty()||endpoint.baud_rate<=0||next_device.isEmpty()||next_device.toUtf8().size()>256) {
            if(error)*error=QStringLiteral("Explicit UART port, baud rate and device identity required");return false;
        }
        return reconnect_serial(endpoint,next_device);
    }
    bool reconnect_tcp(const QString& next_host,int next_port,const QString& next_device) {
        const bool changed=next_host!=host||next_port!=port||next_device!=device;
        const bool reconnect=connected||socket.state()!=QAbstractSocket::UnconnectedState;
        if(changed){owner.disconnect_remote();host=next_host;port=quint16(next_port);device=next_device;
            if(reconnect)owner.connect_remote();}
        return true;
    }
    bool configure_tcp(const QJsonObject& config,QString* error) {
        const auto next_host=config.value("host").toString(host);const int next_port=config.value("port").toInt(port);
        const auto next_device=config.value("device_identity").toString(device);
        if(next_port<1||next_port>65535||next_host.isEmpty()||next_device.isEmpty()||next_device.toUtf8().size()>256) {
            if(error)*error=QStringLiteral("Explicit TCP host, port and device identity required");return false;}
        return reconnect_tcp(next_host,next_port,next_device);
    }
    bool frame_ingress_available(const EndpointIdentity& endpoint,const DeliveredNumericFrame& frame,
                                 const domain::ProcessingPort* port) {
        if(ingress.size()>=QueueSize && port)ingress_losses.insert(endpoint);
        return connected&&port&&frame.context&&frame.frame&&ingress.size()<QueueSize&&
               ingress_binding_available(endpoint)&&
               frames::same_contract(frames::describe(port->contract),FrameLeaseAccess::contract(frame.context->contract));
    }
    bool ingress_binding_available(const EndpointIdentity& endpoint) const {
        if(std::any_of(bindings.begin(),bindings.end(),[&](const auto& binding){return binding.context->endpoint==endpoint;}))return true;
        if(std::find(desired.begin(),desired.end(),endpoint)!=desired.end())return true;
        return std::max(bindings.size(),desired.size())+ingress.size()<MaxBindings;
    }
    static bool is_history_payload(const DeliveredNumericFrame& frame) {
        const auto incoming=FrameLeaseAccess::lease(frame.frame).view();
        const auto* payload=std::get_if<frames::NumericView>(&incoming.payload);
        return payload&&payload->ring.capacity;
    }
    bool publish_frame(const EndpointIdentity& endpoint,DeliveredNumericFrame frame,QString* error) {
        const auto* port=find_port(graph,endpoint);
        if(!frame_ingress_available(endpoint,frame,port)) {
            if(error)*error=QStringLiteral("Remote ingress unavailable, incompatible or full");return false;
        }
        if(is_history_payload(frame)) {
            if(error)*error=QStringLiteral("History ingress requires its explicit real ordinal");return false;
        }
        if(ingress_losses.erase(endpoint))frame.frame=frame.frame.with_discontinuity();
        ingress.push_back({endpoint,std::move(frame),{}});return true;
    }
    bool publish_history(const EndpointIdentity& endpoint,DeliveredNumericFrame frame,
                         std::uint64_t ordinal,std::uint64_t filled_count,QString* error) {
        const auto* port=find_port(graph,endpoint);
        if(!frame_ingress_available(endpoint,frame,port)||!frame.context->retention_owner) {
            if(error)*error=QStringLiteral("Remote History ingress unavailable, incompatible or full");return false;
        }
        if(!valid_history_snapshot(*port,frame,ordinal,filled_count)) {
            if(error)*error=QStringLiteral("History requires an exact snapshot and its real row ordinal");return false;
        }
        if(ingress_losses.erase(endpoint))frame.frame=frame.frame.with_discontinuity();
        ingress.push_back({endpoint,std::move(frame),ordinal,filled_count});return true;
    }
    static bool valid_history_snapshot(const domain::ProcessingPort& port,const DeliveredNumericFrame& frame,
                                       std::uint64_t ordinal,std::uint64_t filled_count) {
        const auto contract=frames::describe(port.contract);
        const auto* history=std::get_if<frames::NumericContract>(&contract);
        const auto value=FrameLeaseAccess::lease(frame.frame).view();
        const auto* payload=std::get_if<frames::NumericView>(&value.payload);
        return history&&snapshot_shape(*history)&&payload&&
               (!value.stamp.available||payload->ring.capacity)&&
               (!value.stamp.available||(filled_count<=payload->actual[0]&&ordinal>=filled_count));
    }
};
NumericRemoteEndpoint::NumericRemoteEndpoint(QString host,quint16 port,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(*this)) {
    impl_->host=std::move(host);impl_->port=port;impl_->tcp=std::make_unique<desktop::QtTcpByteTransport>(impl_->socket,65536);
}
NumericRemoteEndpoint::NumericRemoteEndpoint(desktop::SerialEndpoint endpoint,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(*this)) {
    impl_->serial_endpoint=std::move(endpoint);impl_->serial=std::make_unique<desktop::QtSerialByteTransport>();
    QObject::connect(&impl_->serial->device(),&QSerialPort::readyRead,this,[this]{impl_->pump();});
    QObject::connect(&impl_->serial->device(),&QSerialPort::errorOccurred,this,[this](auto error) {
        if(error==QSerialPort::ResourceError&&impl_->serial->device().error()==error)disconnect_remote();
    },Qt::QueuedConnection);
}
NumericRemoteEndpoint::~NumericRemoteEndpoint(){disconnect_remote();}
EnginePort::PortDeliveryMode NumericRemoteEndpoint::port_delivery_mode() const noexcept{return PortDeliveryMode::CanonicalNumericPortsV2;}
bool NumericRemoteEndpoint::subscribe_numeric_frames(std::vector<EndpointIdentity> endpoints,QString* error) {
    return impl_->select_subscriptions(std::move(endpoints),error);
}
void NumericRemoteEndpoint::set_numeric_frame_handler(std::function<void(DeliveredNumericFrame)> f){++impl_->frame_handler_generation;impl_->frame_handler=std::move(f);}
void NumericRemoteEndpoint::set_numeric_history_handler(std::function<void(DeliveredNumericHistoryRow)> f){++impl_->history_handler_generation;impl_->history_handler=std::move(f);}
void NumericRemoteEndpoint::set_numeric_history_snapshot_handler(std::function<void(DeliveredNumericFrame,std::uint64_t,std::uint64_t)> f){impl_->clear_history_snapshots();impl_->history_snapshot_handler=std::move(f);}
quint64 NumericRemoteEndpoint::submit(EngineCommand command) {
    auto& d=*impl_;const auto id=d.next_public++;
    if((!d.connected&&d.socket.state()==QAbstractSocket::UnconnectedState)||d.work.size()>=QueueSize) {
        d.emit_reply({id,false,QStringLiteral("Remote disconnected or command queue full"),d.state});return id;
    }
    d.work.push_back({id,std::move(command)});return id;
}
void NumericRemoteEndpoint::set_snapshot_handler(std::function<void(EngineSnapshot)> f){++impl_->snapshot_handler_generation;impl_->snapshot_handler=std::move(f);}
void NumericRemoteEndpoint::set_reply_handler(std::function<void(EngineReply)> f){++impl_->reply_handler_generation;impl_->reply_handler=std::move(f);}
EngineSnapshot NumericRemoteEndpoint::snapshot() const{return impl_->state;}
QString NumericRemoteEndpoint::network_warning() const{
    return !impl_->connected || impl_->binding_warning.isEmpty()?impl_->warning:impl_->binding_warning;
}
bool NumericRemoteEndpoint::configure_network(QJsonObject config,QString* error) {
    return impl_->serial?impl_->configure_serial(config,error):impl_->configure_tcp(config,error);
}
void NumericRemoteEndpoint::connect_remote() {
    auto& d=*impl_;if(d.retiring||d.connected||d.socket.state()!=QAbstractSocket::UnconnectedState)return;
    if(d.serial) {if(d.serial->open(*d.serial_endpoint)!=Status::ok){d.warning=d.serial->error_string();return;}d.start();}
    else d.socket.connectToHost(d.host,d.port);
}
void NumericRemoteEndpoint::disconnect_remote(){auto& d=*impl_;d.retire();if(d.serial)d.serial->close();else d.socket.abort();}
bool NumericRemoteEndpoint::publish_numeric_frame(const EndpointIdentity& endpoint,DeliveredNumericFrame frame,QString* error) {
    return impl_->publish_frame(endpoint,std::move(frame),error);
}
bool NumericRemoteEndpoint::publish_numeric_history(const EndpointIdentity& endpoint,DeliveredNumericFrame frame,std::uint64_t ordinal,std::uint64_t filled_count,QString* error) {
    return impl_->publish_history(endpoint,std::move(frame),ordinal,filled_count,error);
}
}
