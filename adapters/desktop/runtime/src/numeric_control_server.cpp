#include <pipeline/session_frame_access.h>
#include <pipeline/graph_editor_access.h>
#include <control/numeric_control_server.h>
#include <control/numeric_remote_support.h>
#include <pipeline/numeric_engine.h>
#include <QTcpServer>
#include <QTimer>

namespace pipeline {
using namespace remote_numeric;
struct NumericControlServer::Impl {
    struct Peer;
    NumericControlServer& owner;NumericEngine& engine;QTcpServer listener;QTimer timer;Clock clock;
    const std::uint64_t query_timeout_ms=desktop_session_config().timeout_ms;
    graph_core::ProcessingCapabilities profile;
    domain::NumericProcessingGraph graph;EngineSnapshot state;
    std::shared_ptr<CapabilitySnapshot> capabilities;
    std::vector<std::unique_ptr<Peer>> peers;
    static constexpr std::uint64_t initial_client=0x100000000ULL;
    std::uint64_t tap=0,next_client=initial_client,stop_generation=0,last_stop_revision=0;bool mutable_clients=true,pumping=false;
    QString error;
    std::uint64_t ingress_received=0,ingress_accepted=0,ingress_rejected=0,ingress_dropped=0,retirement_accepted=0,retirement_superseded=0;
    Impl(NumericControlServer& q,NumericEngine& e):owner(q),engine(e),timer(&q),profile(e.capabilities()) {
        timer.setInterval(5);QObject::connect(&timer,&QTimer::timeout,&owner,[this]{pump();});
        QObject::connect(&listener,&QTcpServer::newConnection,&owner,[this]{accept();});
        tap=engine.subscribe_numeric_tap({EndpointIdentity{"",-1,pipeline::PortDirection::Output,0}},[this](DeliveredNumericFrame f){deliver(Queued{std::move(f)});},
            [this](DeliveredNumericHistoryRow r){deliver(Queued{std::move(r)});});
        refresh();timer.start();
    }
    ~Impl(){timer.stop();listener.close();engine.unsubscribe_numeric_tap(tap);engine.with_control_service([this](auto&){peers.clear();});}
    bool refresh() {
        auto next=engine.snapshot();
        if(capabilities&&next.graph_revision==state.graph_revision) {
            note_stopped_analyzer(next);
            state=std::move(next);return true;
        }
        return refresh_capabilities(std::move(next));
    }
    bool refresh_capabilities(EngineSnapshot next) {
        domain::NumericProcessingGraph candidate;
        if(next.processing)candidate=*CoreGraphAccess::definition(next.processing);
        auto caps=std::make_shared<CapabilitySnapshot>();
        if(caps->assign(candidate,profile)!=Status::ok){error=QStringLiteral("Actual numeric capabilities unavailable");return false;}
        // Projection storage remains pinned by each peer until a checked replacement.
        graph=std::move(candidate);state=std::move(next);capabilities=std::move(caps);return true;
    }
    void note_stopped_analyzer(const EngineSnapshot& next) {
        const bool was_running=state.statuses.value(QStringLiteral("analyzer")).state==State::Running;
        const bool running=next.statuses.value(QStringLiteral("analyzer")).state==State::Running;
        if(was_running&&!running&&last_stop_revision!=next.revision){++stop_generation;last_stop_revision=next.revision;}
    }
    struct Peer {
        Impl& server;std::unique_ptr<QTcpSocket> socket;
        std::unique_ptr<desktop::QtTcpByteTransport> tcp;
        std::unique_ptr<desktop::QtSerialByteTransport> serial;
        std::shared_ptr<CapabilitySnapshot> capabilities;
        std::unique_ptr<nc::Session> control;
        CodecStorage codec;std::shared_ptr<Arena> arena=std::make_shared<Arena>(nd::desktop_limits().frame);
        std::deque<Binding> bindings;std::deque<std::uint32_t> acknowledgements;
        std::optional<nd::ClearSelection> clear_ack;
        struct Ingress {domain::NodeId node;domain::PortId port;DeliveredNumericFrame frame;std::optional<std::uint64_t> history_ordinal;std::uint64_t filled_count=0;};
        std::deque<Queued> outbound;std::deque<Ingress> inbound;
        NumericEngine::ExternalIngressHead inbound_head,retirement_head;
        struct InputState {std::shared_ptr<const NumericDeliveryContext> context;frames::Stamp stamp;std::string stream;std::uint64_t receipt=0;};
        std::map<EndpointIdentity,InputState> accepted_inputs;
        bool retiring_inputs=false;
        struct Query {EndpointIdentity endpoint;NumericEngine::QueryIdentity identity;std::uint64_t received_at;};
        std::deque<Query> queries;
        std::uint64_t revision=0,stop=0,sequence=0,received_sequence=0,reply_check=0,selection_generation=0;
        DeliveryLosses outbound_losses,inbound_losses;
        bool failed=false,gap=false,writable=true,selection_is_clear=false;
        Peer(Impl& s):server(s),capabilities(s.capabilities),revision(s.state.graph_revision),stop(s.stop_generation) {}
        ~Peer(){
            server.engine.release_external_head(inbound_head);server.engine.release_external_head(retirement_head);
            clear_queries();if(reply_check)server.engine.unregister_control_reply_check(reply_check);
        }
        void remember_input(const Ingress& value) {
            InputState input;input.context=value.frame.context;input.stamp=FrameLeaseAccess::lease(value.frame.frame).view().stamp;
            if(!input.stamp.available){accepted_inputs.erase(input.context->endpoint);return;}
            input.stream=input.stamp.stream_id;input.stamp.stream_id={};input.receipt=inbound_head.accepted_receipt();
            accepted_inputs[input.context->endpoint]=std::move(input);
        }
        bool retirement_eligible() const {return retiring_inputs || (failed && inbound.empty());}
        void reserve_retirement_head() {
            if(!retirement_eligible() || accepted_inputs.empty())return;
            const auto& endpoint=accepted_inputs.begin()->first;
            server.engine.reserve_external_head(retirement_head,endpoint.node,endpoint.port);
        }
        frames::Status retire_input(InputState& input) {
            auto marker=input.stamp;marker.stream_id=input.stream;
            const auto& endpoint=input.context->endpoint;
            reserve_retirement_head();
            return server.engine.mark_external_unavailable(endpoint.node,endpoint.port,marker,&retirement_head,input.receipt);
        }
        void retire_inputs() {
            while(!accepted_inputs.empty()){
                auto input=accepted_inputs.begin();const auto status=retire_input(input->second);
                if(status==frames::Status::would_block || status==frames::Status::exhausted)return;
                server.engine.release_external_head(retirement_head);
                if(status==frames::Status::ok)++server.retirement_accepted;
                else if(status==frames::Status::unavailable)++server.retirement_superseded;
                else server.error=QStringLiteral("Input retirement refused (%1)").arg(int(status));
                accepted_inputs.erase(input);
            }
        }
        void initialize(graph_core::ProcessingControlService& service,bool writable) {
            reply_check=server.engine.register_control_reply_check([pinned=capabilities,limits=control_limits(frames::frame_limits(server.profile.numeric->runtime.admission))](const domain::NumericProcessingGraph& graph){
                return bool(nc::reply_envelope_fits(graph,limits,pinned->value));
            });
            if(!reply_check){failed=true;return;}
            this->writable=writable;
            auto config=session_config(writable);
            control=std::make_unique<nc::Session>(config,server.clock,&service);
            control->set_packet_handler([](graph_core::PacketView p,void* c){static_cast<Peer*>(c)->packet(p);},this);
            control->set_command_commit_handler([](const graph_core::ProcessingReply& reply,void* context){static_cast<Peer*>(context)->server.engine.synchronize_control_state(reply);},this);
            if(control->state()==nc::SessionState::Failed)failed=true;
        }
        nc::SessionConfig session_config(bool writable) {
            auto config=desktop_session_config();config.endpoint_authorized=true;config.allow_mutations=writable;
            config.device_identity="numeric-desktop";config.client_identity=server.next_client++;
            config.application_capabilities=&server.profile;config.advertised_capabilities=&capabilities->value;
            config.codec_limits=control_limits(frames::frame_limits(server.profile.numeric->runtime.admission));config.runtime_preflights_reply_envelope=true;
            return config;
        }
        bool reserve_inbound_head() {
            if(inbound.empty() || retiring_inputs)return false;
            const auto& head=inbound.front();
            if(server.prior_retirement_pending(*this,head.frame.context->endpoint)){
                server.engine.release_external_head(inbound_head);return false;
            }
            server.engine.reserve_external_head(inbound_head,head.node,head.port);
            return true;
        }
        void clear_inbound() {
            server.engine.release_external_head(inbound_head);server.ingress_dropped+=inbound.size();inbound.clear();inbound_losses.clear();
        }
        void cancel_front_query() {
            if(queries.empty())return;
            server.engine.cancel_numeric_queries(queries.front().identity);queries.pop_front();
        }
        void clear_queries() {cancel_front_query();queries.clear();}
        void fence() {
            retiring_inputs=!accepted_inputs.empty();clear_inbound();
            bindings.clear();acknowledgements.clear();outbound.clear();outbound_losses.clear();clear_queries();codec.reset();gap=false;
            clear_ack.reset();selection_is_clear=false;
            if(control)control->discard_outbound_data();
        }
        graph_core::ByteTransport& transport(){return serial?static_cast<graph_core::ByteTransport&>(*serial):*tcp;}
        qint64 pending(){return serial?serial->device().bytesToWrite():socket->bytesToWrite();}
        void synchronize() {
            if(!control)return;
            if(revision!=server.state.graph_revision) {fence();revision=server.state.graph_revision;}
            if(stop!=server.stop_generation) {
                retiring_inputs=!accepted_inputs.empty();clear_inbound();
                outbound.clear();outbound_losses.clear();clear_queries();codec.reset();control->discard_outbound_data();stop=server.stop_generation;
            }
            // Established session capabilities stay pinned; its registered reply check
            // admits every new graph against this snapshot. New peers use fresh capabilities.
        }
        bool valid_data_envelope(std::uint8_t id,const nd::Message& m) const {
            const auto identity=control->identity();
            if(m.delivery.nonce!=control->nonce()||m.delivery.session!=identity.session||m.delivery.revision!=revision||
               m.delivery.delivery_epoch!=identity.epoch||(id!=nd::SubscribeId&&m.delivery.delivery_generation!=m.frame.stamp.generation))return false;
            return true;
        }
        bool accept_data_payload(graph_core::PacketView p,std::span<const std::uint8_t>& bytes) {
            if(p.id==nd::FragmentId)return codec.assembler.accept(bytes,bytes)==frames::Status::ok&&!bytes.empty();
            return p.id==nd::SubscribeId||p.id==nd::EventsId||p.id==nd::QueryId;
        }
        void packet(graph_core::PacketView p) {
            if(p.id==nd::ClearSelectionId)request_clear_selection(p.payload);
            else numeric_packet(p);
        }
        void numeric_packet(graph_core::PacketView p) {
            auto bytes=p.payload;
            if(!accept_data_payload(p,bytes))return;
            nd::Message m;const auto identity=control->identity();
            if(codec.decode(bytes,m,codec.reference_context(bindings,control->nonce(),identity.session,revision))!=Status::ok)return;
            if(!valid_data_envelope(p.id,m))return;
            const auto e=endpoint(m.endpoint);
            if(p.id==nd::SubscribeId){subscribe(m,e);return;}
            dispatch_bound_packet(p.id,m,e);
        }
        bool current_clear_selection(const nd::ClearSelection& request) const {
            const auto identity=control->identity();
            return request.nonce==control->nonce() && request.session==identity.session && request.epoch==identity.epoch &&
                request.revision==revision && revision==server.state.graph_revision;
        }
        void request_clear_selection(std::span<const std::uint8_t> bytes) {
            const auto request=nd::decode_clear_selection(bytes);
            if(!request || !current_clear_selection(*request) || request->generation<selection_generation)return;
            if(request->generation==selection_generation && !selection_is_clear)return;
            if(request->generation>selection_generation) {
                retire_selection(request->generation);selection_is_clear=true;
                server.update_demand();
            }
            clear_ack=request;
        }
        void dispatch_bound_packet(std::uint8_t id,nd::Message& m,const EndpointIdentity& e) {
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& v){return v.context->endpoint==e&&v.acknowledged;});
            if(b==bindings.end())return;
            if(id==nd::QueryId){query(m,e,*b);return;}
            receive_input(m,e,*b);
        }
        void acknowledge_existing_subscription(const nd::Message& m,const EndpointIdentity& e,const Binding& old) {
                if(old.context->endpoint==e&&old.stream==m.frame.stamp.stream_id&&m.values==frames::ValueDomain::FiniteOnly&&
                   frames::same_contract(frames::describe(old.wire_owner),m.contract))acknowledgements.push_back(old.id);
        }
        void install_subscription(Binding b) {
            b.acknowledged=true;
            bindings.push_back(std::move(b));acknowledgements.push_back(bindings.back().id);
            server.update_demand();
        }
        void retire_selection(std::uint64_t generation) {
            retiring_inputs=!accepted_inputs.empty();clear_inbound();
            bindings.clear();acknowledgements.clear();outbound.clear();outbound_losses.clear();
            clear_queries();gap=false;selection_generation=generation;
            clear_ack.reset();selection_is_clear=false;
        }
        void complete_subscription(const nd::Message& m,const EndpointIdentity& e,const domain::ProcessingPort& port) {
            Binding b;if(make_binding(e,port.contract,std::uint32_t(m.delivery.request),arena,b)!=Status::ok||
                !frames::same_contract(frames::describe(b.wire_owner),m.contract)||b.stream!=m.frame.stamp.stream_id||m.values!=b.view().values)return;
            if(!history_subscription_matches(m,frames::describe(port.contract)))return;
            if(m.delivery.delivery_generation>selection_generation)retire_selection(m.delivery.delivery_generation);
            install_subscription(std::move(b));
        }
        bool accepts_subscription(const nd::Message& m) const {
            return m.kind==nd::Kind::Unavailable && !m.frame.stamp.available && m.delivery.request && m.delivery.request<=UINT32_MAX &&
                m.delivery.delivery_sequence==1 && m.delivery.delivery_generation && !m.frame.stamp.generation &&
                (m.delivery.delivery_generation>selection_generation ||
                 (m.delivery.delivery_generation==selection_generation && !selection_is_clear)) && acknowledgements.size()<QueueSize;
        }
        bool handle_existing_subscription(const nd::Message& m,const EndpointIdentity& e,const domain::ProcessingPort& port) {
            auto old=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.context->endpoint==e||b.id==m.delivery.request;});
            if(old==bindings.end())return false;
            if(old->id==m.delivery.request && history_subscription_matches(m,frames::describe(port.contract)))
                acknowledge_existing_subscription(m,e,*old);
            return true;
        }
        void subscribe(const nd::Message& m,const EndpointIdentity& e) {
            if(!accepts_subscription(m))return;
            const auto* port=find_port(server.graph,e);if(!port)return;
            if(m.delivery.delivery_generation==selection_generation) {
                if(handle_existing_subscription(m,e,*port))return;
                if(bindings.size()>=MaxBindings)return;
            }
            complete_subscription(m,e,*port);
        }
        bool history_subscription_matches(const nd::Message& m,const frames::DataContract& c) const {
            const auto* history=std::get_if<frames::NumericContract>(&c);
            return !m.history.capacity || (history && snapshot_shape(*history) && m.history.capacity==history->shape.extents[0].maximum);
        }
        void query(const nd::Message& m,const EndpointIdentity& e,const Binding& b) {
            const auto c=FrameLeaseAccess::contract(b.context->contract);const auto* h=std::get_if<frames::NumericContract>(&c);
            if(m.kind==nd::Kind::Query&&m.delivery.request&&m.delivery.delivery_sequence>received_sequence&&
               h&&snapshot_shape(*h)&&
               frames::same_contract(m.contract,frames::describe(b.wire_owner))&&queries.size()<QueueSize) {
                queries.push_back({e,{control->identity(),m.delivery.request},server.clock.now_ms()});received_sequence=m.delivery.delivery_sequence;
            }
        }
        void receive_input(nd::Message& m,const EndpointIdentity& e,const Binding& b) {
            if(!writable)return;
            if(!m.delivery.delivery_sequence||m.delivery.delivery_sequence<=received_sequence)return;
            if(inbound.size()>=QueueSize){reject_full_ingress(e,m.delivery.delivery_sequence);return;}
            if(!network_input(e))return;
            if(!retain_input(m,e,b))return;
            reserve_inbound_head();
            ++server.ingress_received;
            received_sequence=m.delivery.delivery_sequence;
        }
        void reject_full_ingress(const EndpointIdentity& endpoint,std::uint64_t sequence) {
            ++server.ingress_dropped;
            inbound_losses.insert(endpoint);
            received_sequence=sequence;
        }
        bool network_input(const EndpointIdentity& endpoint) const {
            if(endpoint.direction!=pipeline::PortDirection::Output)return false;
            const auto& nodes=server.graph.nodes;
            const auto node=std::find_if(nodes.begin(),nodes.end(),[&](const auto& n){return n.id==endpoint.node;});
            return node!=nodes.end() && node->kind=="NetworkInput";
        }
        bool retain_input_snapshot(nd::Message& m,const EndpointIdentity& e,const Binding& b) {
                if(!m.delivery.request)return false;
                DeliveredNumericFrame retained;if(retain_snapshot(m,b,codec,arena,retained)!=Status::ok||!retained.frame)return false;
                if(inbound_losses.erase(e))retained.frame=retained.frame.with_discontinuity();
                inbound.push_back({e.node,e.port,std::move(retained),m.history.ordinal,m.history.filled});
            return true;
        }
        bool retain_input_frame(nd::Message& m,const EndpointIdentity& e,const Binding& b) {
                if(m.delivery.request)return false;
                Queued retained;if(retain_delivery(m,b,codec,arena,retained)!=Status::ok)return false;
                auto* frame=std::get_if<DeliveredNumericFrame>(&retained);if(!frame||!frame->frame){inbound_losses.insert(e);return false;}
                if(inbound_losses.erase(e))frame->frame=frame->frame.with_discontinuity();
                inbound.push_back({e.node,e.port,*frame,{}});
            return true;
        }
        bool retain_input(nd::Message& m,const EndpointIdentity& e,const Binding& b) {
            return m.kind==nd::Kind::Snapshot || (m.kind==nd::Kind::Unavailable && m.history.capacity)
                ?retain_input_snapshot(m,e,b):retain_input_frame(m,e,b);
        }
        void enqueue(const Queued& value) {
            const auto& f=frame(value);if(!f.context||f.delivery.graph_revision!=revision)return;
            auto found=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.acknowledged&&b.context->endpoint==f.context->endpoint;});
            if(found==bindings.end())return;
            enqueue_delivery(outbound,value,outbound_losses);
        }
        void transmit() {
            if(failed||control->state()!=nc::SessionState::Ready)return;
            if(codec.wire_bytes)flush_wire();
            else if(clear_ack)transmit_clear_ack();
            else if(!acknowledgements.empty())transmit_acknowledgement();
            else if(!queries.empty())transmit_query();
            else if(!outbound.empty())transmit_delivery();
        }
        void transmit_clear_ack() {
            const auto result=control->send_packet(nd::ClearSelectionAckId,nd::encode_clear_selection(*clear_ack));
            if(result==Status::ok)clear_ack.reset();
            else if(result!=Status::would_block)failed=true;
        }
        void flush_wire() {
            const auto result=codec.flush(*control);
            if(result!=Status::ok&&result!=Status::would_block)failed=true;
        }
        void transmit_acknowledgement() {
            const auto id=acknowledgements.front();acknowledgements.pop_front();
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.id==id;});
            if(b==bindings.end())return;
            auto m=handshake(*b,control->nonce(),control->identity().session,revision,control->identity().epoch);
            m.delivery.delivery_generation=selection_generation;
            if(codec.encode(m,nd::AckId)!=Status::ok)failed=true;else codec.flush(*control);
        }
        void transmit_query() {
            const auto& query=queries.front();
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.context->endpoint==query.endpoint;});
            if(b==bindings.end() || server.clock.now_ms()-query.received_at>=server.query_timeout_ms){cancel_front_query();return;}
            DeliveredNumericFrame snapshot;std::uint64_t ordinal=0,filled_count=0;bool explicit_history=false;
            const auto status=server.engine.query_numeric(query.endpoint,snapshot,&ordinal,&filled_count,&explicit_history,query.identity);
            if(status==SessionStatus::would_block)return;
            if(status!=SessionStatus::ok)snapshot.status=status;
            send_query_snapshot(query,*b,snapshot,ordinal,filled_count,explicit_history);
            queries.pop_front();
        }
        void send_query_snapshot(const Query& query,const Binding& binding,const DeliveredNumericFrame& snapshot,
            std::uint64_t ordinal,std::uint64_t filled,bool explicit_history) {
            const auto identity=control->identity();
            if(encode_snapshot(codec,snapshot,binding,control->nonce(),identity.session,revision,++sequence,
                query.identity.request,identity.epoch,ordinal,filled,nd::SnapshotId,explicit_history)==Status::ok)codec.flush(*control);
        }
        void transmit_delivery() {
            auto value=std::move(outbound.front());outbound.pop_front();const auto& f=frame(value);
            auto b=std::find_if(bindings.begin(),bindings.end(),[&](const auto& b){return b.context->endpoint==f.context->endpoint;});
            if(b==bindings.end())return;
            const auto result=encode_delivery(codec,value,*b,control->nonce(),control->identity().session,revision,++sequence,gap);
            if(result==Status::ok){gap=false;codec.flush(*control);}
            else {gap=true;server.error=QStringLiteral("Numeric DATA encode refused: status=%1 node=%2").arg(int(result)).arg(f.context->endpoint.node);}
        }
    };
    void update_demand() {
        std::vector<EndpointIdentity> endpoints;
        for(const auto& peer:peers)if(!peer->failed)for(const auto& binding:peer->bindings)if(binding.acknowledged)endpoints.push_back(binding.context->endpoint);
        std::sort(endpoints.begin(),endpoints.end());endpoints.erase(std::unique(endpoints.begin(),endpoints.end()),endpoints.end());
        if(endpoints.empty())endpoints.push_back({"",-1,pipeline::PortDirection::Output,0});
        engine.update_numeric_tap(tap,std::move(endpoints));
    }
    void deliver(const Queued& value){for(auto& peer:peers)if(!peer->failed)peer->enqueue(value);}
    void accept() {
        while(listener.hasPendingConnections()) {
            std::unique_ptr<QTcpSocket> socket(listener.nextPendingConnection());
            if(peers.size()>=ControlMaximumPeers||!capabilities){socket->abort();continue;}
            socket->setParent(&owner);auto peer=std::make_unique<Peer>(*this);peer->socket=std::move(socket);
            peer->tcp=std::make_unique<desktop::QtTcpByteTransport>(*peer->socket,65536);
            engine.with_control_service([&](auto& service){peer->initialize(service,mutable_clients);});
            peers.push_back(std::move(peer));
        }
    }
    void poll_peers() {
        engine.with_control_service([&](auto&){for(auto& p:peers)poll_peer(*p);});
    }
    bool prior_retirement_pending(const Peer& receiver,const EndpointIdentity& endpoint) const {
        for(const auto& peer:peers){
            if(peer.get()==&receiver || (!peer->failed && !peer->retiring_inputs))continue;
            if(receiver.failed && !peer->retirement_eligible())continue;
            if(peer->accepted_inputs.contains(endpoint))return true;
        }
        return false;
    }
    void service_peers() {
        // Observe all disconnects/rebinds before any replacement enters Core.
        // Only a conflicting DATA claim yields; its peer still owns the FIFO.
        for(auto& peer:peers)peer->synchronize();
        for(auto& peer:peers)peer->reserve_inbound_head();
        for(auto& peer:peers)peer->reserve_retirement_head();
        for(auto& peer:peers)service_peer(*peer);
    }
    void pump() {
        if(pumping)return;pumping=true;
        if(!refresh()){pumping=false;return;}
        if(peers.empty()){update_demand();pumping=false;return;}
        poll_peers();
        // Service projection and input feeding remain outside the shared control lock.
        if(refresh())service_peers();
        remove_failed_peers();
        update_demand();pumping=false;
    }
    void remove_failed_peers() {
        if(std::any_of(peers.begin(),peers.end(),[](const auto& p){return p->failed;}))
            engine.with_control_service([&](auto&){std::erase_if(peers,[](const auto& p){return p->failed && p->inbound.empty() && p->accepted_inputs.empty();});});
    }
    void fail_peer(Peer& peer,Status result) {
        error=QStringLiteral("CONTROL peer failed: status=%1 state=%2 error=%3 assembly=%4 pending=%5")
            .arg(int(result)).arg(int(peer.control->state())).arg(int(peer.control->error()))
            .arg(qulonglong(peer.control->assembly_bytes())).arg(qulonglong(peer.control->pending_bytes()));
        peer.failed=true;
        peer.clear_queries();
        peer.reserve_retirement_head();
    }
    void poll_peer(Peer& peer) {
        peer.synchronize();if(peer.failed)return;
        const auto result=peer.control->poll(peer.transport(),peer.pending());
        if(result!=Status::ok&&result!=Status::would_block)fail_peer(peer,result);
    }
    void feed_peer_input(Peer& peer) {
        while(!peer.inbound.empty()) {
            if(!peer.reserve_inbound_head())return;
            const auto& value=peer.inbound.front();
            const auto status=submit_peer_head(peer,value);
            if(status==frames::Status::would_block)return;
            engine.release_external_head(peer.inbound_head);
            if(status==frames::Status::ok){++ingress_accepted;peer.remember_input(value);}
            else {++ingress_rejected;peer.inbound_losses.insert(value.frame.context->endpoint);}
            peer.inbound.pop_front();
        }
    }
    frames::Status submit_peer_head(Peer& peer,const Peer::Ingress& value) {
        const auto& lease=FrameLeaseAccess::lease(value.frame.frame);
        if(value.history_ordinal)return engine.feed_owned_frame(value.node,lease,value.history_ordinal,
            value.frame.context->retention_owner,value.filled_count,value.port,&peer.inbound_head);
        return engine.feed_frame(value.node,lease.view(),value.port,&peer.inbound_head);
    }
    void service_peer(Peer& peer) {
        if(peer.retiring_inputs){peer.retire_inputs();if(!peer.accepted_inputs.empty())return;peer.retiring_inputs=false;}
        if(peer.failed){feed_peer_input(peer);if(peer.inbound.empty())peer.retire_inputs();return;}
        feed_peer_input(peer);
        engine.with_control_service([&](auto&){drain_peer(peer);});
    }
    bool refresh_peer(Peer& peer) {
        if(!refresh()){peer.failed=true;peer.clear_queries();return false;}
        peer.synchronize();return true;
    }
    bool peer_idle(const Peer& peer,std::size_t queued,std::size_t offset,std::size_t pending) const {
        if(queued==peer.outbound.size()+peer.acknowledgements.size()+peer.queries.size() &&
            offset==peer.codec.wire_offset && pending==peer.control->pending_bytes())return true;
        return peer.outbound.empty()&&peer.acknowledgements.empty()&&peer.queries.empty()&&
            !peer.codec.wire_bytes&&!peer.control->pending_bytes();
    }
    void drain_peer(Peer& peer) {
        for(unsigned step=0;step<64 && !peer.failed;++step){
            const auto queued=peer.outbound.size()+peer.acknowledgements.size()+peer.queries.size();
            const auto offset=peer.codec.wire_offset,pending=peer.control->pending_bytes();
            peer.transmit();const auto io=peer.control->poll(peer.transport(),peer.pending());
            if(io!=Status::ok&&io!=Status::would_block){fail_peer(peer,io);break;}
            if(!refresh_peer(peer))break;
            if(peer_idle(peer,queued,offset,pending))break;
        }
    }
};
NumericControlServer::NumericControlServer(NumericEngine& e,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(*this,e)){}
NumericControlServer::~NumericControlServer()=default;
bool NumericControlServer::listen(QHostAddress address,quint16 port,bool writable) {
    auto& d=*impl_;d.listener.close();d.mutable_clients=writable;
    if(!d.listener.listen(address,port)){d.error=d.listener.errorString();return false;}return true;
}
bool NumericControlServer::open_serial(const desktop::SerialEndpoint& endpoint,bool writable) {
    auto& d=*impl_;if(d.peers.size()>=ControlMaximumPeers||!d.capabilities)return false;
    auto peer=std::make_unique<Impl::Peer>(d);peer->serial=std::make_unique<desktop::QtSerialByteTransport>();
    if(peer->serial->open(endpoint)!=Status::ok){d.error=peer->serial->error_string();return false;}
    d.engine.with_control_service([&](auto& service){peer->initialize(service,writable);});
    if(peer->failed){d.engine.with_control_service([&](auto&){peer.reset();});d.error=QStringLiteral("Invalid numeric control server profile");return false;}
    d.peers.push_back(std::move(peer));return true;
}
void NumericControlServer::close(){auto& d=*impl_;d.listener.close();for(auto& peer:d.peers){peer->failed=true;peer->clear_queries();if(peer->socket)peer->socket->abort();if(peer->serial)peer->serial->close();}d.update_demand();}
quint16 NumericControlServer::port() const{return impl_->listener.serverPort();}
QString NumericControlServer::error_string() const{return impl_->error;}
QJsonObject NumericControlServer::diagnostics() const {
    const auto& d=*impl_;std::size_t queued=0,retiring=0,bindings=0;
    for(const auto& peer:d.peers){
        queued+=peer->inbound.size();
        if(peer->failed || peer->retiring_inputs)retiring+=peer->accepted_inputs.size();
        if(!peer->failed)bindings+=peer->bindings.size();
    }
    const auto count=[](std::uint64_t value){return QString::number(qulonglong(value));};
    return {{"received",count(d.ingress_received)},{"accepted",count(d.ingress_accepted)},{"rejected",count(d.ingress_rejected)},
        {"dropped",count(d.ingress_dropped)},{"retirement_accepted",count(d.retirement_accepted)},{"retirement_superseded",count(d.retirement_superseded)},
        {"queued",count(queued)},{"retiring",count(retiring)},{"peer_count",int(d.peers.size())},{"data_bindings",int(bindings)},
        {"sessions_created",count(d.next_client-Impl::initial_client)},
        {"peer_capacity",int(ControlMaximumPeers)},{"per_peer_capacity",int(QueueSize)}};
}
}
