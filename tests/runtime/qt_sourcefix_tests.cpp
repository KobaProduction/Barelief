#include "qt_sourcefix_fixture.h"
#include <control/numeric_remote_support.h>
#include <QBuffer>
#include <QPointer>
#include <QTcpServer>
#include <QTimer>
#include <algorithm>
#include <exception>
#include <utility>
using namespace sourcefix_fixture;

static void control_retains_notaccepted_data_and_disconnect_marker() {
    preparation_gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{preparation_gate};
    const std::array contracts{history_contract(4,2),history_contract(3,3)};const auto graph=source_graph("cold-control",contracts);
    NumericDesktopHost host({},QString{},8213,{},nullptr,gated_engine);Replies replies(host);replies.accepted(apply(graph));
    require(host.listen(QHostAddress::LocalHost,0),"CONTROL cold-retention listener");
    NumericRemoteEndpoint client("127.0.0.1",host.server_port());connect(client);
    const auto first=packet(client.snapshot(),endpoint(graph,1),contracts[1],70,42);
    require(wait([&]{return client.publish_numeric_history(endpoint(graph,1),first,707,3);}),"initial external History publish");
    verify(query(host,endpoint(graph,1),707,3),3,3,70);
    const auto request=hold_prepare(host);const auto next=packet(client.snapshot(),endpoint(graph,1),contracts[1],90,43,true,1);
    require(wait([&]{return client.publish_numeric_history(endpoint(graph,1),next,708,3);}),"DATA admitted to bounded control queue while Core is closed");
    require(wait([&]{return counter(host.control_diagnostics(),"received")==2;}),"exactly two received whole packets");
    client.disconnect_remote();settle(30);
    const auto held=host.control_diagnostics();
    require(counter(held,"accepted")==1 && counter(held,"queued")==1 && counter(held,"dropped")==0,"NotAccepted owner retained once through disconnect");
    require(replies.submit(command(EngineCommand::Snapshot)).accepted,"CONTROL pending data does not block coordinator");
    preparation_gate->release();
    require(wait([&]{return replies.values.contains(request);}) && replies.values.at(request).accepted,"cold Prepare completes");
    require(wait([&]{return counter(host.control_diagnostics(),"retirement_accepted")==1;}),"disconnect marker admitted after the retained packet");
    const auto done=host.control_diagnostics();
    require(counter(done,"accepted")==2 && counter(done,"queued")==0 && counter(done,"rejected")==0 && counter(done,"dropped")==0,"zero loss and no Accepted replay");
    require(wait([&]{return unavailable_history(host,endpoint(graph,1),708);}),"port1 disconnect advances unavailable while preserving accepted History progress");
    NumericRemoteEndpoint recovery("127.0.0.1",host.server_port());connect(recovery);
    const auto recovered=packet(recovery.snapshot(),endpoint(graph,1),contracts[1],120,44,true,2);
    require(wait([&]{return recovery.publish_numeric_history(endpoint(graph,1),recovered,709,3);}),"new CONTROL session recovers the same local port1");
    verify(query(host,endpoint(graph,1),709,3),3,3,120);
    require(counter(host.control_diagnostics(),"accepted")==3,"recovery DATA is accepted exactly once");
}
struct TimedDataProbe {
    static constexpr std::uint64_t packets=5;
    std::atomic_uint64_t a_zeros=0,b_exact=0,b_other=0,c_zeros=0;
    std::uint64_t graph_revision=0,epoch=0;
    void observe(const DeliveredNumericFrame& frame) {
        if(frame.status!=SessionStatus::ok || !frame.context || !frame.frame || !frame.frame.stamp().available)return;
        const auto value=first_numeric_value(frame);
        if(frame.context->endpoint.node==1){if(!value)++c_zeros;return;}
        if(frame.context->endpoint.port==0){if(!value)++a_zeros;return;}
        if(!value)return;
        const auto stamp=frame.frame.stamp();const auto index=b_exact.load();
        if(index<packets && value==197+index && stamp.source_sequence==1000000+index && stamp.producer_epoch==777 && stamp.generation==1 &&
            stamp.has_sample_interval && stamp.sample_begin==std::int64_t(1000000+index) && stamp.sample_count==1 && stamp.discontinuity==(index==0) &&
            frame.delivery.graph_revision==graph_revision && frame.delivery.epoch==epoch)++b_exact;
        else ++b_other;
    }
};
static domain::NumericProcessingGraph timed_control_graph(std::string id,NumericContract other) {
    const std::array contracts{clock_contract(),other};auto graph=source_graph(std::move(id),contracts);
    auto independent=graph.nodes.front();independent.id=1;independent.outputs.resize(1);
    graph.nodes.push_back(std::move(independent));return graph;
}
static QJsonObject timed_port(const NumericEngine& engine,int port) {
    const auto inputs=engine.snapshot().diagnostics.value("external_inputs").toArray();
    for(const auto& value:inputs){
        const auto input=value.toObject();
        if(input.value("node").toInt(-1)==0 && input.value("port").toInt(-1)==port)return input;
    }
    return {};
}
static quint64 hold_local_prepare(NumericEngine& engine) {
    auto request=apply(cold_candidate());request.kind=EngineCommand::PrepareGraph;
    const auto prepare=engine.submit(request);
    require(prepare && wait([]{return preparation_gate->entered.load();}),"actual cold Prepare closes timed source admission");return prepare;
}
static QTimer& reopen_before_control_retry(NumericEngine& engine,NumericControlServer& server,Replies& replies,quint64 prepare,
    const std::atomic_uint64_t& independent_zeros) {
    auto* poll=server.findChild<QTimer*>(QString{},Qt::FindDirectChildrenOnly);
    require(poll && poll->isActive(),"isolate only the real CONTROL poll timer");
    poll->stop();
    const auto a=counter(timed_port(engine,0),"zero_frames"), c=independent_zeros.load();
    preparation_gate->release();
    require(wait([&]{return replies.values.contains(prepare) && replies.values.at(prepare).accepted && independent_zeros>c+2;}),
        "another source node really advances its own clock after admission reopens");
    require(counter(timed_port(engine,0),"zero_frames")==a,
        "several reopened ticks preserve the first admission credit for the eligible transport head");
    return *poll;
}
static void publish_timed_fifo(NumericRemoteEndpoint& client,const domain::NumericProcessingGraph& graph) {
    for(std::uint64_t index=0;index<TimedDataProbe::packets;++index){
        const auto b=packet(client.snapshot(),endpoint(graph,1),clock_contract(),197+index,1000000+index);
        require(wait([&]{return client.publish_numeric_frame(endpoint(graph,1),b);}),"publish each real bounded port B packet once");
    }
}
static void advance_clock_with_data_backlogged(QTimer& poll,NumericControlServer& server,const TimedDataProbe& observed) {
    const auto before=observed.a_zeros.load();
    require(QMetaObject::invokeMethod(&poll,"timeout",Qt::DirectConnection),"drive one real CONTROL poll while both lanes are due");
    require(counter(server.diagnostics(),"accepted")==1 && counter(server.diagnostics(),"queued")==TimedDataProbe::packets-1,
        "one B packet gets the first credit while the same owning FIFO remains backlogged");
    require(wait([&]{return observed.a_zeros>before && observed.b_exact==1;}),"A makes real timed progress while owner B still has queued DATA");
    require(counter(server.diagnostics(),"queued")==TimedDataProbe::packets-1,"timed progress preceded draining the owned B backlog");
    poll.start();
}
static void timed_sibling_yields_to_owned_control_data_after_cold_reopen() {
    preparation_gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{preparation_gate};
    const auto graph=timed_control_graph("timed-control-priority",clock_contract());
    auto local=gated_engine({},2);auto& engine=*local;Replies replies(engine);replies.accepted(apply(graph));
    const auto state=engine.snapshot();auto observed=std::make_shared<TimedDataProbe>();
    observed->graph_revision=state.graph_revision;observed->epoch=state.epoch;
    const auto tap=engine.subscribe_numeric_tap({endpoint(graph,0),endpoint(graph,1),{graph.graph_id,1,PortDirection::Output,0}},
        [observed](const auto& frame){observed->observe(frame);},{});
    require(tap && wait([&]{return observed->a_zeros>2;}),"earlier port A really emits timed typed zeros");
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"timed CONTROL priority listener");
    NumericRemoteEndpoint client("127.0.0.1",server.port());connect(client,&server);
    const auto prepare=hold_local_prepare(engine);
    publish_timed_fifo(client,graph);
    require(wait([&]{return counter(server.diagnostics(),"queued")==TimedDataProbe::packets && timed_port(engine,1).value("external_head_waiting").toBool();}),
        "all owning DATA packets wait during closure, with the first head already registered");
    const auto held=server.diagnostics();
    require(counter(held,"received")==TimedDataProbe::packets && counter(held,"accepted")==0 && observed->b_exact==0,
        "held DATA consumes no executor credit or premature publication");
    const auto held_scheduler=engine.scheduler_diagnostics();
    require(held_scheduler.value("admission_closed").toBool() && counter(held_scheduler,"active_ingress")==0,"closed gate did not consume ingress credit");
    auto& poll=reopen_before_control_retry(engine,server,replies,prepare,observed->c_zeros);
    advance_clock_with_data_backlogged(poll,server,*observed);
    require(wait([&]{return observed->b_exact==TimedDataProbe::packets && !timed_port(engine,1).value("external_head_waiting").toBool();}),
        "every original B interval commits in order with exact lineage as the owning FIFO drains");
    const auto done=server.diagnostics();const auto scheduler=engine.scheduler_diagnostics();
    require(counter(done,"accepted")==TimedDataProbe::packets && counter(done,"queued")==0 && counter(done,"rejected")==0 && counter(done,"dropped")==0 &&
        observed->b_exact==TimedDataProbe::packets && observed->b_other==0,"no refused DATA, dropped owning payload, or accepted replay");
    require(counter(scheduler,"ingress_capacity")==counter(held_scheduler,"ingress_capacity") &&
        counter(scheduler,"peak_ingress")<=counter(scheduler,"ingress_capacity") && counter(scheduler,"failed")==0,
        "real DATA priority reuses bounded prepared ingress credits");
    engine.unsubscribe_numeric_tap(tap);
}
struct TimedMarkerProbe {
    std::atomic_uint64_t a_zeros=0,c_zeros=0,unavailable=0,wrong=0;
    void clock(const DeliveredNumericFrame& frame) {
        if(!frame.context || !frame.frame || frame.status!=SessionStatus::ok || !frame.frame.stamp().available)return;
        if(first_numeric_value(frame)!=0)return;
        if(frame.context->endpoint.node==0)++a_zeros;else ++c_zeros;
    }
    void history(const DeliveredNumericHistoryRow& row) {
        if(row.event!=NumericHistoryEvent::Unavailable)return;
        if(row.accepted_row_ordinal==707 && row.filled_count==3 && row.capacity==3 && row.compact.status==SessionStatus::unavailable)
            ++unavailable;
        else ++wrong;
    }
};
static void seed_marker_history(NumericEngine& engine,NumericRemoteEndpoint& client,const domain::NumericProcessingGraph& graph,
    const NumericContract& history) {
    const auto target=endpoint(graph,1);const auto original=packet(client.snapshot(),target,history,550,42);
    require(wait([&]{return client.publish_numeric_history(target,original,707,3);}),"original History reaches real CONTROL ingress");
    DeliveredNumericFrame frame;std::uint64_t ordinal=0,filled=0;
    require(wait([&]{return engine.query_numeric(target,frame,&ordinal,&filled)==SessionStatus::ok && ordinal==707;}),"original History commits on its selected port");
    require(filled==3,"original History occupancy commits");verify(frame,3,3,550);
}
static void marker_only_disconnect_survives_due_sibling_after_cold_reopen() {
    preparation_gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{preparation_gate};
    const auto history=history_contract(3,3);
    const auto graph=timed_control_graph("timed-control-retirement",history);
    auto local=gated_engine({},2);auto& engine=*local;Replies replies(engine);replies.accepted(apply(graph));
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"marker-only CONTROL listener");
    NumericRemoteEndpoint client("127.0.0.1",server.port());connect(client,&server);
    seed_marker_history(engine,client,graph,history);
    auto observed=std::make_shared<TimedMarkerProbe>();
    const auto tap=engine.subscribe_numeric_tap({endpoint(graph,0),endpoint(graph,1),{graph.graph_id,1,PortDirection::Output,0}},
        [observed](const auto& frame){observed->clock(frame);},[observed](const auto& row){observed->history(row);});
    require(tap && wait([&]{return observed->a_zeros>2;}),"earlier timed sibling is running before real disconnect");
    const auto prepare=hold_local_prepare(engine);client.disconnect_remote();
    require(wait([&]{return counter(server.diagnostics(),"retiring")==1;}),"disconnect marker alone waits while closed");
    const auto held=server.diagnostics();
    require(counter(held,"received")==1 && counter(held,"accepted")==1 && counter(held,"queued")==0 && counter(held,"retiring")==1 &&
        counter(held,"retirement_accepted")==0 && observed->unavailable==0,"no replacement exists and the original packet was neither lost nor replayed");
    auto& poll=reopen_before_control_retry(engine,server,replies,prepare,observed->c_zeros);
    const auto before=observed->a_zeros.load();
    require(QMetaObject::invokeMethod(&poll,"timeout",Qt::DirectConnection),"drive the eligible real disconnect marker with a due sibling");
    require(wait([&]{return observed->unavailable==1 && counter(server.diagnostics(),"retirement_accepted")==1;}),"original ordinal publishes exactly one unavailable marker");
    poll.start();
    require(wait([&]{return observed->a_zeros>before+2;}),"marker finishes and timed sibling reclaims future credits");
    const auto done=server.diagnostics();
    require(observed->unavailable==1 && observed->wrong==0 && counter(done,"retirement_accepted")==1 && counter(done,"retiring")==0 &&
        counter(done,"accepted")==1 && counter(done,"dropped")==0 && counter(done,"rejected")==0,"bounded retirement has no duplicate, stale, or lost publication");
    engine.unsubscribe_numeric_tap(tap);
}
class HistoryHandoffPublisher {
    QTcpSocket socket;
    desktop::QtTcpByteTransport transport{socket};
    remote_numeric::Clock clock;
    remote_numeric::nc::Session session{config(),clock};
    remote_numeric::CodecStorage codec;
    std::shared_ptr<remote_numeric::Arena> arena=std::make_shared<remote_numeric::Arena>(remote_numeric::nd::desktop_limits().frame,0);
    remote_numeric::Binding binding;
    std::uint64_t graph_revision=0,sequence=1;
    bool acknowledged=false;
    std::vector<std::uint64_t> clear_acknowledgements;

