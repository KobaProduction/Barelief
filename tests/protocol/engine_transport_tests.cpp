#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include "../support/numeric_transport_fixture.h"
#include <cstdio>
#include <core_app/numeric_default_graph.h>
#include <control/numeric_remote_support.h>
using namespace transport_fixture;
struct SubscriptionWireClient {
    remote_numeric::Clock clock;QTcpSocket socket;desktop::QtTcpByteTransport transport{socket};
    static remote_numeric::nc::SessionConfig config() {
        auto value=remote_numeric::desktop_session_config();value.endpoint_authorized=true;value.device_identity="numeric-desktop";return value;
    }
    remote_numeric::nc::Session client{config(),clock};
    remote_numeric::CodecStorage codec;
    std::vector<std::pair<std::uint64_t,std::uint64_t>> acknowledgements;
    explicit SubscriptionWireClient(quint16 port) {
        client.set_packet_handler([](graph_core::PacketView packet,void* user){static_cast<SubscriptionWireClient*>(user)->packet(packet);},this);
        socket.connectToHost(QHostAddress::LocalHost,port);
        require(wait([&]{return socket.state()==QAbstractSocket::ConnectedState;}),"subscription wire connection");
        require(client.open(71)==graph_core::frames::Status::ok,"subscription wire negotiation");
        require(wait([&]{poll();return client.state()==remote_numeric::nc::SessionState::Ready;}),"subscription wire ready");
    }
    void poll() {
        const auto status=client.poll(transport,socket.bytesToWrite());
        require(status==graph_core::frames::Status::ok || status==graph_core::frames::Status::would_block,"subscription wire poll");
    }
    void packet(graph_core::PacketView packet) {
        if(packet.id!=remote_numeric::nd::AckId)return;
        remote_numeric::nd::Message message;
        require(codec.decode(packet.payload,message)==graph_core::frames::Status::ok,"subscription ACK decode");
        acknowledgements.emplace_back(message.delivery.request,message.delivery.delivery_generation);
    }
    void send(const remote_numeric::nd::Message& message) {
        require(codec.encode(message,remote_numeric::nd::SubscribeId)==graph_core::frames::Status::ok,"subscription wire encode");
        require(wait([&]{
            const auto status=codec.flush(client);require(status==graph_core::frames::Status::ok || status==graph_core::frames::Status::would_block,"subscription wire flush");
            poll();return !codec.wire_bytes && !client.pending_bytes();
        }),"subscription wire send");
    }
    void expect(std::size_t count,std::uint64_t request,std::uint64_t generation) {
        require(wait([&]{poll();return acknowledgements.size()>=count;}),"subscription ACK timeout");
        require(acknowledgements.size()==count && acknowledgements.back()==std::pair{request,generation},"rejected subscription changed active generation/binding");
    }
};
static void subscription_rejection_is_atomic() {
    NumericEngine engine;Replies replies(engine);auto g=graph("selection");replies.accepted(apply(g));
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"subscription rejection server");
    SubscriptionWireClient peer(server.port());
    auto limits=remote_numeric::nd::desktop_limits().frame;
    auto arena=std::make_shared<remote_numeric::Arena>(limits,0);remote_numeric::Binding binding;
    require(remote_numeric::make_binding(sink(g),g.nodes[1].inputs[0].contract,1,arena,binding)==graph_core::frames::Status::ok,"subscription wire binding");
    auto selected=remote_numeric::handshake(binding,peer.client.nonce(),peer.client.identity().session,engine.snapshot().graph_revision,peer.client.identity().epoch);
    selected.delivery.delivery_generation=1;peer.send(selected);peer.expect(1,1,1);
    auto invalid=selected;invalid.delivery.delivery_generation=2;invalid.delivery.request=2;invalid.values=graph_core::frames::ValueDomain::AnyIeee;
    peer.send(invalid);peer.send(selected);peer.expect(2,1,1);
    invalid=selected;invalid.delivery.request=3;peer.send(invalid);peer.send(selected);peer.expect(3,1,1);
    auto next=selected;next.delivery.delivery_generation=2;next.delivery.request=2;peer.send(next);peer.expect(4,2,2);
    peer.send(selected);peer.send(next);peer.expect(5,2,2);
}
static void fifo_and_cancellation_regressions() {
    NumericEngine engine;Replies replies(engine);const auto g=graph("fifo");replies.accepted(apply(g));
    std::vector<std::uint64_t> received;bool recovery_gap=false;
    const auto token=engine.subscribe_numeric_tap({sink(g)},[&](auto frame){if(frame.frame){received.push_back(pipeline::frame_view(frame.frame).stamp.source_sequence);if(received.back()==130)recovery_gap=pipeline::frame_view(frame.frame).stamp.discontinuity;}},{});
    // Retry ingress and run coordinator commits without draining the tap timer.
    for(std::uint64_t sequence=1;sequence<=129;++sequence)feed(engine,1,sequence,sequence,0,&engine);
    await_terminal(engine,129,&engine);
    require(wait([&]{return received.size()==64;}),"FIFO lost admitted frame batch");
    for(std::size_t index=0;index<64;++index)require(received[index]==index+1,"FIFO processing frames reordered/coalesced");
    feed(engine,1,130,130);require(wait([&]{return received.size()==65;}),"FIFO recovery frame");require(recovery_gap,"real FIFO overflow was silent");engine.unsubscribe_numeric_tap(token);
    unsigned cancelled_calls=0,first_calls=0;std::uint64_t cancelled=0;
    const auto first=engine.subscribe_numeric_tap({sink(g)},[&](auto){++first_calls;engine.unsubscribe_numeric_tap(cancelled);},{});
    cancelled=engine.subscribe_numeric_tap({sink(g)},[&](auto){++cancelled_calls;},{});feed(engine,1,131,131);
    require(wait([&]{return first_calls==1;}),"cancellation first callback");require(cancelled_calls==0,"copied tap invoked after unsubscribe");engine.unsubscribe_numeric_tap(first);
}
static void ratio_json_regression() {
    auto g=graph("ratio");g.execution_interval={9007199254740993LL,9007199254740994ULL};QByteArray encoded;
    require(bool(desktop::encode_numeric_graph(g,encoded)),"exact rational encoding");domain::NumericProcessingGraph restored;
    require(bool(desktop::decode_numeric_graph(encoded,restored))&&restored.execution_interval.numerator==g.execution_interval.numerator&&restored.execution_interval.denominator==g.execution_interval.denominator,"exact rational JSON changed");
    auto document=QJsonDocument::fromJson(encoded).object();document.remove("execution_interval");
    require(bool(desktop::decode_numeric_graph(QJsonDocument(document).toJson(),restored))&&restored.execution_interval.numerator==1&&restored.execution_interval.denominator==120,"missing policy default");
    for(const Ratio bad:std::array{Ratio{0,1},Ratio{1,0},Ratio{2,120},Ratio{61,1}}){g.execution_interval=bad;require(!desktop::encode_numeric_graph(g,encoded),"invalid JSON policy accepted");}
}
static void queue_endpoint_loss_regression() {
    NumericEngine engine;Replies replies(engine);const auto g=graph("queue");replies.accepted(apply(g));DeliveredNumericFrame retained;
    const auto token=engine.subscribe_numeric_tap({sink(g)},[&](auto frame){retained=std::move(frame);},{});feed(engine,1,1,1);require(wait([&]{return bool(retained.frame);}),"queue ownership fixture");feed(engine,1,2,2);require(wait([&]{return pipeline::frame_view(retained.frame).stamp.source_sequence==2;}),"queue steady frame");engine.unsubscribe_numeric_tap(token);
    auto second=retained;auto context=std::make_shared<NumericDeliveryContext>(*retained.context);context->endpoint.node=2;second.context=std::move(context);
    std::deque<remote_numeric::Queued> queue;remote_numeric::DeliveryLosses losses;
    for(unsigned i=0;i<remote_numeric::OrdinaryQueueSize;++i)require(remote_numeric::enqueue_delivery(queue,retained,losses)==remote_numeric::EnqueueResult::Appended,"queue FIFO capacity");
    require(remote_numeric::enqueue_delivery(queue,retained,losses)==remote_numeric::EnqueueResult::Overflow&&queue.size()==remote_numeric::OrdinaryQueueSize,"queue overflow changed admitted owners");
    queue.pop_front();require(remote_numeric::enqueue_delivery(queue,second,losses)==remote_numeric::EnqueueResult::Appended&&!pipeline::frame_view(std::get<DeliveredNumericFrame>(queue.back()).frame).stamp.discontinuity,"overflow leaked to unrelated endpoint");
    queue.clear();require(remote_numeric::enqueue_delivery(queue,retained,losses)==remote_numeric::EnqueueResult::Appended&&pipeline::frame_view(std::get<DeliveredNumericFrame>(queue.back()).frame).stamp.discontinuity,"endpoint recovery missing gap");
    require(!pipeline::frame_view(retained.frame).stamp.discontinuity,"gap mutated shared immutable producer frame");
}
static void remote_terminal_cancellation() {
    NumericEngine engine;Replies replies(engine);const auto g=graph("terminal");replies.accepted(apply(g));NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"terminal server");
    NumericRemoteEndpoint remote("127.0.0.1",server.port());connect(remote,&server);unsigned live=0,terminal=0;
    require(remote.subscribe_numeric_frames({sink(g),{g.graph_id,0,pipeline::PortDirection::Output,0}}),"two terminal bindings");
    remote.set_numeric_frame_handler([&](auto frame){if(frame.frame&&pipeline::frame_view(frame.frame).stamp.available)++live;else {++terminal;remote.set_numeric_frame_handler({});}});
    std::uint64_t sequence=0;require(wait([&]{feed(engine,1,++sequence,1);return live>=2;}),"two live terminal bindings");remote.disconnect_remote();require(terminal==1,"retired batch invoked cleared observer");
}
static auto demanded_graph() {
    auto template_graph=numeric_default_graph();auto source=template_graph.nodes.front();source.id=0;source.kind="NetworkInput";source.parameters=domain::EndpointProcessingParameters{};
    const auto spectrum=std::find_if(template_graph.nodes.begin(),template_graph.nodes.end(),[](const auto& node){return node.id==10 && node.kind=="AudioLineView";});
    require(spectrum!=template_graph.nodes.end() && !domain::data_inputs(*spectrum).empty(),"current spectral view fixture missing");
    source.outputs={domain::data_inputs(*spectrum).front()};source.outputs[0].direction=domain::PortDirection::Output;
    domain::NumericProcessingGraph g;g.graph_id="demand";g.nodes={source};domain::NodeId prior=0;
    for(int i=0;i<127;++i){domain::ConfiguredProcessingNode gain;gain.id=100+i;gain.kind="SpectrumGain";gain.parameters=domain::TransformProcessingParameters{{{"gain",NumericLiteral{1.0f}}}};auto input=source.outputs.front();input.direction=domain::PortDirection::Input;gain.inputs={input};gain.outputs=source.outputs;g.edges.push_back({prior,gain.id,0,0});prior=gain.id;g.nodes.push_back(std::move(gain));}
    domain::ConfiguredProcessingNode output;output.id=300;output.kind="NetworkOutput";auto input=source.outputs.front();input.direction=domain::PortDirection::Input;output.inputs={input};g.nodes.push_back(output);g.edges.push_back({prior,300,0,0});
return g;
}
static void send_pcm_block(NumericEngine& sender,const NumericContract& c,const auto& pcm,const auto& planes,std::uint64_t& sequence) {
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.generation=stamp.producer_epoch=1;
    stamp.timestamp_ticks=std::int64_t((sequence-1)*256);stamp.stream_id="pcm";
    stamp.sample_begin=stamp.timestamp_ticks;stamp.sample_count=256;stamp.has_sample_interval=true;
    commit_ingress_without_tap_drain(sender,0,{stamp,NumericView{&c,std::as_bytes(std::span(pcm)),planes,{256,1}}});
}

