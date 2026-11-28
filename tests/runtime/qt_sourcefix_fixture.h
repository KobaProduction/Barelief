#pragma once
#include "qt_owned_ingress_fixture.h"
#include "cold_preparation_fixture.h"
#include <desktop/numeric_frame_profile.h>
#include <domain/graph/node_factory.h>
#include <dataflow_runtime/runtime.h>

namespace sourcefix_fixture {
using namespace owned_ingress_fixture;
inline std::shared_ptr<cold_fixture::Gate> preparation_gate;
inline std::unique_ptr<NumericEngine> gated_engine(AudioSourceFactory source,unsigned workers) {
    auto gate=preparation_gate;
    return std::make_unique<NumericEngine>(std::move(source),nullptr,[gate](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::Factory>(profile.operation_factory,gate);return profile;
    },4*1024*1024,workers);
}
inline domain::NumericProcessingGraph cold_candidate() {
    auto graph=transport_fixture::graph("held-candidate");auto c=contract();c.dtype=DType::Float32;c.representation.alignment=4;
    domain::OwnedProcessingContract owned;
    require(domain::own_processing_contract(c,sdk_frame_limits(),16384,owned)==Status::ok,"cold candidate contract");
    graph.nodes[0].outputs[0].contract=owned;
    const domain::ProcessingAdmissionLimits limits{16,32,8,16,16384,65536,sdk_frame_limits()};
    domain::ConfiguredProcessingNode absolute;domain::NodeFactorySettings settings;
    require(bool(domain::make_processing_node("AbsoluteValue",2,limits,absolute,settings)),"registered cold operation");
    require(bool(domain::configure_processing_input(absolute,c,limits)),"cold operation explicit contract");
    graph.nodes[1].inputs[0].contract=absolute.outputs[0].contract;graph.nodes.push_back(std::move(absolute));
    graph.edges={{0,2,0,0},{2,1,0,0}};return graph;
}
inline quint64 hold_prepare(NumericDesktopHost& host) {
    auto request=apply(cold_candidate());request.kind=EngineCommand::PrepareGraph;
    const auto id=host.submit(request);require(id && wait([]{return preparation_gate->entered.load();}),"Application cold Prepare closes admission");return id;
}
inline std::uint64_t counter(const QJsonObject& object,const char* name) {
    return object.value(name).toString().toULongLong();
}
inline QJsonObject route_to(const domain::NumericProcessingGraph& graph,quint16 port) {
    const QJsonObject remote{{"graph_id",QString::fromStdString(graph.graph_id)},{"node_id",0},{"direction","output"},{"port_index",1}};
    const QJsonObject route{{"node_id",0},{"host","127.0.0.1"},{"port",int(port)},{"remote_endpoint",remote}};
    return {{"network",QJsonObject{{"routes",QJsonArray{route}}}}};
}
inline bool unavailable_history(NumericDesktopHost& host,const EndpointIdentity& endpoint,std::uint64_t expected) {
    DeliveredNumericFrame out;std::uint64_t ordinal=0,filled=0;
    return host.query_numeric(endpoint,out,&ordinal,&filled)==SessionStatus::unavailable && ordinal==expected && filled==3;
}
struct CopyProbe {
    std::shared_ptr<cold_fixture::Gate> gate=std::make_shared<cold_fixture::Gate>();
    std::atomic_uint64_t large_copies=0;
    static void before(void* user,std::size_t bytes) noexcept {
        auto& probe=*static_cast<CopyProbe*>(user);
        if(bytes>262144 && probe.large_copies.fetch_add(1)==0)probe.gate->pause();
    }
    NumericEngine::ProjectionHooks hooks(const std::shared_ptr<CopyProbe>& self) {return {before,this,self};}
};
struct LargeIngressArena {
    std::vector<std::byte> payload=std::vector<std::byte>(1024*1024),metadata=std::vector<std::byte>(65536);
    std::array<BufferSlot,1> payload_slots{},metadata_slots{};
    BufferPool values{payload,payload_slots,payload.size()},descriptors{metadata,metadata_slots,metadata.size()};
};
inline DeliveredNumericFrame retain_local_projection(const EngineSnapshot& state,const EndpointIdentity& endpoint,const NumericContract& c,
    const DataFrameView& frame) {
    auto arena=std::make_shared<LargeIngressArena>();auto context=std::make_shared<NumericDeliveryContext>();
    context->endpoint=endpoint;context->retention_owner=arena;
    const auto limits=graph_core::frames::detail::wire_limits(desktop::numeric_profile::frame_limits);
    require(pipeline::own_processing_contract(c,limits,16384,context->contract)==Status::ok,"large local History contract owner");
    DeliveredNumericFrame result{context,{state.graph_revision,state.epoch},{},SessionStatus::ok};
    require(pipeline::retain_frame(frame,limits,arena->values,arena->descriptors,result.frame)==Status::ok,"large local History exact retained owner");
    return result;
}
inline DeliveredNumericFrame large_history_packet(const EngineSnapshot& state,const EndpointIdentity& endpoint,const NumericContract& c,
    std::uint64_t base=90,std::uint64_t sequence=42,std::uint64_t producer=0,std::uint64_t generation=1,std::size_t oldest=0) {
    const auto rows=std::size_t(c.shape.extents[0].maximum),columns=std::size_t(c.shape.extents[1].maximum);
    const auto values=ring_values(rows,columns,base,oldest);
    const PlaneLayout plane{0,{columns*8,8}};
    NumericView view{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{rows,columns}};
    if(c.semantic==Semantic::History)view.ring={rows,oldest,{}};
    auto stamp=feed_stamp(state,sequence);stamp.generation=generation;stamp.producer_epoch=producer?producer:state.epoch;
    const DataFrameView frame{stamp,view};
    return retain_local_projection(state,endpoint,c,frame);
}
struct OrderedCopyProbe {
    std::shared_ptr<cold_fixture::Gate> gate=std::make_shared<cold_fixture::Gate>();
    std::atomic_uint64_t started=0,finished=0,attempts_finished=0;
    static void before(void* user,std::size_t bytes) noexcept {
        auto& probe=*static_cast<OrderedCopyProbe*>(user);
        if(bytes>=8192 && probe.started.fetch_add(1)==0)probe.gate->pause();
    }
    static void after(void* user,std::size_t bytes,graph_core::frames::Status status) noexcept {
        auto& probe=*static_cast<OrderedCopyProbe*>(user);
        if(bytes<8192)return;
        ++probe.attempts_finished;if(status==graph_core::frames::Status::ok)++probe.finished;
    }
    NumericEngine::ProjectionHooks hooks(const std::shared_ptr<OrderedCopyProbe>& self) {return {before,this,self,after};}
};
struct PublicationLog {
    std::vector<std::uint64_t> sequences,ordinals;
    DeliveredNumericFrame latest,preview_latest;
    std::uint64_t independent=0,preview=0,current=43,late_unavailable=0,unavailable=0,last_unavailable_ordinal=0;
    bool current_seen=false;
    explicit PublicationLog(bool restart):current(restart?1:43){sequences.reserve(8);ordinals.reserve(8);}
    void observe_current(std::uint64_t sequence) {if(sequence==current)current_seen=true;}
    void observe_frame(DeliveredNumericFrame frame) {
        if(!frame.context)return;
        if(frame.context->endpoint.port==1){if(frame.frame)independent=frame.frame.stamp().source_sequence;return;}
        if(frame.status!=SessionStatus::ok || !frame.frame){++unavailable;if(current_seen)++late_unavailable;return;}
        sequences.push_back(frame.frame.stamp().source_sequence);observe_current(sequences.back());latest=std::move(frame);
    }
    void observe_row(DeliveredNumericHistoryRow row) {
        if(row.event!=NumericHistoryEvent::Row || row.compact.status!=SessionStatus::ok || !row.compact.frame){
            if(row.event==NumericHistoryEvent::Unavailable){++unavailable;last_unavailable_ordinal=row.accepted_row_ordinal;if(current_seen)++late_unavailable;}return;
        }
        sequences.push_back(row.compact.frame.stamp().source_sequence);ordinals.push_back(row.accepted_row_ordinal);
        observe_current(sequences.back());latest=std::move(row.compact);
    }
    void preview_frame(const DeliveredNumericFrame& frame) {
        if(frame.status!=SessionStatus::ok || !frame.frame){++unavailable;if(current_seen)++late_unavailable;return;}
        preview=frame.frame.stamp().source_sequence;observe_current(preview);preview_latest=frame;
    }
    void preview_row(const DeliveredNumericHistoryRow& row) {
        if(row.event==NumericHistoryEvent::Row)preview_frame(row.compact);
        else if(row.event==NumericHistoryEvent::Unavailable){++unavailable;last_unavailable_ordinal=row.accepted_row_ordinal;if(current_seen)++late_unavailable;}
    }
};
inline std::uint64_t first_numeric_value(const DeliveredNumericFrame& frame) {
    const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);std::uint64_t value=0;
    require(load_element(view,{0,0,0},value)==Status::ok,"read exact first publication payload element");return value;
}
struct PublicationFixture {
    std::shared_ptr<OrderedCopyProbe> copy=std::make_shared<OrderedCopyProbe>();
    PublicationLog log;
    NumericEngine engine;
    Replies replies;
    NumericContract numeric;
    domain::NumericProcessingGraph graph;
    std::uint64_t tap=0;
    bool history;
    PublicationFixture(bool rows,bool restart):log(restart),engine({},nullptr,{},4*1024*1024,2,copy->hooks(copy)),replies(engine),numeric(history_contract(128,1024)),history(rows) {
        if(!history)numeric.semantic=Semantic::Numeric;
        const std::array contracts{numeric,contract()};graph=source_graph("ordered-publications",contracts);replies.accepted(apply(graph));
        tap=engine.subscribe_numeric_tap({endpoint(graph,0),endpoint(graph,1)},[this](auto frame){log.observe_frame(std::move(frame));},[this](auto row){log.observe_row(std::move(row));});
        require(tap!=0 && engine.subscribe_numeric_frames({endpoint(graph,0)}),"actual matrix/History preview and tap observers");
        engine.set_numeric_frame_handler([this](auto frame){log.preview_frame(frame);});
        engine.set_numeric_history_handler([this](auto row){log.preview_row(row);});
    }
    ~PublicationFixture(){copy->gate->release();engine.set_numeric_frame_handler({});engine.set_numeric_history_handler({});engine.unsubscribe_numeric_tap(tap);}
    void send(std::uint64_t sequence,std::uint64_t producer,std::uint64_t generation,std::uint64_t ordinal) {
        const auto oldest=history?std::size_t(ordinal%numeric.shape.extents[0].maximum):0;
        const auto frame=large_history_packet(engine.snapshot(),endpoint(graph,0),numeric,sequence*100,sequence,producer,generation,oldest);
        const auto submit=[&]{return engine.feed_owned_frame(0,FrameLeaseAccess::lease(frame.frame),history?std::optional(ordinal):std::nullopt,frame.context->retention_owner,history?std::optional<std::uint64_t>(128):std::nullopt,0);};
        auto status=submit();if(status==graph_core::frames::Status::would_block)require(wait([&]{status=submit();return status!=graph_core::frames::Status::would_block;}),"retry only unaccepted real provider frame");
        require(status==graph_core::frames::Status::ok,"real source lineage accepted at the same graph revision");
    }
    void other_endpoint() {
        const auto frame=packet(engine.snapshot(),endpoint(graph,1),contract(),55,91);
        const auto status=desktop_frame_fixture::await_ready([&]{
            return signal_contracts::Status(engine.feed_owned_frame(0,FrameLeaseAccess::lease(frame.frame),{},frame.context->retention_owner,{},1));
        });
        require(status==signal_contracts::Status::ok && !copy->gate->timed_out,"independent local outputport1 accepts its original owner while old copy is held");
        require(wait([&]{return log.independent==91;}) && !copy->gate->timed_out,"independent endpoint publishes while endpoint0 oldcopy is held");
    }
    DeliveredNumericFrame query_latest() {
        DeliveredNumericFrame frame;std::uint64_t ordinal=0,filled=0;
        require(wait([&]{return engine.query_numeric(endpoint(graph,0),frame,&ordinal,&filled)==SessionStatus::ok;}),"latest owning query after projection acknowledgements");
        if(history)require(ordinal==log.ordinals.back() && filled==128,"History query cannot regress accepted row ordinal or occupancy");
        return frame;
    }
};
inline domain::NumericProcessingGraph independent_graph(std::size_t elements) {
    auto graph=transport_fixture::graph("large-publication",elements);auto small=transport_fixture::graph(graph.graph_id);
    small.nodes[0].id=2;small.nodes[1].id=3;
    graph.nodes.push_back(small.nodes[0]);graph.nodes.push_back(small.nodes[1]);graph.edges.push_back({2,3,0,0});return graph;
}
inline domain::NumericProcessingGraph fanout_graph() {
    auto graph=transport_fixture::graph("projection-pool-pressure",131072);
    for(int id=2;id<=9;++id){auto sink=graph.nodes[1];sink.id=id;graph.nodes.push_back(std::move(sink));graph.edges.push_back({0,id,0,0});}
    return graph;
}
inline const std::byte* storage(const DeliveredNumericFrame& frame) {
    if(!frame.frame)return nullptr;
    return std::get<NumericView>(pipeline::frame_view(frame.frame).payload).storage.data();
}
}