    static remote_numeric::nc::SessionConfig config() {
        auto value=remote_numeric::desktop_session_config();value.endpoint_authorized=true;value.device_identity="numeric-desktop";return value;
    }
    void poll() {
        const auto result=session.poll(transport,socket.bytesToWrite());
        require(result==graph_core::frames::Status::ok || result==graph_core::frames::Status::would_block,"actual replacement peer CONTROL poll");
    }
    void flush() {
        require(wait([&]{
            const auto result=codec.flush(session);
            require(result==graph_core::frames::Status::ok || result==graph_core::frames::Status::would_block,"replacement peer socket flush");
            poll();return !codec.wire_bytes && !session.pending_bytes() && !socket.bytesToWrite();
        }),"replacement DATA bytes reach the native socket");
    }
    static void receive(graph_core::PacketView packet,void* user) {
        auto& self=*static_cast<HistoryHandoffPublisher*>(user);
        if(packet.id==remote_numeric::nd::AckId)self.acknowledged=true;
        if(packet.id==remote_numeric::nd::ClearSelectionAckId)
            if(const auto ack=remote_numeric::nd::decode_clear_selection(packet.payload))
                self.clear_acknowledgements.push_back(ack->generation);
    }
public:
    void connect_to(quint16 port,const domain::NumericProcessingGraph& graph,std::uint64_t revision,std::uint64_t generation=1) {
        graph_revision=revision;session.set_packet_handler(receive,this);
        socket.connectToHost(QHostAddress::LocalHost,port);
        require(wait([&]{return socket.state()==QAbstractSocket::ConnectedState;}),"replacement peer real TCP connection");
        require(session.open(9134)==graph_core::frames::Status::ok,"replacement peer real CONTROL negotiation");
        require(wait([&]{poll();return session.state()==remote_numeric::nc::SessionState::Ready;}),"replacement peer CONTROL ready");
        const auto target=endpoint(graph,1);
        require(remote_numeric::make_binding(target,graph.nodes.front().outputs[1].contract,1,arena,binding)==graph_core::frames::Status::ok,"replacement History binding");
        const auto identity=session.identity();auto selected=remote_numeric::handshake(binding,session.nonce(),identity.session,revision,identity.epoch);
        selected.delivery.delivery_generation=generation;
        require(codec.encode(selected,remote_numeric::nd::SubscribeId)==graph_core::frames::Status::ok,"send replacement History subscription");
        flush();require(wait([&]{poll();return acknowledged;}),"replacement History binding ACK");
    }
    void clear(std::uint64_t revision,std::uint64_t generation) {
        const auto identity=session.identity();
        const auto bytes=remote_numeric::nd::encode_clear_selection({session.nonce(),identity.session,identity.epoch,revision,generation});
        require(session.send_packet(remote_numeric::nd::ClearSelectionId,bytes)==graph_core::frames::Status::ok,"encode DATA clear on real CONTROL stream");
        flush();
    }
    bool only_clear_ack(std::uint64_t generation) {
        return wait([&]{poll();return !clear_acknowledgements.empty();}) &&
            clear_acknowledgements==std::vector<std::uint64_t>{generation};
    }
    void send(const DeliveredNumericFrame& frame) {
        const auto identity=session.identity();const auto request=++sequence;
        require(remote_numeric::encode_snapshot(codec,frame,binding,session.nonce(),identity.session,graph_revision,request,request,
            identity.epoch,708,3,remote_numeric::nd::EventsId)==graph_core::frames::Status::ok,"encode exact replacement owning History");
        flush();
    }
};
static void control_refuses_stale_data_selection_clear() {
    const std::array contracts{history_contract(4,2),history_contract(3,3)};
    const auto graph=source_graph("clear-selection-generation",contracts);
    NumericEngine engine;Replies replies(engine);replies.accepted(apply(graph));
    NumericControlServer server(engine);
    require(server.listen(QHostAddress::LocalHost,0),"raw DATA clear test listener");
    HistoryHandoffPublisher peer;
    const auto revision=engine.snapshot().graph_revision;
    peer.connect_to(server.port(),graph,revision,3);
    peer.clear(revision,2);
    peer.clear(revision+1,99);
    peer.clear(revision,4);
    require(peer.only_clear_ack(4),"only the higher generation from the current revision gets a clear ACK");
    require(server.diagnostics().value("data_bindings").toInt(-1)==0,"valid clear retires the real binding");
}
struct HistoryHandoffProbe {
    struct Event {
        NumericHistoryEvent kind;SessionStatus status;
        std::uint64_t ordinal,filled,value,producer,generation,sequence;
    };
    std::array<Event,4> events{};
    std::size_t count=0;
    bool original_seen=false;
    static Event capture(const DeliveredNumericHistoryRow& row) {
        Event event{row.event,row.compact.status,row.accepted_row_ordinal,row.filled_count,0,0,0,0};
        if(!row.compact.frame || row.compact.status!=SessionStatus::ok)return event;
        const auto stamp=row.compact.frame.stamp();
        event.value=first_numeric_value(row.compact);
        event.producer=stamp.producer_epoch;event.generation=stamp.generation;event.sequence=stamp.source_sequence;
        return event;
    }
    static bool data(const Event& row,std::uint64_t ordinal,std::uint64_t value,std::uint64_t producer,
        std::uint64_t generation,std::uint64_t sequence) {
        return row.kind==NumericHistoryEvent::Row && row.status==SessionStatus::ok && row.ordinal==ordinal && row.filled==3 &&
            row.value==value && row.producer==producer && row.generation==generation && row.sequence==sequence;
    }
    void observe(const DeliveredNumericHistoryRow& row) {
        if(!row.compact.context || row.compact.context->endpoint.port!=1)return;
        const auto event=capture(row);
        if(!original_seen){original_seen=data(event,707,556,777,1,42);return;}
        if(count<events.size())events[count]=event;
        ++count;
    }
    bool exact(bool stale) const {
        if(count!=(stale?1u:2u) || !data(events[count-1],708,706,888,2,43))return false;
        const auto& marker=events.front();
        return stale || (marker.kind==NumericHistoryEvent::Unavailable && marker.status==SessionStatus::unavailable &&
            marker.ordinal==707 && marker.filled==3);
    }
    void report(bool replacement_first,bool stale) const {
        std::fprintf(stderr,"History handoff replacement_first=%d stale=%d original_seen=%d events=%zu\n",replacement_first,stale,original_seen,count);
        for(std::size_t i=0;i<std::min(count,events.size());++i){
            const auto& e=events[i];
            std::fprintf(stderr,"  event=%zu kind=%d status=%d ordinal=%llu filled=%llu value=%llu producer=%llu generation=%llu sequence=%llu\n",
                i,int(e.kind),int(e.status),(unsigned long long)e.ordinal,(unsigned long long)e.filled,(unsigned long long)e.value,
                (unsigned long long)e.producer,(unsigned long long)e.generation,(unsigned long long)e.sequence);
        }
    }
};
static QTimer& control_poll_timer(NumericControlServer& server) {
    auto* timer=server.findChild<QTimer*>(QString{},Qt::FindDirectChildrenOnly);
    require(timer && timer->isActive(),"isolate only the real server poll");return *timer;
}
static void verify_replacement_history(NumericEngine& engine,const domain::NumericProcessingGraph& graph) {
    DeliveredNumericFrame frame;std::uint64_t ordinal=0,filled=0;
    require(wait([&]{return engine.query_numeric(endpoint(graph,1),frame,&ordinal,&filled)==SessionStatus::ok && ordinal==708;}),
        "replacement remains the actual exposed History provider");
    require(filled==3 && frame.frame.stamp().producer_epoch==888 && frame.frame.stamp().generation==2 &&
        frame.frame.stamp().source_sequence==43,"replacement owning receipt retains exact progress and provider lineage");
    verify(frame,3,3,700);
}
static void stage_same_poll_handoff(NumericEngine& engine,NumericControlServer& server,Replies& replies,NumericRemoteEndpoint& old,
    HistoryHandoffPublisher& replacement,const DeliveredNumericFrame& next,bool replacement_first) {
    const auto sockets=server.findChildren<QTcpSocket*>(QString{},Qt::FindDirectChildrenOnly);
    require(sockets.size()==2,"exactly two live native server peers");
    QPointer<QTcpSocket> old_socket=sockets[replacement_first?1:0],replacement_socket=sockets[replacement_first?0:1];
    const auto prepare=hold_local_prepare(engine);
    auto& poll=control_poll_timer(server);poll.stop();
    replacement.send(next);old.disconnect_remote();
    require(wait([&]{return old_socket && replacement_socket && old_socket->state()!=QAbstractSocket::ConnectedState &&
        replacement_socket->bytesAvailable()>0;}),"both disconnect and replacement bytes are ready before the same server poll");
    require(QMetaObject::invokeMethod(&poll,"timeout",Qt::DirectConnection),"drive one actual server poll with both peers ready");
    const auto held=server.diagnostics();
    require(counter(held,"received")==2 && counter(held,"accepted")==1 && counter(held,"queued")==1 &&
        counter(held,"retiring")==1 && counter(held,"retirement_accepted")==0,"same poll retained the replacement and old marker under closed admission");
    preparation_gate->release();poll.start();
    require(wait([&]{return replies.values.contains(prepare) && replies.values.at(prepare).accepted;}),"actual cold admission reopens for the handoff");
}
static void history_handoff(bool replacement_first,bool already_replaced) {
    preparation_gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{preparation_gate};
    auto history=history_contract(3,3);
    if(already_replaced){history.clock.sample_rate=120;history.clock.tick_seconds={1,120};}
    const auto graph=timed_control_graph("control-peer-history-handoff",history);
    auto local=gated_engine({},2);auto& engine=*local;Replies replies(engine);replies.accepted(apply(graph));
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"two-peer History handoff listener");
    NumericRemoteEndpoint old("127.0.0.1",server.port());HistoryHandoffPublisher replacement;
    const auto state=engine.snapshot();
    if(replacement_first)replacement.connect_to(server.port(),graph,state.graph_revision);
    connect(old,&server);
    if(!replacement_first)replacement.connect_to(server.port(),graph,state.graph_revision);
    auto observed=std::make_shared<HistoryHandoffProbe>();
    const auto tap=engine.subscribe_numeric_tap({endpoint(graph,1)}, {},[observed](const auto& row){observed->observe(row);});
    require(tap!=0,"observe committed History handoff events");
    seed_marker_history(engine,old,graph,history);
    require(wait([&]{return observed->original_seen;}),"observe original owning History publication before staging a handoff");
    const auto next=large_history_packet(state,endpoint(graph,1),history,700,43,888,2);
    if(already_replaced){replacement.send(next);verify_replacement_history(engine,graph);old.disconnect_remote();}
    else stage_same_poll_handoff(engine,server,replies,old,replacement,next,replacement_first);
    const auto expected=already_replaced?1U:2U;
    require(wait([&]{return observed->count>=expected && counter(server.diagnostics(),"retiring")==0 && server.diagnostics().value("peer_count").toInt()==1;}),
        "handoff retires old ownership and commits exactly the applicable events");
    const auto zeros=counter(timed_port(engine,0),"zero_frames");
    require(wait([&]{return counter(timed_port(engine,0),"zero_frames")>zeros+2;}),"due sibling advances after the handoff");
    if(already_replaced)require(!timed_port(engine,1).value("missing").toBool(true),"a superseded owner does not start the replacement lane's missing clock");
    verify_replacement_history(engine,graph);
    const auto done=server.diagnostics();
    if(!observed->exact(already_replaced))observed->report(replacement_first,already_replaced);
    require(observed->exact(already_replaced),"known marker precedes replacement; a superseded marker emits nothing");
    require(counter(done,"retirement_accepted")==std::uint64_t(!already_replaced) && counter(done,"retirement_superseded")==std::uint64_t(already_replaced) &&
        counter(done,"accepted")==2 && counter(done,"queued")==0 && counter(done,"dropped")==0 && counter(done,"rejected")==0,
        "both original owning receipts and exact retirement accounting survive without leaks or replay");
    const auto scheduler=engine.scheduler_diagnostics();
    require(counter(scheduler,"peak_ingress")<=counter(scheduler,"ingress_capacity") && counter(scheduler,"failed")==0,
        "handoff uses the prepared executor credits without a downstream failure");
    engine.unsubscribe_numeric_tap(tap);
}
static void history_handoff_orders_known_markers_and_fences_superseded_owners() {
    history_handoff(false,false);history_handoff(true,false);history_handoff(false,true);
}
class OrderedHistoryPeer {
    NumericEngine& engine;
    const domain::NumericProcessingGraph& graph;
    const EndpointIdentity selected;
    const graph_core::ProcessingCapabilities profile;
    remote_numeric::CapabilitySnapshot capabilities;
    QTcpServer listener;
    remote_numeric::Clock clock;
    std::unique_ptr<QTcpSocket> socket;
    std::unique_ptr<desktop::QtTcpByteTransport> transport;
    std::unique_ptr<remote_numeric::nc::Session> session;
    remote_numeric::CodecStorage codec;
    std::shared_ptr<remote_numeric::Arena> arena=std::make_shared<remote_numeric::Arena>(remote_numeric::nd::desktop_limits().frame,0);
    remote_numeric::Binding binding;
    std::uint64_t sequence=1,query_request=0;
    bool ack_pending=false;