static void send_demanded_frame(NumericEngine& engine,const NumericContract& contract,std::span<const float> values,
    std::span<const PlaneLayout> planes,std::uint64_t& sequence) {
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.producer_epoch=stamp.generation=1;
    stamp.stream_id="demand";stamp.timestamp_ticks=std::int64_t(sequence*256);
    const DataFrameView frame{stamp,NumericView{&contract,std::as_bytes(values),planes,{values.size(),1}}};
    require(desktop_frame_fixture::await_ready([&]{return desktop_frame_fixture::feed(engine,0,frame);})==Status::ok,"demand PCM feed");
}
static void demanded_sink_burst() {
    auto g=demanded_graph();const auto& source=g.nodes.front();
    const auto contract_data=source.outputs[0].contract.view();const auto& c=std::get<NumericContract>(contract_data);
    std::array<float,2048> pcm{};pcm.fill(.25f);std::array<PlaneLayout,1> planes{{{0,{4,0}}}};std::uint64_t sequence=0;
    NumericEngine engine;Replies replies(engine);replies.accepted(apply(g));
    // Establish the external source during setup. Otherwise the missing-source
    // timer catches up zero frames through 127 gains inside the handshake wait.
    send_demanded_frame(engine,c,pcm,planes,sequence);
    const auto setup_sequence=sequence;
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0),"demand server");NumericRemoteEndpoint remote("127.0.0.1",server.port());connect(remote,&server);
    unsigned frames=0,local_frames=0;int final_status=-1;bool final_available=false;const auto final_tap=engine.subscribe_numeric_tap({{g.graph_id,300,pipeline::PortDirection::Input,0}},[&](auto frame){final_status=int(frame.status);final_available=frame.frame&&pipeline::frame_view(frame.frame).stamp.available;if(final_available)++local_frames;},{});remote.set_numeric_frame_handler([&](auto frame){if(frame.frame&&pipeline::frame_view(frame.frame).stamp.available&&pipeline::frame_view(frame.frame).stamp.source_sequence>setup_sequence)++frames;});require(remote.subscribe_numeric_frames({{g.graph_id,300,pipeline::PortDirection::Input,0}}),"final sink demand");
    const auto arrived=wait([&]{send_demanded_frame(engine,c,pcm,planes,sequence);return frames>0;});if(!arrived)std::fprintf(stderr,"Demanded sink frames=%u local=%u status=%d available=%d sends=%llu remote epoch=%llu revision=%llu warning=%s server=%s\n",frames,local_frames,final_status,int(final_available),(unsigned long long)sequence,(unsigned long long)remote.snapshot().epoch,(unsigned long long)remote.snapshot().graph_revision,qPrintable(remote.network_warning()),qPrintable(server.error_string()));engine.unsubscribe_numeric_tap(final_tap);require(arrived,"129-port burst starved demanded final NetworkOutput");
    remote.disconnect_remote();
}
struct PcmReceiverQueue {
    NumericEngine& receiver;
    NumericDeliveryMailbox<DeliveredNumericFrame,64> queued;
    std::optional<DeliveredNumericFrame> pending;
    std::uint64_t terminal=0;
    void receive(DeliveredNumericFrame frame) {
        require(queued.push(std::move(frame)),"64 owning receiver slots cover the 24-frame burst");
    }
    bool complete() {
        while(pending || queued.size()) {
            if(!pending)pending=queued.pop();
            const auto status=desktop_frame_fixture::feed(receiver,1,pipeline::frame_view(pending->frame));
            if(status==Status::would_block)return false;
            require(status==Status::ok,"received PCM processing accepts the retained head exactly once");
            pending.reset();terminal=receiver.scheduler_diagnostics().value("accepted").toString().toULongLong();
        }
        return receiver.scheduler_diagnostics().value("terminal").toString().toULongLong()>=terminal;
    }
};
static void verify_pcm_burst(NumericEngine& receiver,const domain::NumericProcessingGraph& receive_graph,NumericRemoteEndpoint& remote,std::uint64_t& received,bool& gap,std::uint64_t& sequence,const auto& send_pcm,PcmReceiverQueue& incoming) {
    // CONTROL readiness precedes ACKed DATA demand; establish a real delivery first.
    const auto before=received;
    require(wait([&]{if(received==before)send_pcm();return incoming.complete() && received>before;}),"PCM DATA binding readiness");
    settle(200);require(wait([&]{return incoming.complete();}),"setup receiver ingress fully acknowledged");const auto baseline=received;gap=false;
    for(unsigned block=0;block<24;++block)send_pcm();
    const auto complete=wait([&]{return incoming.complete() && received==baseline+24;});if(!complete)std::fprintf(stderr,"PCM transport received=%llu baseline=%llu sent=%llu warning=%s\n",(unsigned long long)received,(unsigned long long)baseline,(unsigned long long)sequence,qPrintable(remote.network_warning()));
    require(complete,"ordered PCM frames coalesced at sender/receiver");require(!gap,"ordinary PCM delivery invented discontinuity");DeliveredNumericFrame history;std::uint64_t history_filled=0;require(desktop_frame_fixture::query_until_ready(receiver,{receive_graph.graph_id,7,pipeline::PortDirection::Output,0},history,nullptr,&history_filled)==Status::ok&&history_filled>0&&std::get<NumericView>(pipeline::frame_view(history.frame).payload).actual[0]==400,"continuous PCM never completed Window/FFT/History");remote.disconnect_remote();
}
static void await_pcm_default_bindings(NumericEngine& sender,NumericEngine& receiver,const NumericRemoteEndpoint& remote,
    const NumericControlServer& server,PcmReceiverQueue& incoming,const std::uint64_t& received,
    const std::uint64_t& source_received,const auto& send_pcm) {
    const bool bound=wait([&]{
        if(!incoming.complete())return false;
        if(received && source_received)return true;
        send_pcm();return false;
    });
    if(!bound)std::fprintf(stderr,"PCM defaults sink=%llu source=%llu sender=%s receiver=%s remote=%s server=%s\n",
        static_cast<unsigned long long>(received),static_cast<unsigned long long>(source_received),
        QJsonDocument(sender.scheduler_diagnostics()).toJson(QJsonDocument::Compact).constData(),
        QJsonDocument(receiver.scheduler_diagnostics()).toJson(QJsonDocument::Compact).constData(),
        qPrintable(remote.network_warning()),qPrintable(server.error_string()));
    require(bound,"default source and sink bindings must both be acknowledged before replacement");
}
static void pcm_transport_window_continuity() {
    auto defaults=numeric_default_graph();auto source=defaults.nodes.front();source.id=0;source.kind="NetworkInput";source.parameters=domain::EndpointProcessingParameters{};
    auto send_graph=graph("pcm");send_graph.nodes[0]=source;auto input=source.outputs.front();input.direction=domain::PortDirection::Input;send_graph.nodes[1].inputs={input};
    auto receive_graph=defaults;receive_graph.graph_id="receiver";receive_graph.nodes.front().kind="NetworkInput";receive_graph.nodes.front().parameters=domain::EndpointProcessingParameters{};
    NumericEngine sender,receiver;Replies sr(sender),rr(receiver);sr.accepted(apply(send_graph));rr.accepted(apply(receive_graph));NumericControlServer server(sender);require(server.listen(QHostAddress::LocalHost,0),"PCM server");NumericRemoteEndpoint remote("127.0.0.1",server.port());connect(remote,&server);
    std::uint64_t received=0,source_received=0,last_source=0;bool gap=false;PcmReceiverQueue incoming{receiver};
    remote.set_numeric_frame_handler([&](auto frame){
        if(!frame.context || !frame.frame || !pipeline::frame_view(frame.frame).stamp.available)return;
        const auto view=pipeline::frame_view(frame.frame);const auto* numeric=std::get_if<NumericView>(&view.payload);float sample=0;
        if(!numeric || load_element(*numeric,{0,0,0},sample)!=Status::ok || sample!=.125f)return;
        if(frame.context->endpoint!=sink(send_graph)){++source_received;return;}
        const auto stamp=pipeline::frame_view(frame.frame).stamp;
        ++received;gap|=stamp.discontinuity || (last_source && stamp.source_sequence!=last_source+1);last_source=stamp.source_sequence;
        incoming.receive(std::move(frame));
    });
    const auto data=source.outputs[0].contract.view();const auto& c=std::get<NumericContract>(data);std::array<float,256> pcm{};pcm.fill(.125f);std::array<PlaneLayout,1> planes{{{0,{4,0}}}};
    std::uint64_t sequence=0;auto send_pcm=[&]{send_pcm_block(sender,c,pcm,planes,sequence);};
    await_pcm_default_bindings(sender,receiver,remote,server,incoming,received,source_received,send_pcm);
    settle(200);
    require(remote.subscribe_numeric_frames({sink(send_graph)}),"PCM sink subscription");
    verify_pcm_burst(receiver,receive_graph,remote,received,gap,sequence,send_pcm,incoming);
}
struct BatchIo final:graph_core::ByteTransport {
    std::deque<std::uint8_t> incoming;BatchIo* peer=nullptr;
    graph_core::TransportState state() const noexcept override{return graph_core::TransportState::Connected;}
    graph_core::ByteTransfer read(std::span<std::uint8_t> out) noexcept override {const auto count=std::min(out.size(),incoming.size());for(std::size_t i=0;i<count;++i){out[i]=incoming.front();incoming.pop_front();}return {graph_core::frames::Status::ok,count};}
    graph_core::ByteTransfer write(std::span<const std::uint8_t> bytes) noexcept override {peer->incoming.insert(peer->incoming.end(),bytes.begin(),bytes.end());return {graph_core::frames::Status::ok,bytes.size()};}
};
struct Receipt {unsigned calls=0;std::uint64_t token=0,revision=0;remote_numeric::nc::Error error;};
static void receive_batch(const remote_numeric::nc::Message& message,void* out) {auto& receipt=*static_cast<Receipt*>(out);const auto& reply=std::get<remote_numeric::nc::Reply>(message.body);++receipt.calls;receipt.token=reply.state.token;receipt.revision=reply.state.revision;receipt.error=reply.error;}
static void drain_batch(auto& a,auto& b,NumericEngine& engine,auto& one,auto& two,BatchIo& ai,BatchIo& bi,BatchIo& as,BatchIo& bs) {
for(unsigned i=0;i<1000;++i){a.poll(ai);b.poll(bi);engine.with_control_service([&](auto&){one->poll(as);two->poll(bs);});if(!a.pending_bytes()&&!b.pending_bytes()&&!one->pending_bytes()&&!two->pending_bytes()&&ai.incoming.empty()&&as.incoming.empty()&&bi.incoming.empty()&&bs.incoming.empty())return;}require(false,"multi-peer CONTROL batch timeout");}

