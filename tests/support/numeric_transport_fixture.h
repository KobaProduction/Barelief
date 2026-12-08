#pragma once
#include "desktop_frame_fixture.h"
#include "frame_access.h"
#include <pipeline/graph_editor_access.h>
#include <pipeline/numeric_engine.h>
#include <control/numeric_control_server.h>
#include <control/numeric_remote_endpoint.h>
#include <control/numeric_remote_wire.h>
#include <desktop/numeric_project_document.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonArray>
#include <QThread>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stdexcept>
#include <cstdio>

namespace transport_fixture {
using namespace pipeline;
using namespace signal_contracts;
inline void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
inline bool wait(const std::function<bool()>& predicate,int ms=3000,QObject* coordinator=nullptr,bool process_events=true){
    QElapsedTimer timer;timer.start();
    for(;;){
        if(predicate())return true;
        if(timer.elapsed()>=ms)return false;
        if(coordinator)QCoreApplication::sendPostedEvents(coordinator,QEvent::MetaCall);
        else if(process_events)QCoreApplication::processEvents();
        QThread::msleep(1);
    }
}
inline void settle(int ms=60){QElapsedTimer timer;timer.start();wait([&]{return timer.elapsed()>=ms;},ms+100);}
inline NumericContract contract(std::size_t elements=1){
    static constexpr std::array<std::uint32_t,1> channels{0};
    NumericContract c;c.dtype=DType::UInt64;c.channel_order=channels;
    c.semantic=elements==1?Semantic::Scalar:Semantic::Numeric;
    c.shape.rank=elements==1?Rank::Scalar:Rank::Vector;
    if(elements!=1){c.shape.axes[0]=Axis::Declared;c.shape.extents[0]={elements,elements};}
    c.representation.encoding=StorageEncoding::Native;c.representation.alignment=8;
    c.clock.domain="transport.fixture";return c;
}
inline FrameLimits sdk_frame_limits() noexcept {
    return graph_core::frames::detail::wire_limits(remote_numeric::nd::desktop_limits().frame);
}
inline domain::NumericProcessingGraph graph(std::string id="transport",std::size_t elements=1){
    domain::OwnedProcessingContract owner;
    require(domain::own_processing_contract(contract(elements),sdk_frame_limits(),16384,owner)==Status::ok,"own fixture contract");
    domain::ConfiguredProcessingNode input;input.id=0;input.kind="NetworkInput";
    input.outputs.push_back({0,domain::PortDirection::Output,owner});
    domain::ConfiguredProcessingNode output;output.id=1;output.kind="NetworkOutput";
    output.inputs.push_back({0,domain::PortDirection::Input,owner});
    domain::NumericProcessingGraph g;g.graph_id=std::move(id);g.nodes={input,output};g.edges={{0,1,0,0}};return g;
}
inline EndpointIdentity sink(const domain::NumericProcessingGraph& g){return {g.graph_id,1,pipeline::PortDirection::Input,0};}
inline EngineCommand apply(const domain::NumericProcessingGraph& graph){
    EngineCommand command;command.kind=EngineCommand::ApplyGraph;command.processing=make_graph_submission(graph);return command;
}
struct Replies {
    EnginePort& port;std::map<quint64,EngineReply> values;
    explicit Replies(EnginePort& p):port(p){port.set_reply_handler([this](EngineReply r){values[r.request_id]=std::move(r);});}
    ~Replies(){port.set_reply_handler({});}
    EngineReply submit(EngineCommand command){const auto id=port.submit(std::move(command));require(wait([&]{return values.contains(id);}),"canonical command reply timeout");auto result=std::move(values.at(id));values.erase(id);return result;}
    void accepted(EngineCommand command){const auto result=submit(std::move(command));if(!result.accepted)std::fprintf(stderr,"canonical command rejected: %s\n",qPrintable(result.error));require(result.accepted,"canonical command rejected");}
};
inline EngineCommand command(EngineCommand::Kind kind){EngineCommand c;c.kind=kind;return c;}
inline void connect(NumericRemoteEndpoint& remote,const NumericControlServer* server=nullptr){
 remote.connect_remote();const bool ready=wait([&]{return remote.snapshot().epoch!=0;});
 if(!ready)std::fprintf(stderr,"CONTROL connection diagnostics: server=%s client=%s warning=%s\n",server?qPrintable(server->error_string()):"not supplied",QJsonDocument(remote.snapshot().diagnostics).toJson(QJsonDocument::Compact).constData(),qPrintable(remote.network_warning()));
 require(ready,"CONTROL2 connection");
}
template<class State> inline FrameStamp feed_stamp(const State& state,std::uint64_t sequence) {
    FrameStamp stamp;stamp.epoch=state.epoch;stamp.graph_revision=state.graph_revision;
    stamp.producer_epoch=state.epoch;stamp.generation=1;stamp.sequence=stamp.source_sequence=sequence;
    stamp.stream_id="fixture";stamp.timestamp_ticks=std::int64_t(sequence);return stamp;
}
template<class Engine> inline void feed(Engine& engine,std::size_t elements,std::uint64_t sequence,std::uint64_t value,int node=0,QObject* coordinator=nullptr,bool process_events=true){
    auto c=contract(elements);std::vector<std::uint64_t> values(elements,value);
    for(std::size_t i=0;i<elements;++i)values[i]+=i;
    PlaneLayout plane{0,{8,0}};
    const auto stamp=feed_stamp(engine.snapshot(),sequence);
    DataFrameView frame{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{elements,1}}};
    auto status=desktop_frame_fixture::feed(engine,node,frame);
    if(status==Status::would_block)require(wait([&]{status=desktop_frame_fixture::feed(engine,node,frame);return status!=Status::would_block;},3000,coordinator,process_events),"offline fixture waits for retryable NotAccepted capacity");
    if(status!=Status::ok)std::fprintf(stderr,"canonical ingress node=%d sequence=%llu status=%d\n",node,(unsigned long long)sequence,int(status));
    require(status==Status::ok,"canonical ingress feed");
}
inline void await_terminal(NumericEngine& engine,std::uint64_t packets,QObject* coordinator=nullptr) {
    require(wait([&]{return engine.scheduler_diagnostics().value("terminal").toString().toULongLong()>=packets;},3000,coordinator),
        "all accepted fixture packets reach terminal acknowledgement");
}
inline void commit_ingress_without_tap_drain(NumericEngine& engine,int node,const DataFrameView& frame) {
    auto status=Status::would_block;
    require(wait([&]{status=desktop_frame_fixture::feed(engine,node,frame);return status!=Status::would_block;},3000,&engine) && status==Status::ok,
        "retry the identical offline frame until accepted");
    const auto accepted=engine.scheduler_diagnostics().value("accepted").toString().toULongLong();
    await_terminal(engine,accepted,&engine);
    require(wait([&]{return engine.scheduler_diagnostics().value("active_projections").toString().toULongLong()==0;},3000,&engine),
        "accepted observation reaches the sender FIFO without draining its timer");
}

