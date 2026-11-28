#include "qt_owned_ingress_fixture.h"
#include <atomic>
using namespace owned_ingress_fixture;

static void local_owned_ports_keep_independent_histories() {
    const std::array contracts{history_contract(4,2),history_contract(3,3)};
    const auto graph=source_graph("local-owned-ports",contracts);NumericDesktopHost host;Replies replies(host);replies.accepted(apply(graph));
    const auto second=packet(host.snapshot(),endpoint(graph,1),contracts[1],90,42);
    feed_owned(host,1,second,707,3);verify(query(host,endpoint(graph,1),707,3),3,3,90);
    DeliveredNumericFrame absent;
    require(host.query_numeric(endpoint(graph,0),absent)==SessionStatus::unavailable,"port1 cannot fabricate port0 history");
    const auto first=packet(host.snapshot(),endpoint(graph,0),contracts[0],10,42);
    feed_owned(host,0,first,808,4);verify(query(host,endpoint(graph,0),808,4),4,2,10);
    verify(query(host,endpoint(graph,1),707,3),3,3,90);
}
static void control_data_and_router_preserve_local_port_identity() {
    const std::array contracts{history_contract(4,2),history_contract(3,3)};
    const auto graph=source_graph("control-owned-ports",contracts);NumericDesktopHost provider;Replies replies(provider);replies.accepted(apply(graph));
    require(provider.listen(QHostAddress::LocalHost,0),"owned ingress CONTROL/DATA server");
    NumericRemoteEndpoint client("127.0.0.1",provider.server_port());connect(client);
    const auto incoming=packet(client.snapshot(),endpoint(graph,1),contracts[1],70,42);
    require(wait([&]{return client.publish_numeric_history(endpoint(graph,1),incoming,707,3);}),"publish owned external History to remote source port1");
    verify(query(provider,endpoint(graph,1),707,3),3,3,70);
    const std::array local_contracts{contracts[1]};const auto local=source_graph("sole-local-route",local_contracts);
    NumericDesktopHost consumer;Replies consumer_replies(consumer);consumer_replies.accepted(apply(local));
    const QJsonObject remote{{"graph_id",QString::fromStdString(graph.graph_id)},{"node_id",0},{"direction","output"},{"port_index",1}};
    const QJsonObject route{{"node_id",0},{"host","127.0.0.1"},{"port",int(provider.server_port())},{"remote_endpoint",remote}};
    const QJsonObject routes_config{{"network",QJsonObject{{"routes",QJsonArray{route}}}}};
    require(consumer.configure_network(routes_config),"configure remote1 to sole LOCAL0 route");
    verify(query(consumer,endpoint(local,0),707,3),3,3,70);
    const auto routes=consumer.routing_diagnostics().value("routes").toArray();
    require(routes.size()==1 && routes.first().toObject().value("local_port").toInt(-1)==0,"router never uses remote endpoint index as local output port");
    const auto ambiguous=source_graph("ambiguous-local-route",contracts);
    consumer_replies.accepted(apply(ambiguous));
    require(consumer.configure_network(routes_config),"the same node-based declaration remains syntactically valid");
    require(consumer.routing_diagnostics().value("routes").toArray().isEmpty(),
        "node-based routing installs no local route when the node has two data outputs");
}
struct ClockProbe {
    std::array<std::atomic_uint64_t,2> zeros{},real{},gaps{};
    void observe(const DeliveredNumericFrame& frame) {
        if(!frame.context || frame.context->endpoint.port>=2 || !frame.frame || frame.status!=SessionStatus::ok)return;
        const auto port=frame.context->endpoint.port;const auto view=pipeline::frame_view(frame.frame);
        if(!view.stamp.available)return;
        std::uint64_t value=0;if(load_element(std::get<NumericView>(view.payload),{0,0,0},value)!=Status::ok)return;
        if(value)real[port]=value;else ++zeros[port];
        if(view.stamp.discontinuity)++gaps[port];
    }
};
static void per_port_missing_clock_and_recovery() {
    const std::array contracts{clock_contract(),clock_contract()};const auto graph=source_graph("clocked-port-inputs",contracts);
    NumericDesktopHost host;Replies replies(host);auto observed=std::make_shared<ClockProbe>();
    const auto tap=host.local_engine()->subscribe_numeric_tap({endpoint(graph,0),endpoint(graph,1)},[observed](const auto& frame){observed->observe(frame);},{});
    require(tap!=0,"per-port committed clock observation");replies.accepted(apply(graph));
    require(wait([&]{return observed->zeros[0]>2 && observed->zeros[1]>2;}),"independent initial missing grids emit typed zeros for both ports");
    feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],901,1000000));
    require(wait([&]{return observed->real[1]==901 && !clock_state(host,1).value("missing").toBool(true);}),"port1 actual packet closes only its missing grid");
    const auto before=observed->zeros[0].load();
    require(wait([&]{return observed->zeros[0]>before+2;}),"port0 missing clock continues while port1 is live");
    require(clock_state(host,0).value("missing").toBool() && clock_state(host,0).value("zero_frames").toString().toULongLong()>0,"clock diagnostics retain distinct port0 counter");
    const auto missing_before=observed->zeros[1].load();
    feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],0,1000001,false));
    require(wait([&]{return observed->zeros[1]>missing_before+2;}),"port1 explicit unavailable marker resumes its own clocked zeros");
    const auto gaps=observed->gaps[1].load();feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],902,2000000));
    require(wait([&]{return observed->real[1]==902 && observed->gaps[1]>gaps;}),"port1 recovery publishes an explicit discontinuity");
    require(wait([&]{return !clock_state(host,1).value("missing").toBool(true);}),"per-port recovery committed to diagnostics");
    host.local_engine()->unsubscribe_numeric_tap(tap);
}
static void external_history_missing_preserves_provider_progress() {
    std::array contracts{history_contract(4,2),history_contract(3,3)};
    for(auto& contract:contracts){contract.clock.sample_rate=120;contract.clock.tick_seconds={1,120};}
    const auto graph=source_graph("clocked-external-history",contracts);NumericDesktopHost host;Replies replies(host);replies.accepted(apply(graph));
    feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],90,1000000),707,3);
    verify(query(host,endpoint(graph,1),707,3),3,3,90);
    feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],0,1000001,false),707,3);
    const auto before=clock_state(host,1).value("zero_frames").toString().toULongLong();
    require(wait([&]{return clock_state(host,1).value("missing").toBool() && clock_state(host,1).value("zero_frames").toString().toULongLong()>before+2;}),"external History missing clock commits typed zeros on the correct port");
    const auto missing=query(host,endpoint(graph,1),707,3);
    const auto value=std::get<NumericView>(pipeline::frame_view(missing.frame).payload);
    require(value.actual==std::array<std::size_t,2>{3,3} && value.ring.capacity==3,"missing History preserves port1 ring geometry and real progress");
    for(std::size_t row=0;row<3;++row)for(std::size_t column=0;column<3;++column){
        std::uint64_t sample=99;require(load_element(value,{0,row,column},sample)==Status::ok && sample==0,"known missing History query cannot expose retained nonzero provider payload");
    }
    feed_owned(host,1,packet(host.snapshot(),endpoint(graph,1),contracts[1],120,1000002,true,1),708,3);
    verify(query(host,endpoint(graph,1),708,3),3,3,120);
    require(wait([&]{return !clock_state(host,1).value("missing").toBool(true);}),"actual provider progress recovers after many synthetic missing turns");
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {local_owned_ports_keep_independent_histories();control_data_and_router_preserve_local_port_identity();per_port_missing_clock_and_recovery();external_history_missing_preserves_provider_progress();return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