struct ScopedReplyCheck {
    NumericEngine& engine;
    std::uint64_t id=0;
    void release_locked() {
        if(!id)return;
        engine.unregister_control_reply_check(id);
        id=0;
    }
    ~ScopedReplyCheck() {
        if(id)engine.with_control_service([this](auto&){release_locked();});
    }
};
static void complete_batch_prepare(NumericEngine& engine,auto& peer,Receipt& receipt,const auto& prepare,
    const auto& drain,std::uint64_t request,std::uint64_t revision) {
    const bool finished=wait([&]{
        if(receipt.calls && receipt.error!=remote_numeric::nc::Error::Busy)return true;
        const auto status=peer.send(prepare,request,revision);
        if(status==graph_core::frames::Status::would_block)return false;
        require(status==graph_core::frames::Status::ok,"send correlated bounded cold CONTROL retry");
        drain();return receipt.calls && receipt.error!=remote_numeric::nc::Error::Busy;
    },3000,&engine);
    require(finished && receipt.error==remote_numeric::nc::Error::None && receipt.token,"actual cold CONTROL Prepare completes");
}
static void commit_two_peer_batch(NumericEngine& engine,const auto& g,auto& advertised,auto& a,auto& b,Receipt& ar,Receipt& br,auto& one,auto& two,const auto& drain,const auto& prepare,std::uint64_t request) {
    namespace nc=remote_numeric::nc;
    unsigned retained_checks=0;ScopedReplyCheck registration{engine};engine.with_control_service([&](auto&){registration.id=engine.register_control_reply_check([&](const auto& candidate){++retained_checks;return bool(remote_numeric::nc::reply_envelope_fits(candidate,remote_numeric::control_limits(),advertised.value));});});require(registration.id!=0,"retained capability check admission");
    nc::Command apply;apply.id=nc::CommandId::Apply;apply.graph_id=g.graph_id;apply.token=ar.token;
    const auto revision=ar.revision,prior_calls=std::uint64_t(ar.calls);
    require(a.send(apply,request+1,revision)==graph_core::frames::Status::ok&&b.send(prepare,1,revision+1)==graph_core::frames::Status::ok,"same-pump Apply/Prepare");
    drain();
    require(ar.calls==prior_calls+1 && ar.error==nc::Error::None && br.calls==1 && br.revision==revision+1 &&
        (br.error==nc::Error::Busy || br.error==nc::Error::None),"next peer sees committed revision in the same pump before asynchronous preparation");
    complete_batch_prepare(engine,b,br,prepare,drain,1,revision+1);
    require(retained_checks>=3,"prepared Apply or next Prepare omitted retained capability envelope");engine.with_control_service([&](auto&){registration.release_locked();one.reset();two.reset();});
}
static void multi_peer_commit_batch() {
    NumericEngine engine;Replies local(engine);auto g=graph("batch");local.accepted(apply(g));auto profile=engine.capabilities();remote_numeric::CapabilitySnapshot advertised;require(advertised.assign(g,profile)==graph_core::frames::Status::ok,"batch capabilities");remote_numeric::Clock clock;
    auto config=remote_numeric::desktop_session_config();config.endpoint_authorized=true;config.device_identity="batch";config.codec_limits=remote_numeric::control_limits();config.runtime_preflights_reply_envelope=true;config.application_capabilities=&profile;config.advertised_capabilities=&advertised.value;
    std::unique_ptr<remote_numeric::nc::Session> one,two;
    engine.with_control_service([&](auto& service){config.client_identity=81;one=std::make_unique<remote_numeric::nc::Session>(config,clock,&service);config.client_identity=82;two=std::make_unique<remote_numeric::nc::Session>(config,clock,&service);});
    for(auto* session:{one.get(),two.get()})session->set_command_commit_handler([](const graph_core::ProcessingReply& reply,void* owner){static_cast<NumericEngine*>(owner)->synchronize_control_state(reply);},&engine);
    config.application_capabilities=nullptr;config.advertised_capabilities=nullptr;config.client_identity=81;remote_numeric::nc::Session a(config,clock);config.client_identity=82;remote_numeric::nc::Session b(config,clock);BatchIo ai,as,bi,bs;ai.peer=&as;as.peer=&ai;bi.peer=&bs;bs.peer=&bi;
    Receipt ar,br;
    auto receive=receive_batch;a.set_reply_handler(receive,&ar);b.set_reply_handler(receive,&br);
    auto drain=[&]{drain_batch(a,b,engine,one,two,ai,bi,as,bs);};
    require(a.open(81)==graph_core::frames::Status::ok&&b.open(82)==graph_core::frames::Status::ok,"batch open");drain();namespace nc=remote_numeric::nc;nc::Command prepare;prepare.id=nc::CommandId::Prepare;prepare.graph=&g;
    constexpr std::uint64_t request=1;complete_batch_prepare(engine,a,ar,prepare,drain,request,engine.snapshot().revision);
    commit_two_peer_batch(engine,g,advertised,a,b,ar,br,one,two,drain,prepare,request);
}
static void incompatible_ports_diagnostic(NumericEngine& engine,Replies& remote,const domain::NumericProcessingGraph& applied) {
    auto incompatible=applied;
    incompatible.nodes[1].inputs[0].contract=graph().nodes[1].inputs[0].contract;
    const auto revision=engine.snapshot().graph_revision;
    Replies local(engine);const auto before=local.submit(apply(incompatible));
    const auto after=remote.submit(apply(incompatible));
    require(!before.accepted && before.numeric_diagnostic && !after.accepted && after.numeric_diagnostic,
            "local and TCP incompatible connections must both return a structured diagnostic");
    const auto& expected=*before.numeric_diagnostic;const auto& actual=*after.numeric_diagnostic;
    require(expected.error==GraphError::IncompatiblePorts && actual.error==expected.error &&
        actual.node==expected.node && actual.port==expected.port && actual.edge==expected.edge && actual.reason==expected.reason,
        "TCP changed incompatibility category, endpoint, edge or reason");
    require(engine.snapshot().graph_revision==revision,"incompatible connection replaced the working graph");
}
static void verify_preparation_roundtrip(Replies& client,const domain::NumericProcessingGraph& graph,bool local) {
    const auto capabilities=client.submit(command(EngineCommand::Capabilities));
    require(capabilities.accepted && capabilities.snapshot.capabilities && capabilities.snapshot.capabilities->prepare_available,
        "Capabilities do not describe preparation support");
    require(capabilities.snapshot.capabilities->full_profile_available==local,"Remote partial capability profile was presented as complete");
    const auto revision=capabilities.snapshot.graph_revision;
    auto probe=apply(graph);probe.expected_revision=revision;probe.kind=EngineCommand::ValidateGraph;
    const auto validated=client.submit(probe);
    require(validated.accepted && !validated.prepared_token && validated.preparation_resources && validated.snapshot.graph_revision==revision,
        "Validate must report resources without mutating the working graph or holding a token");
    probe.kind=EngineCommand::PrepareGraph;
    const auto staged=client.submit(probe);
    require(staged.accepted && staged.prepared_token && staged.preparation_resources && staged.snapshot.graph_revision==revision,
        "Prepare must leave the working revision active and return a token");
    auto release=command(EngineCommand::ReleasePrepared);release.prepared_token=staged.prepared_token;release.prepared_epoch=staged.snapshot.epoch;
    auto stale=release;++stale.prepared_epoch;
    require(!client.submit(stale).accepted,"A preparation from another service incarnation was accepted");
    const auto released=client.submit(release);
    require(released.accepted && released.snapshot.graph_revision==revision,"Release changed the working graph");
    release.kind=EngineCommand::ApplyPrepared;
    require(!client.submit(release).accepted,"Released preparation remained applicable");
    const auto next=client.submit(probe);
    release.prepared_token=next.prepared_token;
    const auto applied=client.submit(release);
    require(next.accepted && applied.accepted && applied.snapshot.graph_revision==revision+1,
        "Explicit ApplyPrepared did not commit exactly one graph revision");
}
static void mutation_refusals(NumericEngine& engine,const auto& graph,NumericRemoteEndpoint& second,Replies& b) {
    auto changed=graph;changed.nodes[1].enabled=false;
    {Replies local(engine);verify_preparation_roundtrip(local,graph,true);}
    require(wait([&]{return second.snapshot().graph_revision==engine.snapshot().graph_revision;}),"Remote graph revision did not catch up");
    verify_preparation_roundtrip(b,graph,false);
    const auto revision=second.snapshot().graph_revision;
    incompatible_ports_diagnostic(engine,b,graph);
    auto mutation=apply(changed);mutation.expected_revision=revision;b.accepted(mutation);
    mutation.expected_revision=revision;require(!b.submit(mutation).accepted,"stale graph revision accepted");
    auto future=graph;future.versions.graph=99;require(!b.submit(apply(future)).accepted,"future graph accepted");
    require(engine.snapshot().graph_revision==revision+1,"rejected mutation changed graph");
    require(engine.snapshot().statuses.value("analyzer").state==State::Running,"Apply is continuously active");
    auto adapter_edit=apply(changed);adapter_edit.processing.node_adapters={{"nodes",QJsonArray{
        QJsonObject{{"id",0},{"adapter",QJsonObject{{"host","127.0.0.1"}}}}}}};
    require(!b.submit(adapter_edit).accepted,"unsupported remote adapter metadata silently lost");
    NumericControlServer readonly(engine);require(readonly.listen(QHostAddress::LocalHost,0,false),"read-only endpoint");NumericRemoteEndpoint observer("127.0.0.1",readonly.port());Replies read(observer);connect(observer);
    const auto capability=read.submit(command(EngineCommand::Capabilities));
    require(capability.accepted && capability.snapshot.capabilities && !capability.snapshot.capabilities->prepare_available,
        "Read-only remote capability incorrectly advertised preparation");
    require(!read.submit(apply(graph)).accepted,"read-only mutation accepted");
    observer.disconnect_remote();
}
static void bounded_arena_rebind()     {
        auto limits=remote_numeric::nd::desktop_limits().frame;
        limits.max_payload_bytes=64;limits.max_metadata_bytes=64;
        auto budget=std::make_shared<remote_numeric::ArenaBudget>(24000);
        auto generation=remote_numeric::Arena::prepare(limits,24,budget);
        require(bool(generation),"cold remote arena admission");
        require(generation->slot_count==121,"selected ports/reserve slot count");
        const auto charged=budget->used.load();
        require(charged==generation->pool.reserved_bytes() && charged>=121*128,"arena storage charge");
        auto context=std::make_shared<NumericDeliveryContext>();context->retention_owner=generation;
        auto reused=remote_numeric::Arena::prepare_rebind(limits,24,budget,generation);
        require(reused==generation&&budget->used.load()==charged,"same-selection rebind double charged active arena");
        require(!remote_numeric::Arena::prepare_rebind(limits,128,budget,generation),"growth exceeded live arena budget");
        require(generation->slot_count==121&&budget->used.load()==charged,"growth refusal changed active arena");
        reused.reset();
        generation.reset();
        require(!remote_numeric::Arena::prepare(limits,24,budget),"retained old generation escaped budget");
        require(budget->used.load()==charged,"refusal changed retained generation charge");
        context.reset();require(budget->used.load()==0,"retired arena charge leaked");
        generation=remote_numeric::Arena::prepare(limits,24,budget);
        require(bool(generation),"cold rebind did not recover released budget");
    }