inline std::uint64_t value(const DeliveredNumericFrame& frame,std::size_t index=0){
    require(frame.frame&&frame.status==Status::ok&&frame.frame.stamp().available,"available numeric delivery");
    const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
    require(view.contract->dtype==DType::UInt64,"transport must preserve UInt64 storage");
    const auto result=frame.frame.number(0,index);
    require(result && std::holds_alternative<std::uint64_t>(*result),"exact uint64 delivery");
    return std::get<std::uint64_t>(*result);
}
// Scalar/vector observation follows the owning event API. query_numeric is
// specifically a cold History snapshot API, not a scalar latest-value cache.
struct FrameProbe {
    struct Shared {
        std::mutex mutex;
        std::condition_variable delivered;
        DeliveredNumericFrame frame;
        std::size_t count=0;
    };
    NumericEngine& engine;std::shared_ptr<Shared> shared=std::make_shared<Shared>();std::uint64_t token=0;
    FrameProbe(NumericEngine& e,EndpointIdentity endpoint,bool (*accept)(const DeliveredNumericFrame&)=nullptr):engine(e){
        token=engine.subscribe_numeric_tap({std::move(endpoint)},[state=shared,accept](DeliveredNumericFrame frame){
            if(accept && !accept(frame))return;
            {
                std::lock_guard lock(state->mutex);
                state->frame=std::move(frame);
                ++state->count;
            }
            state->delivered.notify_all();
        },{});
        require(token!=0,"owning numeric probe subscription");
    }
    ~FrameProbe(){engine.unsubscribe_numeric_tap(token);}
    DeliveredNumericFrame latest()const{std::lock_guard lock(shared->mutex);return shared->frame;}
    std::size_t count()const{std::lock_guard lock(shared->mutex);return shared->count;}
    bool available()const{auto f=latest();return f.status==Status::ok&&f.frame&&f.frame.stamp().available;}
    bool equals(std::uint64_t expected)const{return matches(latest(),expected);}
    bool wait_for_value(std::uint64_t expected,std::chrono::milliseconds timeout)const {
        std::unique_lock lock(shared->mutex);
        return shared->delivered.wait_for(lock,timeout,[&]{return matches(shared->frame,expected);});
    }
private:
    static bool matches(const DeliveredNumericFrame& frame,std::uint64_t expected) {
        return frame.status==Status::ok && frame.frame && frame.frame.stamp().available && value(frame)==expected;
    }
};
template<class Engine> inline DeliveredNumericFrame query(Engine& engine,const EndpointIdentity& endpoint){DeliveredNumericFrame result;require(desktop_frame_fixture::query_until_ready(engine,endpoint,result)==Status::ok,"cold numeric query");return result;}
}