    void accept() {
        socket.reset(listener.nextPendingConnection());
        transport=std::make_unique<desktop::QtTcpByteTransport>(*socket);
        auto config=remote_numeric::desktop_session_config();
        config.endpoint_authorized=true;config.device_identity="numeric-desktop";config.client_identity=91;
        config.allow_mutations=false;config.runtime_preflights_reply_envelope=true;
        config.application_capabilities=&profile;config.advertised_capabilities=&capabilities.value;
        engine.with_control_service([&](auto& service){session=std::make_unique<remote_numeric::nc::Session>(config,clock,&service);});
        session->set_packet_handler([](auto packet,void* self){static_cast<OrderedHistoryPeer*>(self)->receive(packet);},this);
    }
    void receive(graph_core::PacketView packet) {
        using namespace remote_numeric;
        if(packet.id!=nd::SubscribeId && packet.id!=nd::QueryId)return;
        nd::Message message;
        require(codec.decode(packet.payload,message)==graph_core::frames::Status::ok,"decode scripted peer request");
        require(remote_numeric::endpoint(message.endpoint)==selected,"History request selected endpoint");
        if(packet.id==nd::QueryId){query_request=message.delivery.request;return;}
        const auto* port=find_port(graph,selected);
        require(port && make_binding(selected,port->contract,std::uint32_t(message.delivery.request),arena,binding)==graph_core::frames::Status::ok,"prepare real History binding");
        auto ack=handshake(binding,session->nonce(),session->identity().session,engine.snapshot().graph_revision,session->identity().epoch);
        ack.delivery.delivery_generation=message.delivery.delivery_generation;
        require(codec.encode(ack,nd::AckId)==graph_core::frames::Status::ok,"encode History bind ACK");
        ack_pending=true;
    }
    void poll() {
        if(!socket && listener.hasPendingConnections())accept();
        if(!socket)return;
        engine.with_control_service([&](auto&){
            const auto result=session->poll(*transport,socket->bytesToWrite());
            if(result!=graph_core::frames::Status::ok && result!=graph_core::frames::Status::would_block)
                std::fprintf(stderr,"ordered History peer status=%d session=%d error=%d socket=%d pending=%lld query=%llu\n",
                    int(result),int(session->state()),int(session->error()),int(socket->state()),(long long)socket->bytesToWrite(),(unsigned long long)query_request);
            require(result==graph_core::frames::Status::ok || result==graph_core::frames::Status::would_block,"scripted History CONTROL poll");
        });
        if(ack_pending && codec.flush(*session)==graph_core::frames::Status::ok)ack_pending=false;
    }
    void append_packet(graph_core::PacketStream& stream,desktop::QtDeviceByteTransport& bytes) {
        require(stream.enqueue(codec.wire_kind,{reinterpret_cast<const std::uint8_t*>(codec.wire.data()),codec.wire_bytes})==graph_core::frames::Status::ok,"frame scripted DATA packet");
        require(stream.flush(bytes).status==graph_core::frames::Status::ok && !stream.pending_bytes(),"append whole DATA packet to one batch");
        codec.wire_bytes=0;
    }
public:
    OrderedHistoryPeer(NumericEngine& engine,const domain::NumericProcessingGraph& graph)
        :engine(engine),graph(graph),selected(endpoint(graph,0)),profile(engine.capabilities()) {
        require(capabilities.assign(graph,profile)==graph_core::frames::Status::ok,"scripted peer real CONTROL capabilities");
        require(bool(remote_numeric::nc::reply_envelope_fits(graph,remote_numeric::control_limits(),capabilities.value)),
            "scripted immutable graph and capabilities fit the same actual Desktop CONTROL reply envelope");
        require(listener.listen(QHostAddress::LocalHost,0),"scripted peer loopback listen");
    }
    quint16 port() const {return listener.serverPort();}
    bool until(const std::function<bool()>& predicate) {return wait([&]{poll();return predicate();});}
    bool awaiting_query() const {return query_request!=0 && !ack_pending && !session->pending_bytes();}