static void selected_subscription_lifecycle(NumericEngine& engine,const auto& graph,NumericRemoteEndpoint& first,NumericRemoteEndpoint& second,Replies& b,DeliveredNumericFrame& af,DeliveredNumericFrame& bf,std::size_t& ac,std::size_t& bc,std::size_t other_count,std::uint64_t& sequence) {
    require(other_count>0,"TCP source/sink prewarm did not select both ports");
    require(first.subscribe_numeric_frames({sink(graph)}),"TCP selected subset rebind refused");
    const auto prior_a=ac,prior_b=bc;
    require(wait([&]{feed(engine,10000,++sequence,9007199254740993ULL);return ac>prior_a&&bc>prior_b;}),"removed TCP subscription starved retained selected port");
    require(value(af)==9007199254740993ULL&&value(bf,9999)==9007199254750992ULL,"large exact uint64 payload changed");
    const auto retained=af;first.disconnect_remote();require(wait([&]{return first.snapshot().epoch==0;}),"disconnect retirement");
    require(value(retained)==9007199254740993ULL,"retained arena after endpoint retirement");
    const auto before=bc;require(wait([&]{feed(engine,10000,++sequence,UINT64_MAX-10000);return bc>before;}),"independent client stopped");
    connect(first);const auto prior=ac;require(wait([&]{feed(engine,10000,++sequence,123);return ac>prior&&value(af)==123;}),"fresh reconnect binding");
    mutation_refusals(engine,graph,second,b);

}
static void control_frame_profile_regression() {
    NumericEngine engine;const auto capabilities=engine.capabilities();require(bool(capabilities.numeric),"desktop numeric capabilities");
    const auto& runtime=capabilities.numeric->runtime.admission.frame;const auto wire=remote_numeric::control_limits().frame;
    require(runtime.max_planes<=wire.max_planes && runtime.max_elements<=wire.max_elements && runtime.max_payload_bytes<=wire.max_payload_bytes &&
        runtime.max_metadata_bytes<=wire.max_metadata_bytes && runtime.max_string_bytes<=wire.max_string_bytes && runtime.max_coordinate_bytes<=wire.max_coordinate_bytes,
        "CONTROL can describe every frame admitted by the desktop runtime");
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);try{
    subscription_rejection_is_atomic();
    control_frame_profile_regression();
    fifo_and_cancellation_regressions();
    ratio_json_regression();
    queue_endpoint_loss_regression();
    remote_terminal_cancellation();
    demanded_sink_burst();
    pcm_transport_window_continuity();
    multi_peer_commit_batch();
    bounded_arena_rebind();
    NumericEngine engine;Replies local(engine);const auto graph=transport_fixture::graph("large",10000);local.accepted(apply(graph));
    NumericControlServer server(engine);require(server.listen(QHostAddress::LocalHost,0,true),"actual canonical server");
    NumericRemoteEndpoint first("127.0.0.1",server.port()),second("127.0.0.1",server.port());Replies a(first),b(second);
    connect(first,&server);connect(second,&server);std::size_t ac=0,bc=0,other_count=0;DeliveredNumericFrame af,bf;
    const EndpointIdentity source_endpoint{graph.graph_id,0,pipeline::PortDirection::Output,0};
    require(first.subscribe_numeric_frames({source_endpoint,sink(graph)})&&second.subscribe_numeric_frames({sink(graph)}),"TCP numeric subscription refused");
    first.set_numeric_frame_handler([&](auto f){if(f.context&&f.frame&&pipeline::frame_view(f.frame).stamp.available){
        if(f.context->endpoint==source_endpoint)++other_count;
        if(f.context->endpoint==sink(graph)){af=std::move(f);++ac;}
    }});
    second.set_numeric_frame_handler([&](auto f){if(f.context&&f.context->endpoint==sink(graph)&&f.frame&&pipeline::frame_view(f.frame).stamp.available){bf=std::move(f);++bc;}});
    std::uint64_t sequence=0;
    const auto both_clients=wait([&]{feed(engine,10000,++sequence,9007199254740993ULL);return ac&&bc&&other_count;});
    if(!both_clients)std::fprintf(stderr,"fragmented diagnostics: A=%zu B=%zu other=%zu Aepoch=%llu Brevision=%llu Awarning=%s Bwarning=%s\n",
        ac,bc,other_count,static_cast<unsigned long long>(first.snapshot().epoch),
        static_cast<unsigned long long>(second.snapshot().graph_revision),qPrintable(first.network_warning()),qPrintable(second.network_warning()));
    require(both_clients,"two clients fragmented DATA4");
    selected_subscription_lifecycle(engine,graph,first,second,b,af,bf,ac,bc,other_count,sequence);
    second.disconnect_remote();std::puts("actual CONTROL2/DATA4 TCP exact64/fragmentation/two clients/reconnect/rejected Apply/Stop/read-only passed");return 0;
}catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