    void reply(const DeliveredNumericFrame& frame,std::uint64_t ordinal,const DeliveredNumericHistoryRow* marker=nullptr) {
        QBuffer batch;require(batch.open(QIODevice::ReadWrite),"open scripted History batch");
        desktop::QtDeviceByteTransport bytes(batch);
        std::array<std::uint8_t,2048> incoming{},outgoing{};
        graph_core::PacketStream stream(incoming,outgoing);
        const auto identity=session->identity();const auto revision=engine.snapshot().graph_revision;
        require(remote_numeric::encode_snapshot(codec,frame,binding,session->nonce(),identity.session,revision,
            ++sequence,std::exchange(query_request,0),identity.epoch,ordinal,3)==graph_core::frames::Status::ok,"encode owning cold History reply");
        append_packet(stream,bytes);
        if(marker){
            require(remote_numeric::encode_delivery(codec,*marker,binding,session->nonce(),identity.session,revision,
                ++sequence,false,identity.epoch)==graph_core::frames::Status::ok,"encode newer live unavailable marker");
            append_packet(stream,bytes);
        }
        require(batch.size()<1200 && socket->write(batch.data())==batch.size(),"send both DATA packets in one small TCP write");
    }
};
static void remote_history_snapshot_precedes_newer_live_unavailable() {
    const std::array contracts{history_contract(3,3)};
    const auto graph=source_graph("ordered-wire-history",contracts);const auto selected=endpoint(graph,0);
    NumericEngine engine;Replies engine_replies(engine);engine_replies.accepted(apply(graph));
    OrderedHistoryPeer peer(engine,graph);
    std::vector<std::uint64_t> events;DeliveredNumericFrame latest;
    NumericRemoteEndpoint remote("127.0.0.1",peer.port());Replies replies(remote);
    remote.set_numeric_history_snapshot_handler([&](auto frame,std::uint64_t ordinal,std::uint64_t filled){
        require(filled==3,"owning snapshot retains exact filled count");events.push_back(ordinal);latest=std::move(frame);
    });
    remote.set_numeric_history_handler([&](const auto& row){
        if(row.event!=NumericHistoryEvent::Unavailable)return;
        require(row.accepted_row_ordinal==707 && row.capacity==3 && row.filled_count==3,"wire marker retains exact History metadata");
        require(row.compact.delivery.epoch==remote.snapshot().epoch && row.compact.delivery.graph_revision==remote.snapshot().graph_revision,"live marker belongs to the same active wire epoch and graph revision");
        events.push_back(0);latest={};
    });
    remote.connect_remote();require(peer.until([&]{return remote.snapshot().epoch!=0;}),"History peer negotiated");
    require(remote.subscribe_numeric_frames({selected}),"History peer subscription");
    auto request=remote.submit(command(EngineCommand::Snapshot));
    require(peer.until([&]{return peer.awaiting_query();}),"solicited History query after binding ACK");
    const auto state=engine.snapshot();const auto first=packet(state,selected,contracts[0],9007199254740993ULL,42);
    DeliveredNumericHistoryRow marker;marker.event=NumericHistoryEvent::Unavailable;
    marker.compact=packet(state,selected,contracts[0],0,43,false);marker.accepted_row_ordinal=707;marker.capacity=marker.filled_count=3;
    peer.reply(first,707,&marker);
    require(peer.until([&]{return events.size()>=2 && replies.values.contains(request);}),"both same-epoch wire events and command reply dispatched");
    require(events==std::vector<std::uint64_t>{707,0} && !latest.frame,"newer unavailable terminal prevents stale History resurrection");
    const auto& frozen=replies.values.at(request);
    require(frozen.accepted && frozen.snapshot.numeric_frames.size()==1,"solicited command still owns its point-in-time result");
    verify(frozen.snapshot.numeric_frames.front(),3,3,9007199254740993ULL);
    request=remote.submit(command(EngineCommand::Snapshot));
    require(peer.until([&]{return peer.awaiting_query();}),"fresh History query after marker");
    peer.reply(packet(state,selected,contracts[0],9007199254741093ULL,44),708);
    require(peer.until([&]{return events.size()>=3 && replies.values.contains(request);}),"fresh owning snapshot restores History");
    require(replies.values.at(request).accepted && events==std::vector<std::uint64_t>{707,0,708},"exact receive order, positive restore and no replay");
    require(latest.delivery.epoch==remote.snapshot().epoch && latest.delivery.graph_revision==remote.snapshot().graph_revision && latest.frame.stamp().source_sequence==44,"restored payload belongs to the current revision and source sequence");
    verify(latest,3,3,9007199254741093ULL);
    remote.set_numeric_history_handler({});
}
static QJsonObject route_state(NumericDesktopHost& host) {
    return host.routing_diagnostics().value("routes").toArray().at(0).toObject();
}
static void router_retires_removed_port_on_same_connection() {
    const std::array remote_contracts{contract(),contract()};
    const auto remote_graph=source_graph("same-session-provider",remote_contracts);
    NumericDesktopHost provider;Replies provider_replies(provider);
    provider_replies.accepted(apply(remote_graph));
    require(provider.listen(QHostAddress::LocalHost,0),"same-session route listener");
    const std::array local_contracts{contract()};const auto graph=source_graph("same-session-consumer",local_contracts);
    NumericDesktopHost host;Replies replies(host);replies.accepted(apply(graph));
    const auto local=endpoint(graph,0),remote=endpoint(remote_graph,1);
    std::vector<std::uint64_t> events;
    host.set_numeric_frame_handler([&](const auto& frame){
        if(!frame.context || frame.context->endpoint!=local)return;
        events.push_back(frame.frame && frame.frame.stamp().available?first_numeric_value(frame):0);
    });
    require(host.subscribe_numeric_frames({local}),"observe local route publications");
    require(host.configure_network(route_to(remote_graph,provider.server_port())),"configure same-TCP route");
    const auto bindings=[&]{return provider.control_diagnostics().value("data_bindings").toInt();};
    require(wait([&]{return bindings()==1;}),"remote route binding is installed");
    feed_owned(provider,1,packet(provider.snapshot(),remote,remote_contracts[1],61,42));
    require(wait([&]{return events==std::vector<std::uint64_t>{61};}),"warm route receives its first real value");
    const auto first=route_state(host);
    const auto sessions=counter(provider.control_diagnostics(),"sessions_created");
    auto removed=remote_graph;removed.nodes.front().outputs.pop_back();
    provider_replies.accepted(apply(removed));
    require(wait([&]{const auto state=route_state(host);return !state.value("available").toBool() &&
        state.value("error").toString().contains("port is missing") && events.size()>=2;}),"removed port retires old data without a TCP disconnect");
    require(events==std::vector<std::uint64_t>{61,0} && bindings()==0,"one ordered unavailable follows the original accepted frame");
    provider_replies.accepted(apply(remote_graph));
    require(wait([&]{return bindings()==1;}),"the restored port is selected in the same session");
    feed_owned(provider,1,packet(provider.snapshot(),remote,remote_contracts[1],73,43,true));
    require(wait([&]{return events.size()>=3 && route_state(host).value("error").toString().isEmpty();}),"the first new frame restores the route and clears the error");
    const auto restored=route_state(host);
    require(events==std::vector<std::uint64_t>{61,0,73} && restored.value("available").toBool() &&
        counter(restored,"accepted")==counter(first,"accepted")+1 && counter(provider.control_diagnostics(),"sessions_created")==sessions,
        "no duplicate deliveries or replacement CONTROL session");
    host.set_numeric_frame_handler({});
}
static QJsonObject many_routes(const domain::NumericProcessingGraph& graph,quint16 port,int count) {
    QJsonArray routes;
    for(int i=0;i<count;++i) {
        const QJsonObject endpoint{{"graph_id",QString::fromStdString(graph.graph_id)},{"node_id",i},
            {"direction","output"},{"port_index",0}};
        routes.append(QJsonObject{{"node_id",i},{"host","127.0.0.1"},{"port",int(port)},{"remote_endpoint",endpoint}});
    }
    return {{"network",QJsonObject{{"routes",routes}}}};
}
static domain::NumericProcessingGraph wide_route_graph(std::string id,const NumericContract& numeric) {
    auto graph=source_graph(std::move(id),std::span(&numeric,1));
    const auto input=graph.nodes.front();
    for(int node_id=1;node_id<61;++node_id) {
        auto next=input;next.id=node_id;graph.nodes.push_back(std::move(next));
    }
    return graph;
}
static void router_keeps_admitted_bindings_on_budget_refusal() {
    const auto numeric=contract();
    const auto remote_graph=wide_route_graph("wide-route-provider",numeric);
    NumericDesktopHost provider;Replies provider_replies(provider);
    provider_replies.accepted(apply(remote_graph));
    require(provider.listen(QHostAddress::LocalHost,0),"wide route listener");
    const auto graph=wide_route_graph("wide-route-consumer",numeric);
    NumericDesktopHost host;Replies replies(host);replies.accepted(apply(graph));
    const auto selected=endpoint(graph,0),remote=endpoint(remote_graph,0);
    std::uint64_t received=0;
    host.set_numeric_frame_handler([&](const auto& frame){
        if(frame.context && frame.context->endpoint==selected && frame.frame && frame.frame.stamp().available)
            received=first_numeric_value(frame);
    });
    require(host.subscribe_numeric_frames({selected}),"observe the retained route");
    const auto initial=many_routes(remote_graph,provider.server_port(),60);
    require(host.configure_network(initial),"request the initial sixty routes");
    const auto bindings=[&]{return provider.control_diagnostics().value("data_bindings").toInt();};
    require(wait([&]{return bindings()==60;},6000),"establish the first sixty DATA bindings");
    feed_owned(provider,0,packet(provider.snapshot(),remote,numeric,41,1));
    require(wait([&]{return received==41;}),"initial test route is active");
    require(host.configure_network(many_routes(remote_graph,provider.server_port(),61)),"request a one-port expansion");
    require(wait([&]{
        const auto routes=host.routing_diagnostics().value("routes").toArray();
        return routes.size()==61 && routes.at(60).toObject().value("error").toString().contains("budget exhausted");
    }),"failed local reservation is visible for the new route");
    feed_owned(provider,0,packet(provider.snapshot(),remote,numeric,43,2));
    require(wait([&]{return received==43;}) && bindings()==60 && route_state(host).value("error").toString().isEmpty(),
        "the refused expansion leaves the prior bindings live");
    require(host.configure_network(initial),"restore the accepted demand");
    require(wait([&]{return host.routing_diagnostics().value("error").toString().isEmpty();}) && bindings()==60,
        "returning to admitted demand clears the reservation warning without discarding bindings");
    host.set_numeric_frame_handler({});
}
static void router_preserves_replacement_behind_pending_disconnect() {
    const std::array remote_contracts{history_contract(4,2),history_contract(3,3)};
    const auto remote_graph=source_graph("cold-router-provider",remote_contracts);NumericDesktopHost provider;Replies provider_replies(provider);
    provider_replies.accepted(apply(remote_graph));require(provider.listen(QHostAddress::LocalHost,0),"router provider listener");
    feed_owned(provider,1,packet(provider.snapshot(),endpoint(remote_graph,1),remote_contracts[1],60,42),707,3);
    preparation_gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{preparation_gate};
    const std::array local_contracts{remote_contracts[1]};const auto graph=source_graph("cold-router-local",local_contracts);
    const auto local=endpoint(graph,0);
    std::vector<std::pair<NumericHistoryEvent,std::uint64_t>> events;
    NumericDesktopHost host({},QString{},8213,{},nullptr,gated_engine);Replies replies(host);replies.accepted(apply(graph));
    host.set_numeric_history_handler([&](const auto& row){if(row.compact.context && row.compact.context->endpoint==local)
        events.emplace_back(row.event,row.accepted_row_ordinal);});
    require(host.subscribe_numeric_frames({local}),"observe ordered local History publications");
    require(host.configure_network(route_to(remote_graph,provider.server_port())),"remote port1 explicitly maps to sole local0");
    verify(query(host,local,707,3),3,3,60);
    require(wait([&]{return std::find(events.begin(),events.end(),std::pair{NumericHistoryEvent::Row,std::uint64_t{707}})!=events.end();}),"initial owning History is published");
    events.clear();const auto request=hold_prepare(host);const auto before=route_state(host);
    const auto accepted=counter(before,"accepted"),rejected=counter(before,"rejected");
    const auto provider_port=provider.server_port();provider.close_server();
    require(wait([&]{return route_state(host).value("pending_unavailable").toBool();}),"router retains disconnect while admission is closed");
    feed_owned(provider,1,packet(provider.snapshot(),endpoint(remote_graph,1),remote_contracts[1],140,43,true,1),708,3);
    require(provider.listen(QHostAddress::LocalHost,provider_port),"provider restarts on the existing route address");
    require(wait([&]{return route_state(host).value("queued").toInt()==1;}),"first replacement is owned behind the blocked marker");
    const auto held=route_state(host);
    require(held.value("pending_unavailable").toBool() && counter(held,"accepted")==accepted && counter(held,"rejected")==rejected && events.empty(),"closed admission neither loses nor prematurely publishes the replacement");
    preparation_gate->release();
    require(wait([&]{return replies.values.contains(request);}) && replies.values.at(request).accepted,"router consumer cold Prepare completed");
    verify(query(host,local,708,3),3,3,140);
    require(wait([&]{return events.size()>=2;}),"local History publishes marker and the single replacement");
    require(events==std::vector<std::pair<NumericHistoryEvent,std::uint64_t>>{{NumericHistoryEvent::Unavailable,707},{NumericHistoryEvent::Row,708}},"disconnect commits before the first replacement without replay");
    const auto done=route_state(host);
    require(!done.value("pending_unavailable").toBool() && done.value("local_port").toInt(-1)==0 && done.value("queued").toInt()==0,"route drains marker and owner on the correct local port");
    require(counter(done,"accepted")==accepted+1 && counter(done,"rejected")==rejected && counter(done,"history_ordinal")==708,"first owning replacement reaches Core exactly once");
    host.set_numeric_history_handler({});
}
static void large_projection_shares_fanout_and_leaves_other_branch_running() {
    auto probe=std::make_shared<CopyProbe>();cold_fixture::Release release{probe->gate};
    NumericEngine engine({},nullptr,{},4*1024*1024,4,probe->hooks(probe));Replies replies(engine);
    constexpr std::size_t elements=131072;const auto graph=independent_graph(elements);replies.accepted(apply(graph));
    FrameProbe tap(engine,sink(graph));const EndpointIdentity other{graph.graph_id,3,PortDirection::Input,0};FrameProbe small(engine,other);
    DeliveredNumericFrame preview;engine.set_numeric_frame_handler([&](auto frame){preview=std::move(frame);});
    require(engine.subscribe_numeric_frames({sink(graph)}),"large publication preview plus transport fanout");
    feed(engine,elements,1,800);
    require(wait([&]{return probe->gate->entered.load();}),"actual large projection is held before its payload copy");
    const auto snapshot=replies.submit(command(EngineCommand::Snapshot));
    require(snapshot.accepted && !probe->gate->timed_out,"coordinator answers Snapshot while worker projection is held");
    feed(engine,1,2,123,2);require(wait([&]{return small.equals(123);}),"independent branch dispatch, commit and owning delivery continue");
    require(!tap.available() && !preview.frame,"no borrowed publication escapes the held projector");
    probe->gate->release();require(wait([&]{return tap.equals(800) && preview.frame;}),"large owning publication delivered after worker acknowledgement");
    require(probe->large_copies==1 && storage(tap.latest())==storage(preview),"exactly one large retained snapshot shared by preview and tap");
    require(value(preview,elements-1)==800+elements-1,"large payload bitexact through shared projection");
    require(preview.context->contract.matches(tap.latest().context->contract) && preview.frame.stamp().sequence==1 && preview.frame.stamp().source_sequence==1,"shared publication preserves contract and source lineage");
    const auto reserved=counter(engine.scheduler_diagnostics(),"prepared_reserved_bytes");
    preview={};
    for(std::uint64_t i=0;i<160;++i){feed(engine,elements,i+3,900+i);require(wait([&]{return tap.equals(900+i);}),"bounded projection slots recover on every owner completion");preview={};}
    const auto diagnostics=engine.scheduler_diagnostics();
    require(counter(diagnostics,"failed")==0 && counter(diagnostics,"active_tasks")==0,"observation retention leaves DSP terminal status clean and drains all records");
    require(counter(diagnostics,"prepared_reserved_bytes")==reserved && counter(diagnostics,"active_projections")==0 && counter(diagnostics,"peak_projections")<=counter(diagnostics,"projection_capacity"),"long-run projection reservation and credits reach a bounded plateau");
    require(probe->large_copies==161,"preview and tap never duplicate any large publication copy");
}
static bool history_copy_pinned(const NumericEngine& engine) {
    return engine.scheduler_diagnostics().value("history_read_pin").toObject().value("active").toBool();
}
static void verify_cancelled_query_releases_after_ack(NumericEngine& engine,const EndpointIdentity& target,const std::shared_ptr<CopyProbe>& probe) {
    probe->gate=std::make_shared<cold_fixture::Gate>();probe->large_copies=0;cold_fixture::Release release{probe->gate};
    const NumericEngine::QueryIdentity cancelled{{},814},next{{},815};
    DeliveredNumericFrame frame;std::uint64_t ordinal=0,filled=0;
    const auto query=[&](NumericEngine::QueryIdentity owner){return engine.query_numeric(target,frame,&ordinal,&filled,nullptr,owner);};
    require(wait([&]{query(cancelled);return probe->gate->entered.load();}),"owner has an actual active History copy to cancel");
    engine.cancel_numeric_queries(cancelled);
    require(history_copy_pinned(engine) && query(next)==SessionStatus::would_block,
        "cancelled copy keeps its local pin until the participant acknowledges");
    probe->gate->release();
    require(wait([&]{return !history_copy_pinned(engine);}),"cancelled owner releases the pin after acknowledgement");
    require(!frame.frame && query(next)==SessionStatus::would_block,"cancelled copy cannot publish or be reused as the next owner's result");
    require(wait([&]{return query(next)==SessionStatus::ok;}) && ordinal==708 && filled==128 && probe->large_copies==2,
        "next owner runs its own bounded copy and receives exact History");
    verify(frame,128,512,710);
}
static domain::NumericProcessingGraph history_with_independent_branch(const NumericContract& history) {
    auto graph=source_graph("cold-owning-query",std::span(&history,1));
    auto sibling=transport_fixture::graph(graph.graph_id);
    sibling.nodes[0].id=2;sibling.nodes[1].id=3;
    graph.nodes.push_back(std::move(sibling.nodes[0]));graph.nodes.push_back(std::move(sibling.nodes[1]));
    graph.edges.push_back({2,3,0,0});
    return graph;
}
static void feed_during_history_copy(NumericEngine& engine,const domain::NumericProcessingGraph& graph,const NumericContract& history) {
    FrameProbe sibling(engine,{graph.graph_id,3,PortDirection::Input,0});
    const auto next=large_history_packet(engine.snapshot(),endpoint(graph,0),history,710,43,0,1,1);
    require(engine.feed_owned_frame(0,FrameLeaseAccess::lease(next.frame),708,next.context->retention_owner,128,0)==graph_core::frames::Status::ok,
        "scheduler accepts a successor for the pinned History endpoint");
    feed(engine,1,2,123,2);
    require(wait([&]{return sibling.equals(123);}) && history_copy_pinned(engine),"independent branch commits while the owning copy is paused");
}
static void full_history_query_copies_on_bounded_cold_participant() {
    auto probe=std::make_shared<CopyProbe>();cold_fixture::Release release{probe->gate};
    NumericEngine engine({},nullptr,{},4*1024*1024,2,probe->hooks(probe));Replies replies(engine);
    const auto c=history_contract(128,512);const auto graph=history_with_independent_branch(c);replies.accepted(apply(graph));
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"independent peer for cold query cancellation");
    NumericRemoteEndpoint peer("127.0.0.1",server.port());connect(peer,&server);
    const auto input=large_history_packet(engine.snapshot(),endpoint(graph,0),c);
    auto status=engine.feed_owned_frame(0,FrameLeaseAccess::lease(input.frame),707,input.context->retention_owner,128,0);
    require(status==graph_core::frames::Status::ok,"large external History accepted");
    DeliveredNumericFrame result;std::uint64_t ordinal=0,filled=0;
    const NumericEngine::QueryIdentity owner{{},812},foreign{{},813};
    const auto query=[&]{return engine.query_numeric(endpoint(graph,0),result,&ordinal,&filled,nullptr,owner);};
    require(wait([&]{query();return probe->gate->entered.load();}),"full History query reaches bounded cold copy");
    peer.disconnect_remote();
    require(wait([&]{return server.diagnostics().value("peer_count").toInt()==0;}),"unrelated real peer retires during the held copy");
    engine.cancel_numeric_queries(foreign);
    require(history_copy_pinned(engine) && !engine.scheduler_diagnostics().value("admission_closed").toBool(),
        "foreign cancellation leaves the local pin and ingress stays open");
    feed_during_history_copy(engine,graph,c);
    require(replies.submit(command(EngineCommand::Snapshot)).accepted && !probe->gate->timed_out,"Snapshot does not wait for full History memcpy");
    require(!result.frame,"no bare query spans are delivered asynchronously");probe->gate->release();
    require(wait([&]{return !history_copy_pinned(engine);}),"the actual History acknowledgement releases its pin");
    DeliveredNumericFrame unrelated;
    require(engine.query_numeric(endpoint(graph,0),unrelated,nullptr,nullptr,nullptr,foreign)==SessionStatus::would_block && !unrelated.frame,
        "only the original request can consume an acknowledged History result");
    require(query()==SessionStatus::ok,"cold query publishes one owning result to its owner");
    require(ordinal==707 && filled==128 && probe->large_copies==1,"cold query preserves History metadata with one copy");
    verify(result,128,512,90);
    verify_cancelled_query_releases_after_ack(engine,endpoint(graph,0),probe);
}
static void query_cancel_cannot_reopen_an_admitted_graph_transition() {
    PublicationFixture run(false,false);
    run.send(42,111,1,707);
    require(wait([&]{return run.copy->gate->entered.load();}),"hold an accepted real projection before graph drain");
    auto request=apply(run.graph);request.kind=EngineCommand::PrepareGraph;
    const auto id=run.engine.submit(request);
    require(id && wait([&]{return run.engine.scheduler_diagnostics().value("admission_closed").toBool();}),"graph command closes admission while the accepted projection drains");
    run.engine.cancel_numeric_queries();
    const auto next=packet(run.engine.snapshot(),endpoint(run.graph,1),contract(),55,91);
    const auto submit=[&]{return graph_core::frames::Status(run.engine.feed_owned_frame(0,FrameLeaseAccess::lease(next.frame),{},next.context->retention_owner,{},1));};
    require(submit()==graph_core::frames::Status::would_block && !run.copy->gate->timed_out,"query cancellation cannot admit new DATA across the graph drain");
    run.copy->gate->release();
    require(wait([&]{return run.replies.values.contains(id) && run.replies.values.at(id).accepted;}),"only accepted work drains before Prepare completes");
    require(wait([&]{return submit()==graph_core::frames::Status::ok;}),"original refused DATA enters once after the graph hold ends");
    require(wait([&]{return run.log.independent==91;}),"the retained DATA publishes on its actual endpoint");
}
static void retained_observers_exhaust_only_observation_pool_then_recover() {
    NumericEngine engine;Replies replies(engine);const auto graph=fanout_graph();replies.accepted(apply(graph));
    std::array<DeliveredNumericFrame,9> held;std::array<bool,9> seen{};std::vector<EndpointIdentity> endpoints;
    for(int node=1;node<=9;++node)endpoints.push_back({graph.graph_id,node,PortDirection::Input,0});
    const auto tap=engine.subscribe_numeric_tap(endpoints,[&](DeliveredNumericFrame frame){
        const auto index=std::size_t(frame.context->endpoint.node-1);held[index]=std::move(frame);seen[index]=true;
    },{});
    require(tap!=0,"one bounded transport observer holds nine independent publications");feed(engine,131072,1,700);
    require(wait([&]{return std::all_of(seen.begin(),seen.end(),[](bool value){return value;});}),"every observer gets success or an explicit retention failure");
    const auto failed=std::find_if(held.begin(),held.end(),[](const auto& frame){return frame.status==SessionStatus::exhausted;});
    require(failed!=held.end() && !failed->frame,"bounded eight-slot large pool refuses excess observation without borrowed fallback");
    require(counter(engine.scheduler_diagnostics(),"failed")==0,"retention failure does not rewrite accepted DSP completion");
    const auto target=failed->context->endpoint;for(auto& frame:held)frame={};seen.fill(false);
    engine.update_numeric_tap(tap,{target});feed(engine,131072,2,900);
    const auto index=std::size_t(target.node-1);
    require(wait([&]{return seen[index] && held[index].status==SessionStatus::ok && bool(held[index].frame);}),"released bounded observation leases restore delivery on the previously failed endpoint");
    require(value(held[index],131071)==900+131071 && counter(engine.scheduler_diagnostics(),"active_projections")==0,"recovery payload exact and projection credits acknowledged");
    require(held[index].frame.stamp().discontinuity,"retention loss is explicit on the next successful owning publication");
    engine.unsubscribe_numeric_tap(tap);
}
static void both_projection_modes(auto run) {
    std::exception_ptr first;
    for(const bool history:{false,true})try{run(history);}
    catch(const std::exception& error){
        std::fprintf(stderr,"%s App projection: %s\n",history?"History":"Matrix",error.what());
        if(!first)first=std::current_exception();
    }
    if(first)std::rethrow_exception(first);
}
static void same_endpoint_projection_frontier_preserves_order() {
    both_projection_modes([](bool history){
        PublicationFixture run(history,false);const auto revision=run.engine.snapshot().graph_revision;
        run.send(42,111,1,707);
        require(wait([&]{return run.copy->gate->entered.load();}),"first actual endpoint copy held on a compute worker");
        run.send(43,111,1,708);run.other_endpoint();
        require(wait([&]{return run.copy->finished.load()==1;}),"second actual copy physically finishes before the held first copy");
        settle(20);
        require(run.log.sequences.empty() && run.log.preview==0,"same endpoint physical completion cannot bypass its publication frontier");
        require(run.replies.submit(command(EngineCommand::Snapshot)).accepted && run.engine.snapshot().compute_workers==2,"two-worker coordinator stays responsive while ordered result waits");
        run.copy->gate->release();
        require(wait([&]{return run.log.sequences.size()==2 && run.log.preview==43 && counter(run.engine.scheduler_diagnostics(),"active_projections")==0;}),"both ordered owning deliveries complete and release projection credits");
        require(run.log.sequences==std::vector<std::uint64_t>{42,43},"tap publication order follows the endpoint frontier, not physical worker acknowledgements");
        if(history)require(run.log.ordinals==std::vector<std::uint64_t>{707,708},"compact History row ordinal order cannot reverse");
        const auto latest=run.query_latest();
        require(latest.frame.stamp().source_sequence==43 && latest.frame.stamp().generation==1,"latest owning snapshot cannot regress to the older completed copy");
        require(first_numeric_value(latest)==4300 && first_numeric_value(run.log.latest)==4300+(history?127*1024:0) && first_numeric_value(run.log.preview_latest)==first_numeric_value(run.log.latest),"latest, ordered tap and preview retain the second frame's actual payload");
        require(run.engine.snapshot().graph_revision==revision && counter(run.engine.scheduler_diagnostics(),"active_tasks")==0,"projection frontier drains without changing the working graph revision");
        require(run.log.late_unavailable==0 && !run.copy->gate->timed_out,"ordered publications do not invent unavailable markers");
    });
    std::fprintf(stdout,"APP_PROJECTION_FRONTIER_PROOF {\"workers\":2,\"modes\":[\"matrix\",\"history\"],\"reverse_finish_observed\":true,\"ordered_tap\":true,\"latest\":true,\"independent_progress\":true,\"credits_reclaimed\":true}\n");
}
static void source_restart_discards_late_projection() {
    both_projection_modes([](bool history){
        PublicationFixture run(history,true);const auto revision=run.engine.snapshot().graph_revision;
        run.send(42,111,1,707);
        require(wait([&]{return run.copy->gate->entered.load();}),"old real producer generation copy is held");
        run.send(1,222,2,900);run.other_endpoint();
        require(wait([&]{return run.copy->finished.load()==1 && run.log.current_seen && run.log.preview==1;}),"new real producer/generation publishes independently of the stale held copy");
        require(run.log.sequences==std::vector<std::uint64_t>{1} && run.engine.snapshot().graph_revision==revision,"actual restart keeps graph revision and exposes only the new source lineage");
        require(run.replies.submit(command(EngineCommand::Snapshot)).accepted,"owner remains responsive across a held stale source publication");
        run.copy->gate->release();
        require(wait([&]{return run.copy->finished.load()==2 && counter(run.engine.scheduler_diagnostics(),"active_projections")==0 && counter(run.engine.scheduler_diagnostics(),"active_tasks")==0;}),"late old worker acknowledges and releases all projection and parent credits");
        settle(40);
        require(run.log.sequences==std::vector<std::uint64_t>{1} && run.log.preview==1,"late stale acknowledgement never publishes the old payload over the current frame");
        require(run.log.late_unavailable==0,"discard terminal never becomes a late unavailable marker over the new producer");
        if(history)require(run.log.ordinals==std::vector<std::uint64_t>{900},"old History row does not re-enter the current producer's ordinal stream");
        const auto latest=run.query_latest();
        require(latest.frame.stamp().source_sequence==1 && latest.frame.stamp().producer_epoch==222 && latest.frame.stamp().generation==2,"latest matrix/History snapshot retains the new real source identity");
        require(first_numeric_value(latest)==100 && first_numeric_value(run.log.latest)==100+(history?127*1024:0) && first_numeric_value(run.log.preview_latest)==first_numeric_value(run.log.latest),"late old payload cannot replace current query, tap or preview data");
        require(!run.copy->gate->timed_out && counter(run.engine.scheduler_diagnostics(),"failed")==0,"stale observation cleanup does not rewrite DSP status");
    });
    std::fprintf(stdout,"APP_PROJECTION_RESTART_PROOF {\"workers\":2,\"modes\":[\"matrix\",\"history\"],\"real_producer_restart\":true,\"late_payload_suppressed\":true,\"late_unavailable_suppressed\":true,\"latest\":true,\"independent_progress\":true,\"credits_reclaimed\":true}\n");
}
static void projection_pressure_cutoff_retires_older_results() {
    both_projection_modes([](bool history){
        PublicationFixture run(history,false);run.send(42,111,1,707);
        require(wait([&]{return run.copy->gate->entered.load();}),"pressure scenario holds the oldest real copy");
        const auto prior_unavailable=run.log.unavailable;
        for(std::uint64_t sequence=43;sequence<=58;++sequence)run.send(sequence,111,1,sequence+665);
        require(wait([&]{return run.copy->started==16 && run.copy->attempts_finished==15 && run.log.unavailable>prior_unavailable;}),"sixteen occupied App slots and a seventeenth real publication produce a newer unavailable barrier");
        settle(40);const auto marker_count=run.log.unavailable;
        require(run.log.sequences.empty() && !run.log.latest.frame && !run.log.preview_latest.frame,"new unavailable marker precedes all held older observation results");
        if(history)require(run.log.last_unavailable_ordinal==723,"pressure marker identifies the newest actual History ordinal");
        require(run.replies.submit(command(EngineCommand::Snapshot)).accepted,"full observation frontier leaves coordinator responsive");
        run.copy->gate->release();
        require(wait([&]{return run.copy->attempts_finished==16 && counter(run.engine.scheduler_diagnostics(),"active_projections")==0 && counter(run.engine.scheduler_diagnostics(),"active_tasks")==0;}),"all obsolete accepted results acknowledge and release their bounded records");
        settle(40);
        require(run.log.sequences.empty() && run.log.unavailable==marker_count && !run.log.latest.frame && !run.log.preview_latest.frame,"older payloads and older retention errors cannot overwrite the newer admission-loss marker");
        if(!history){DeliveredNumericFrame latest;require(run.engine.query_numeric(endpoint(run.graph,0),latest)==SessionStatus::unavailable,"latest matrix cache remains unavailable after obsolete physical completions");}
        run.send(59,111,1,724);
        require(wait([&]{return run.log.sequences==std::vector<std::uint64_t>{59} && run.log.preview==59 && counter(run.engine.scheduler_diagnostics(),"active_projections")==0;}),"fresh admission after the cutoff restores owning tap and preview delivery");
        require(run.log.latest.frame.stamp().discontinuity && run.log.preview_latest.frame.stamp().discontinuity,"observation-loss recovery carries the explicit discontinuity");
        const auto latest=run.query_latest();
        require(latest.frame.stamp().source_sequence==59 && first_numeric_value(latest)==5900,"latest query recovers to the fresh actual payload, never an older completed result");
        require(!run.copy->gate->timed_out && counter(run.engine.scheduler_diagnostics(),"failed")==0,"pressure retirement preserves DSP success and bounded copy lifetime");
    });
    std::fprintf(stdout,"APP_PROJECTION_PRESSURE_PROOF {\"workers\":2,\"modes\":[\"matrix\",\"history\"],\"occupied_slots\":16,\"newer_unavailable_before_old_ack\":true,\"older_results_suppressed\":true,\"latest\":true,\"fresh_recovery\":true,\"credits_reclaimed\":true}\n");
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const std::array cases{control_retains_notaccepted_data_and_disconnect_marker,timed_sibling_yields_to_owned_control_data_after_cold_reopen,
        marker_only_disconnect_survives_due_sibling_after_cold_reopen,
        history_handoff_orders_known_markers_and_fences_superseded_owners,
        remote_history_snapshot_precedes_newer_live_unavailable,
        control_refuses_stale_data_selection_clear,
        router_retires_removed_port_on_same_connection,
        router_keeps_admitted_bindings_on_budget_refusal,
        router_preserves_replacement_behind_pending_disconnect,large_projection_shares_fanout_and_leaves_other_branch_running,
        full_history_query_copies_on_bounded_cold_participant,query_cancel_cannot_reopen_an_admitted_graph_transition,
        retained_observers_exhaust_only_observation_pool_then_recover,
        same_endpoint_projection_frontier_preserves_order,source_restart_discards_late_projection,projection_pressure_cutoff_retires_older_results};
    bool failed=false;
    for(const auto& scenario:cases)try{scenario();}
    catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());failed=true;}
    return failed?1:0;
}
