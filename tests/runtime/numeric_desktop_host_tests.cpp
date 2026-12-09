#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include <algorithm>
#include "../support/numeric_transport_fixture.h"
#include "numeric_preview_cadence_fixture.h"
#include <control/numeric_desktop_host.h>
#include <core_app/numeric_default_graph.h>
#include <domain/graph/node_factory.h>
#include <bit>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <chrono>
#include <atomic>
#include <exception>
#include <new>
#include <string_view>
#include <thread>
#include <QTimer>
#include <QSemaphore>
using namespace transport_fixture;
namespace {
thread_local std::size_t* maximum_preflight_allocation=nullptr;
struct PreflightAllocationProbe {
 std::size_t maximum=0;
 PreflightAllocationProbe(){maximum_preflight_allocation=&maximum;}
 ~PreflightAllocationProbe(){maximum_preflight_allocation=nullptr;}
};
}
void* operator new(std::size_t bytes) {
 if(auto* maximum=maximum_preflight_allocation)*maximum=std::max(*maximum,bytes);
 if(auto* pointer=std::malloc(bytes?bytes:1))return pointer;
 throw std::bad_alloc();
}
void* operator new[](std::size_t bytes){return ::operator new(bytes);}
void operator delete(void* pointer) noexcept {std::free(pointer);}
void operator delete[](void* pointer) noexcept {std::free(pointer);}
void operator delete(void* pointer,std::size_t) noexcept {std::free(pointer);}
void operator delete[](void* pointer,std::size_t) noexcept {std::free(pointer);}
static domain::NumericProcessingGraph matrix_query_graph();
static void feed_query_matrix(NumericDesktopHost&,const domain::NumericProcessingGraph&);
static void selective_snapshot_query() {
 NumericDesktopHost host;auto g=matrix_query_graph();auto other=g.nodes[1];other.id=2;
 g.nodes.push_back(std::move(other));g.edges.push_back({0,2,0,0});
 {Replies replies(host);replies.accepted(apply(g));}
 const auto first=sink(g);const EndpointIdentity second{g.graph_id,2,pipeline::PortDirection::Input,0};
 require(host.subscribe_numeric_frames({first,second}),"selective snapshot subscription");
 std::array<unsigned,4> delivered{};
 std::vector<domain::NodeId> order;
 host.set_numeric_frame_handler([&](auto frame){if(frame.context && frame.frame && frame.status==Status::ok){
  const auto node=frame.context->endpoint.node;++delivered[node];order.push_back(node);
 }});
 feed_query_matrix(host,g);
 require(wait([&]{return delivered[1] && delivered[2];}),"selective fixture current values");settle(30);delivered={};
 for(unsigned i=0;i<100;++i)host.request_numeric_preview_snapshot(first);
 require(wait([&]{return delivered[1]!=0;}),"targeted cold return without new ingress");settle(30);
 require(delivered[1]==1 && delivered[2]==0,"targeted refresh repeated or queried an unrelated endpoint");
 order.clear();
 host.request_numeric_preview_snapshot(first);
 host.request_numeric_preview_snapshot(second);
 host.request_numeric_snapshot(second);
 require(wait([&]{return order.size()>=2;}),"ordered and preview endpoints must both return");settle(30);
 require(order==std::vector<domain::NodeId>{2,1},"ordered demand must supersede matching preview and run before unrelated preview");
 const auto before=delivered;
 host.request_numeric_snapshots();
 require(wait([&]{return delivered[1]>before[1] && delivered[2]>before[2];}),"full cold recovery lost selected endpoints");
}
static domain::NumericProcessingGraph number_accumulator_graph(std::size_t capacity=4) {
 auto g=graph("number-accumulator-preview");
 const domain::ProcessingAdmissionLimits admission{32,64,16,16,256,65536,
     sdk_frame_limits()};
 domain::NodeFactorySettings settings;settings.history_capacity=capacity;
 domain::ConfiguredProcessingNode history;
 require(bool(domain::make_processing_node("NumberAccumulator",2,admission,history,settings)),
         "NumberAccumulator existing factory");
 history.parameters=domain::HistoryProcessingParameters{capacity};
 require(bool(domain::configure_processing_input(history,g.nodes[0].outputs[0].contract.view(),admission)),
         "NumberAccumulator scalar input contracts");
 g.nodes[1].inputs[0].contract=history.outputs[0].contract;
 g.nodes.push_back(std::move(history));
 g.edges={{0,2,0,0},{2,1,0,0}};
 auto second=g.nodes[1];second.id=3;g.nodes.push_back(std::move(second));g.edges.push_back({2,3,0,0});
 return g;
}
static void verify_vector_history(const DeliveredNumericFrame& snapshot,std::uint64_t ordinal,std::uint64_t filled) {
 require(filled==4 && ordinal==6,"NumberAccumulator preserves capacity and exact ordinal");
 require(snapshot.frame&&snapshot.status==Status::ok,"NumberAccumulator snapshot unavailable");
 const auto frame=pipeline::frame_view(snapshot.frame);const auto& view=std::get<NumericView>(frame.payload);
 require(view.contract->semantic==Semantic::History && view.contract->shape.rank==Rank::Vector &&
         view.actual[0]==4,"NumberAccumulator emits vector history");
 for(std::size_t index=0;index<4;++index){
     std::uint64_t actual=0;
     require(load_element(view,{0,index,0},actual)==Status::ok && actual==index+3,
             "One incoming number shifts existing history values");
 }
}
static void verify_selective_vector_history(NumericDesktopHost& observer,const EndpointIdentity& selected,bool latest=false) {
 struct Snapshot {DeliveredNumericFrame frame;std::uint64_t ordinal=0,filled=0;};
 std::map<EndpointIdentity,Snapshot> received;
 observer.set_numeric_history_snapshot_handler([&](auto frame,std::uint64_t ordinal,std::uint64_t filled){
     if(frame.context){const auto endpoint=frame.context->endpoint;received[endpoint]={std::move(frame),ordinal,filled};}
 });
 if(latest)observer.request_numeric_preview_snapshot(selected);
 else observer.request_numeric_snapshot(selected);
 require(wait([&]{return received.contains(selected);}),"selected vector History snapshot missing");
 settle();observer.set_numeric_history_snapshot_handler({});
 require(received.size()==1,"selective query restored an unrelated vector History port");
 const auto& result=received.at(selected);
 verify_vector_history(result.frame,result.ordinal,result.filled);
}
static void subscribe_vector_history(NumericDesktopHost& observer,const EndpointIdentity& first,const EndpointIdentity& second) {
 std::set<EndpointIdentity> restored;
 observer.set_numeric_history_snapshot_handler([&](auto frame,std::uint64_t ordinal,std::uint64_t filled){
     if(frame.context&&frame.frame&&ordinal==6&&filled==4)restored.insert(frame.context->endpoint);
 });
 const bool subscribed=observer.subscribe_numeric_frames({first,second});
 const bool bootstrapped=subscribed&&wait([&]{return restored.contains(first)&&restored.contains(second);});
 observer.set_numeric_history_snapshot_handler({});
 require(subscribed,"vector History subscription");
 require(bootstrapped,"initial vector History snapshots did not reach both ports");
}
static void number_accumulator_vector_history_snapshot(bool remote) {
 const auto g=number_accumulator_graph();const auto selected=sink(g);
 const EndpointIdentity other{g.graph_id,3,pipeline::PortDirection::Input,0};
 NumericDesktopHost producer;{Replies replies(producer);replies.accepted(apply(g));}
 // Seed History before subscribing so the automatic two-port recovery can
 // finish on observable snapshots before the selective request is measured.
 auto& engine=*producer.local_engine();
 for(std::uint64_t i=1;i<=6;++i)feed(engine,1,i,i);
 await_terminal(engine,6);
 std::unique_ptr<NumericDesktopHost> receiver;
 if(remote){
     require(producer.listen(QHostAddress::LocalHost,0),"vector History server");
     receiver=std::make_unique<NumericDesktopHost>(AudioSourceFactory{},"127.0.0.1",producer.server_port());
     receiver->connect_remote();
     require(wait([&]{return receiver->snapshot().graph_revision==producer.snapshot().graph_revision;}),"vector History handshake");
 }
 auto& observer=receiver?*receiver:producer;
 subscribe_vector_history(observer,selected,other);
 verify_selective_vector_history(observer,selected);
 if(!remote)verify_selective_vector_history(observer,selected,true);
}
static domain::NumericProcessingGraph independent_history_graph() {
 auto g=number_accumulator_graph(12);
 for(std::size_t index=0;index<3;++index){
  auto node=g.nodes[index];node.id+=10;g.nodes.push_back(std::move(node));
 }
 g.edges.push_back({10,12,0,0});
 g.edges.push_back({12,11,0,0});
 return g;
}
static void verify_overflow_history_values(const DeliveredNumericFrame& frame,std::uint64_t filled) {
 require(frame.frame && filled==9,"retained full history must cover all nine real rows");
 const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
 require(view.actual[0]>=filled,"snapshot has storage for every recovered value");
 const auto start=view.actual[0]-std::size_t(filled);
 for(std::size_t i=0;i<filled;++i){
  std::uint64_t value=0;
  require(load_element(view,{0,start+i,0},value)==Status::ok && value==i+1,
      "owning recovery must include the evicted second value and every current suffix value in order");
 }
}
static void send_new_history_generation(NumericEngine& engine,std::uint64_t sequence) {
 auto c=contract();const std::uint64_t value=100+sequence;const PlaneLayout plane{0,{8,0}};
 auto stamp=feed_stamp(engine.snapshot(),sequence);stamp.generation=2;stamp.discontinuity=sequence==1;
 const DataFrameView frame{stamp,NumericView{&c,std::as_bytes(std::span(&value,1)),std::span(&plane,1),{1,1}}};
 auto status=Status::would_block;
 require(wait([&]{status=desktop_frame_fixture::feed(engine,0,frame);return status!=Status::would_block;},3000,nullptr,false) &&
     status==Status::ok,"publish new History generation without draining the GUI");
}
static void verify_queued_history_boundary(NumericEngine& engine,const std::atomic_uint64_t& published,
    const DeliveredNumericFrame& snapshot,const std::uint64_t& ordinal,const std::uint64_t& filled) {
 // The old ordinary notice is ahead of this real, lower-ordinal generation
 // boundary when the eight-slot mailbox finally evicts it.
 for(std::uint64_t sequence=1;sequence<=8;++sequence){
  send_new_history_generation(engine,sequence);
  require(wait([&]{return published.load()==sequence;},3000,nullptr,false),"new generation History row must enter delivery");
 }
 require(wait([&]{return snapshot.frame&&snapshot.frame.stamp().generation==2&&ordinal==8;}),
     "ordered boundary recovery must not be hidden behind the older eviction");
 const auto view=std::get<NumericView>(pipeline::frame_view(snapshot.frame).payload);
 std::uint64_t first=0,last=0;
 require(filled==8&&view.actual[0]>=filled&&load_element(view,{0,view.actual[0]-8,0},first)==Status::ok&&
     load_element(view,{0,view.actual[0]-1,0},last)==Status::ok&&first==101&&last==108,
     "recovered snapshot must contain only the new generation's actual suffix");
}
static std::uint64_t observe_independent_history_publications(NumericEngine& engine,const EndpointIdentity& first,
    const EndpointIdentity& second,const std::shared_ptr<std::array<std::atomic_uint64_t,2>>& published) {
 const auto tap=engine.subscribe_numeric_tap({first,second},{},[published](const auto& row){
  if(row.event!=NumericHistoryEvent::Row || !row.compact.context)return;
  const auto index=row.compact.context->endpoint.node==1?0:1;
  (*published)[index].store(row.accepted_row_ordinal);
 });
 require(tap!=0,"observe both independent History ports before preview queuing");
 return tap;
}
static void selective_history_overflow_recovery() {
 auto g=independent_history_graph();
 NumericDesktopHost host;{Replies replies(host);replies.accepted(apply(g));}
 auto& engine=*host.local_engine();
 const auto first=sink(g);const EndpointIdentity second{g.graph_id,11,pipeline::PortDirection::Input,0};
 const auto published=std::make_shared<std::array<std::atomic_uint64_t,2>>();
 const auto tap=observe_independent_history_publications(engine,first,second,published);
 const auto send=[&](int branch,std::uint64_t ordinal) {
  feed(engine,1,ordinal,ordinal,branch*10,nullptr,false);
  require(wait([&]{return (*published)[branch].load()==ordinal;},3000,nullptr,false),
      "accepted History row must reach its producer tap while the GUI is paused");
 };
 send(0,1);send(1,1);
 std::array<std::uint64_t,2> snapshots{},rows{};
 DeliveredNumericFrame recovered;std::uint64_t filled=0;
 host.set_numeric_history_snapshot_handler([&](auto frame,std::uint64_t ordinal,std::uint64_t count){
  if(!frame.context||!frame.frame)return;
  if(frame.context->endpoint==first){snapshots[0]=ordinal;recovered=std::move(frame);filled=count;}
  else snapshots[1]=ordinal;
 });
 host.set_numeric_history_handler([&](auto row){
  if(row.compact.context && row.event==NumericHistoryEvent::Row)
   rows[row.compact.context->endpoint==first?0:1]=row.accepted_row_ordinal;
 });
 require(host.subscribe_numeric_frames({first,second}),"subscribe to both histories");
 require(wait([&]{return snapshots[0]==1 && snapshots[1]==1;}),"establish a snapshot for each history");
 snapshots={};rows={};
 // Nine rows reach an eight-slot GUI queue. The first port loses its first row.
 // The second port's only update stays in the queued suffix.
 send(0,2);send(1,2);
 for(std::uint64_t ordinal=3;ordinal<=9;++ordinal)send(0,ordinal);
 host.set_numeric_preview_cadence_hz(240);
 require(QMetaObject::invokeMethod(&engine,[]{},Qt::BlockingQueuedConnection),
     "wait for the preview dispatch queued by the cadence update");
 require(wait([&]{return snapshots[0]==9;}),"lost row must recover from its authoritative history");
 verify_overflow_history_values(recovered,filled);
 require(rows[1]==2 && snapshots[1]==0,"overflow must deliver the unrelated row without polling its history");
 send(0,10);
 require(wait([&]{return rows[0]==10;}),"incremental delivery resumes with the unseen history suffix");
 send(0,11);
 verify_queued_history_boundary(engine,(*published)[0],recovered,snapshots[0],filled);
 engine.unsubscribe_numeric_tap(tap);
 host.set_numeric_history_handler({});host.set_numeric_history_snapshot_handler({});
}
struct PreviewHold {
 bool open=true;
 static bool ready(void* user) noexcept {return static_cast<PreviewHold*>(user)->open;}
 NumericEngine::ProjectionHooks hooks() noexcept {return {nullptr,this,{},nullptr,ready};}
};
static void event_preview_pending_and_reentrancy(){
 PreviewHold gate;NumericEngine engine({},nullptr,{},4*1024*1024,DefaultComputeWorkers,gate.hooks());
 auto g=graph("event.preview");{Replies replies(engine);replies.accepted(apply(g));}
 require(engine.subscribe_numeric_frames({sink(g)}),"event preview subscription");
 // A one-second deadline makes this a queued-wake test, rather than an
 // assertion that a particular platform can sustain an 8ms timer.
 engine.set_numeric_preview_cadence_hz(1);
 std::size_t calls=0;std::uint64_t latest=0;
 engine.set_numeric_frame_handler([&](const auto& f){++calls;latest=value(f);});
 feed(engine,1,1,1);
 require(wait([&]{return calls==1 && latest==1;},500,&engine),"idle preview waited for a periodic timer instead of queued wake");
 gate.open=false;
 for(std::uint64_t i=2;i<=40;++i)feed(engine,1,i,i);
 await_terminal(engine,40);
 require(calls==1,"pending preview burst ignored its existing deadline");
 // Updating cadence must re-evaluate already pending work; no new ingress is
 // supplied after this call, so a lost wake cannot be hidden by another frame.
 gate.open=true;engine.set_numeric_preview_cadence_hz(240);
 require(wait([&]{return latest==40;}),"pending latest preview lost after cadence change");
 require(calls==2,"latest-only burst published intermediate scalar revisions");

 settle(10);std::size_t depth=0,maxDepth=0,reentrantCalls=0;
 engine.set_numeric_frame_handler([&](const auto& f){
  ++depth;maxDepth=std::max(maxDepth,depth);++reentrantCalls;latest=value(f);
  if(latest==41){
   feed(engine,1,42,42);
   engine.set_numeric_preview_cadence_hz(240);
   QCoreApplication::processEvents();
   // Retire the copied callback while a nested event loop has run. The
   // generation/handler fence must also cover frames queued by this callback.
   engine.subscribe_numeric_frames({});
  }
  --depth;
 });
 feed(engine,1,41,41);require(wait([&]{return reentrantCalls!=0;}),"reentrant preview initial delivery");
 settle(20);
 require(maxDepth==1&&reentrantCalls==1&&latest==41,"reentrant preview bypassed flush or subscription fence");
}
static void matrix_lineage_transition(NumericDesktopHost& producer,NumericDesktopHost& host,
 const NumericContract& c,const FrameLimits& limits,const std::array<std::uint64_t,6>& values,
 const PlaneLayout& plane,FrameStamp stamp,std::size_t& frames,std::size_t& history) {
  // The same physical Matrix endpoint may carry an explicit ring and later a
  // dense current value. Retirement must reflect the latest accepted lineage.
  auto arena=std::make_shared<remote_numeric::Arena>(graph_core::frames::detail::own_limits(limits));graph_core::frames::OwnedFrame ring;
  stamp.sequence=stamp.source_sequence=2;
  const DataFrameView input{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{2,3},{2,0,{}}}};
  require(arena->pool.retain(graph_core::frames::detail::own_view(input),ring)==graph_core::frames::Status::ok,"Matrix ring transition retention");
  require(desktop_frame_fixture::feed_owned(producer,0,ring,2,arena,2)==Status::ok,"Matrix explicit ring transition");
  require(wait([&]{return history>0;}),"Matrix ring transition event missing");
  const auto beforeDense=frames;stamp.sequence=stamp.source_sequence=3;
  require(desktop_frame_fixture::feed(producer,0,{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{2,3}}})==Status::ok,"Matrix dense transition");
  require(wait([&]{return frames>beforeDense;}),"Matrix dense transition missing");settle();
  const auto beforeRetire=history;host.disconnect_remote();settle();
  require(history==beforeRetire,"remote retirement invented History after dense Matrix transition");
}
static domain::NumericProcessingGraph slow_history_graph() {
 auto g=graph("slow.history",2);auto h=contract(2);h.semantic=Semantic::History;h.history_element=Semantic::Numeric;
 h.shape={Rank::Matrix,{Axis::Time,Axis::Declared},{ExtentBounds{0,16},ExtentBounds{2,2}}};
 auto count=contract();count.quantity=Quantity::FilledFrameCount;count.unit=NumericUnit::Frames;
 const auto own=[](const NumericContract& c){domain::OwnedProcessingContract result;
  require(domain::own_processing_contract(c,sdk_frame_limits(),16384,result)==Status::ok,"slow History contract");return result;};
 domain::ConfiguredProcessingNode history;history.id=2;history.kind="Spectrogram";history.parameters=domain::HistoryProcessingParameters{16};
 history.inputs=g.nodes[1].inputs;history.outputs={{0,domain::PortDirection::Output,own(h)},{1,domain::PortDirection::Output,own(count)}};
 g.nodes[1].inputs[0].contract=history.outputs[0].contract;g.nodes.push_back(std::move(history));g.edges={{0,2,0,0},{2,1,0,0}};
 return g;
}
static domain::NumericProcessingGraph resume_graph(const domain::ProcessingAdmissionLimits& admission) {
auto defaults=numeric_default_graph();auto history=*std::find_if(defaults.nodes.begin(),defaults.nodes.end(),[](const auto& n){return n.id==7;}),output=*std::find_if(defaults.nodes.begin(),defaults.nodes.end(),[](const auto& n){return n.id==8;});
 history.parameters=domain::HistoryProcessingParameters{64};
 require(bool(domain::derive_processing_node_contracts(history,admission)),"resume History contract derivation");
 output.inputs[0].contract=history.outputs[0].contract;
 domain::ConfiguredProcessingNode input;input.id=1;input.kind="NetworkInput";input.outputs.push_back({0,domain::PortDirection::Output,history.inputs[0].contract});domain::NumericProcessingGraph g;g.graph_id="main";g.nodes={input,history,output};g.edges={{1,7,0,0},{7,8,0,0}};
 return g;
}
static void current_provider_values(const DeliveredNumericFrame& full,std::span<const float> values) {
 const auto snapshot=std::get<NumericView>(pipeline::frame_view(full.frame).payload);
 require(snapshot.actual[0]==64,"provider boundary changed History capacity");
 for(std::size_t row=0;row<64;++row)for(std::size_t band=0;band<50;++band){float actual=0;
  const auto padding=values.size()<64?64-values.size():0;
  const float expected=row<padding?0:values[values.size()-(64-row)];
  require(load_element(snapshot,{0,row,band},actual)==Status::ok&&actual==expected,"provider boundary retained an old row or changed current values");}
}
template<class Process>
static void resume_provider_boundaries(NumericDesktopHost& host,DeliveredNumericFrame& full,
 std::uint64_t& fullOrdinal,std::uint64_t& fullFilled,std::uint64_t& row,FrameStamp& compactStamp,
 std::uint64_t& generation,std::uint64_t& producerEpoch,bool& discontinuity,std::uint64_t& lastSequence,const Process& process) {
 // Same-provider delivery gaps preserve completed rows. A new producer or
 // generation replaces them before the next publication.
 std::vector<float> expected;for(int value=1;value<=81;++value)expected.push_back(float(value));
 std::uint64_t expected_ordinal=81;
 for(int boundary=0;boundary<3;++boundary){
  row=0;if(boundary==1)++generation;if(boundary==2)++producerEpoch;
  discontinuity=boundary==0;const auto sourceSequence=boundary?1:lastSequence+1;
  if(boundary){expected.clear();expected_ordinal=0;}
  process(sourceSequence);expected.push_back(float(sourceSequence));++expected_ordinal;discontinuity=false;
  require(wait([&]{return row==expected_ordinal;}),"source boundary first compact row missing");
  require(compactStamp.discontinuity&&compactStamp.producer_epoch==producerEpoch&&compactStamp.generation==generation,"compact boundary provenance/discontinuity lost");
  require(compactStamp.source_sequence==sourceSequence,"first compact row lost source sequence");
  process(sourceSequence+1);expected.push_back(float(sourceSequence+1));++expected_ordinal;
  require(wait([&]{return row==expected_ordinal;}),"post-boundary compact ordinal continuity lost");
  require(!compactStamp.discontinuity,"boundary flag leaked into next compatible row");
  full={};fullOrdinal=0;host.request_numeric_snapshots();
  require(wait([&]{return full.frame&&fullOrdinal==expected_ordinal;}),"authoritative provider snapshot missing");
  require(fullFilled==std::min<std::size_t>(64,expected.size()),"provider boundary changed retained History occupancy");
  current_provider_values(full,expected);
  const auto stamp=pipeline::frame_view(full.frame).stamp;require(stamp.producer_epoch==producerEpoch&&stamp.generation==generation,"cold boundary snapshot provenance changed");
 }
}
static void verify_ordinary_matrix_query(NumericDesktopHost& host,std::size_t& frames,const std::size_t& history,const EndpointIdentity& endpoint,const DeliveredNumericFrame& latest,const std::array<std::uint64_t,6>& values) {
 const auto before=frames;
 host.request_numeric_snapshots();require(wait([&]{return frames>before;}),"ordinary Matrix cold query response");
 require(history==0,"passive tag or Matrix rank triggered History path");
 const auto description=latest.frame.description();
 require(description && description->shape==SessionFrameShape::Matrix &&
     description->extents==std::array<std::size_t,2>{2,3} && description->planes==1,"ordinary Matrix geometry changed");
 const auto numeric=std::get<NumericView>(pipeline::frame_view(latest.frame).payload);
 require(!numeric.ring.capacity && numeric.contract->dtype==DType::UInt64,"ordinary Matrix changed layout or storage width");
 for(std::size_t row=0;row<2;++row)for(std::size_t column=0;column<3;++column){
     const auto exact=latest.frame.number(0,row,column);
     require(exact && std::holds_alternative<std::uint64_t>(*exact) &&
         std::get<std::uint64_t>(*exact)==values[row*3+column],"ordinary Matrix query lost exact bits");
 }

}
static void observe_ordinary_matrix(NumericDesktopHost& host,DeliveredNumericFrame& latest,std::size_t& frames,std::size_t& history,std::size_t& deliveries,SessionStatus& lastStatus) {
 host.set_numeric_frame_handler([&](const auto& value){++deliveries;lastStatus=value.status;if(value.frame && value.status==SessionStatus::ok){latest=value;++frames;}});
 host.set_numeric_history_handler([&](const auto&){++history;});
 host.set_numeric_history_snapshot_handler([&](const auto&,auto,auto){++history;});

}
static void ordinary_matrix_query(bool remote,Semantic tag){
 std::fprintf(stderr,"ordinary Matrix case remote=%d tag=%d\n",int(remote),int(tag));
 auto c=contract(6);c.semantic=tag;c.history_element=Semantic::Numeric;
 c.shape={Rank::Matrix,{Axis::Declared,Axis::Declared},{ExtentBounds{2,2},ExtentBounds{3,3}}};
 const auto limits=sdk_frame_limits();
 domain::OwnedProcessingContract owner;require(domain::own_processing_contract(c,limits,16384,owner)==Status::ok,"ordinary Matrix contract");
 auto g=graph("matrix.query");g.nodes[0].outputs[0].contract=owner;g.nodes[1].inputs[0].contract=owner;
 NumericDesktopHost producer;{Replies replies(producer);replies.accepted(apply(g));}
 std::unique_ptr<NumericDesktopHost> receiver;
 if(remote){require(producer.listen(QHostAddress::LocalHost,0),"Matrix query server");receiver=std::make_unique<NumericDesktopHost>(AudioSourceFactory{},"127.0.0.1",producer.server_port());receiver->connect_remote();require(wait([&]{return receiver->snapshot().graph_revision==producer.snapshot().graph_revision;}),"Matrix query connected");}
 auto& host=remote?*receiver:producer;const auto endpoint=sink(g);size_t frames=0,history=0,deliveries=0;SessionStatus lastStatus=SessionStatus::unavailable;DeliveredNumericFrame latest;
 observe_ordinary_matrix(host,latest,frames,history,deliveries,lastStatus);
 require(host.subscribe_numeric_frames({endpoint}),"ordinary Matrix subscription");
 // A successful subscribe call only queues the remote binding. Await the real
 // ACK/query completion boundary before sending the single loss-sensitive frame.
 if(remote){Replies ready(host);ready.accepted(command(EngineCommand::Snapshot));}
 settle();
 std::array<std::uint64_t,6> values{9007199254740993ULL,2,3,4,5,UINT64_MAX};PlaneLayout plane{0,{24,8}};
 FrameStamp stamp;stamp.producer_epoch=731;stamp.generation=1;stamp.sequence=stamp.source_sequence=1;
 require(desktop_frame_fixture::feed(producer,0,{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{2,3}}})==Status::ok,"ordinary Matrix feed");
 if(!wait([&]{return frames>0;})){
  DeliveredNumericFrame cached;const auto queried=desktop_frame_fixture::query(producer,endpoint,cached);const auto local=producer.snapshot(),visible=host.snapshot();
  std::fprintf(stderr,"Matrix live failed remote=%d tag=%d callbacks=%zu history=%zu status=%d query=%d cached=%d producerState=%d visibleState=%d epoch=%llu/%llu revision=%llu/%llu warning=%s\n",int(remote),int(tag),deliveries,history,int(lastStatus),int(queried),int(bool(cached.frame)),int(local.statuses.value("analyzer").state),int(visible.statuses.value("analyzer").state),(unsigned long long)local.epoch,(unsigned long long)visible.epoch,(unsigned long long)local.graph_revision,(unsigned long long)visible.graph_revision,qPrintable(host.network_warning()));
  throw std::runtime_error("ordinary Matrix live delivery");
 }
 verify_ordinary_matrix_query(host,frames,history,endpoint,latest,values);

 if(remote)matrix_lineage_transition(producer,host,c,limits,values,plane,stamp,frames,history);

}
static void owning_history_ingress(){
 auto c=contract(2);c.semantic=Semantic::History;c.history_element=Semantic::Numeric;
 c.shape.rank=Rank::Matrix;c.shape.axes={Axis::Time,Axis::Declared};c.shape.extents={ExtentBounds{0,96},ExtentBounds{2,2}};
 const auto limits=sdk_frame_limits();
 domain::OwnedProcessingContract owner;require(domain::own_processing_contract(c,limits,16384,owner)==Status::ok,"host History ingress contract");
 auto g=graph("host.history");g.nodes[0].outputs[0].contract=owner;g.nodes[1].inputs[0].contract=owner;
 NumericDesktopHost host;{Replies replies(host);replies.accepted(apply(g));}
 auto arena=std::make_shared<remote_numeric::Arena>(graph_core::frames::detail::own_limits(limits));std::array<std::uint64_t,192> values{};
 for(std::size_t row=32;row<96;++row){values[2*row]=9007199254740993ULL+row;values[2*row+1]=UINT64_MAX-row;}
 PlaneLayout plane{0,{16,8}};FrameStamp stamp;stamp.producer_epoch=731;stamp.generation=2;stamp.sequence=stamp.source_sequence=1;
 graph_core::frames::OwnedFrame owned;
 const DataFrameView input{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{96,2},{96,0,{}}}};
 require(arena->pool.retain(graph_core::frames::detail::own_view(input),owned)==graph_core::frames::Status::ok,"host owning History retention");
 require(desktop_frame_fixture::feed_owned(host,0,owned,81,arena,64)==Status::ok,"host full capacity partial occupancy ingress");
 // The engine must retain ownership after the caller's original payload changes.
 owned={};values.fill(0);DeliveredNumericFrame full;std::uint64_t ordinal=0,filled=0;
 require(desktop_frame_fixture::query_until_ready(host,sink(g),full,&ordinal,&filled)==Status::ok && ordinal==81 && filled==64,"host lost explicit occupancy or ordinal");
 const auto view=std::get<NumericView>(pipeline::frame_view(full.frame).payload);require(view.actual[0]==96 && view.actual[1]==2,"host padded History geometry");
 for(std::size_t row=0;row<96;++row){std::uint64_t a=0,b=0;
  require(load_element(view,{0,row,0},a)==Status::ok && load_element(view,{0,row,1},b)==Status::ok &&
          a==(row<32?0:9007199254740993ULL+row) && b==(row<32?0:UINT64_MAX-row),"host owning History lost exact padded suffix");
 }
}
static void capacity(){NumericDesktopHost host;std::set<quint64> submitted,completed;bool bad=false;
 host.set_reply_handler([&](const EngineReply& r){bad|=!r.request_id||!submitted.contains(r.request_id)||!completed.insert(r.request_id).second;});
 for(int i=0;i<128;++i){const auto id=host.submit(command(EngineCommand::Snapshot));require(id!=0,"reserved completion admission");submitted.insert(id);}
 require(host.submit(command(EngineCommand::Snapshot))==0,"overflow command dispatched without reply reservation");
 require(wait([&]{return completed.size()==128;})&&!bad&&completed==submitted,"admitted completion lost correlation");
 const auto id=host.submit(command(EngineCommand::Snapshot));require(id&&submitted.insert(id).second,"admission did not recover after drain");require(wait([&]{return completed.size()==129;}),"recovered completion");
}
static bool running_last_graph(const EngineSnapshot& snapshot) {
 return snapshot.processing&&snapshot.processing.id()=="last"&&snapshot.statuses.value("analyzer").state==State::Running;
}
static void live_replies(){
 std::vector<EngineReply> completed;NumericDesktopHost host;const auto first=graph("first"),last=graph("last");
 host.set_reply_handler([&](EngineReply reply){completed.push_back(std::move(reply));});
 const std::set<quint64> submitted{host.submit(apply(first)),host.submit(apply(last)),host.submit(command(EngineCommand::Snapshot))};
 require(submitted.size()==3&&!submitted.contains(0),"three distinct live completion submissions");
 require(wait([&]{
  const auto committed=host.local_engine()->snapshot();const auto published=host.snapshot();
  return running_last_graph(committed)&&running_last_graph(published)&&committed.graph_revision==published.graph_revision&&committed.epoch==published.epoch;
 },3000,nullptr,false),"coordinator commits the last running graph while owner replies are paused");
 const auto newest=host.snapshot();
 require(completed.empty(),"no application reply arrives before the owner event queue is drained");
 require(wait([&]{return completed.size()>=submitted.size();}),"all pending live completions reach the owner");
 std::set<quint64> correlated;
 for(const auto& reply:completed){
  require(reply.accepted&&running_last_graph(reply.snapshot)&&reply.snapshot.epoch==newest.epoch&&
      reply.snapshot.revision==newest.revision&&reply.snapshot.graph_revision==newest.graph_revision,"old completion rolled back newer graph or Stop");
  require(correlated.insert(reply.request_id).second,"live completion repeats a request ID");
 }
 require(correlated==submitted,"each submitted request has exactly one correlated newest-state reply");
}
static void rebound_reply_handler_ignores_obsolete_request() {
 NumericDesktopHost host;
 std::vector<quint64> previous,current;
 host.set_reply_handler([&](const auto& reply){previous.push_back(reply.request_id);});
 const auto obsolete=host.submit(command(EngineCommand::Snapshot));
 host.set_reply_handler([&](const auto& reply){current.push_back(reply.request_id);});
 const auto retained=host.submit(command(EngineCommand::Snapshot));
 require(obsolete && retained && wait([&]{return std::ranges::find(current,retained)!=current.end();}),
     "replacement handler did not receive its correlated completion");
 require(previous.empty() && current==std::vector{retained},"completion from a previous owner escaped to the rebound handler");
}
struct PreviewPublication {
 static inline std::weak_ptr<PreviewPublication> next_factory_gate;
 QSemaphore ready;
 std::atomic_bool armed=false;
 static bool before_flush(void* owner) noexcept {
  auto& gate=*static_cast<PreviewPublication*>(owner);
  if(gate.armed.exchange(false))gate.ready.release();
  return true;
 }
 static std::unique_ptr<NumericEngine> make_engine(AudioSourceFactory source,unsigned workers) {
  const auto self=next_factory_gate.lock();
  NumericEngine::ProjectionHooks hooks{nullptr,self.get(),self,nullptr,before_flush};
  return std::make_unique<NumericEngine>(std::move(source),nullptr,NumericEngine::ProfileDecorator{},4*1024*1024,workers,hooks);
 }
 static NumericDesktopHost::LocalEngineFactory factory(const std::shared_ptr<PreviewPublication>& gate) {
  next_factory_gate=gate;
  return make_engine;
 }
};
static bool finish_preview_publication(NumericDesktopHost& host,PreviewPublication& publication,std::uint64_t sample) {
 publication.armed=true;
 feed(*host.local_engine(),1,1,sample,0,nullptr,false);
 if(!publication.ready.tryAcquire(1,3000))return false;
 // The hook can precede a cadence delay. Reset that delay and wait behind the
 // flush queued on the engine, keeping the host's owner loop paused.
 host.set_numeric_preview_cadence_hz(240);
 return QMetaObject::invokeMethod(host.local_engine(),[]{},Qt::BlockingQueuedConnection);
}
static bool wait_for_worker_revision(NumericDesktopHost& host,quint64 expected) {
 QElapsedTimer deadline;deadline.start();
 while(host.snapshot().graph_revision<expected && !deadline.hasExpired(3000))
  if(!QMetaObject::invokeMethod(host.local_engine(),[]{},Qt::BlockingQueuedConnection))return false;
 return host.snapshot().graph_revision==expected;
}
static void snapshot_before_new_revision_data() {
 auto publication=std::make_shared<PreviewPublication>();
 NumericDesktopHost host({}, {},0,{},nullptr,PreviewPublication::factory(publication));
 const auto g=graph();
 {Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames({sink(g)}),"control cutoff preview subscription");
 const auto original=host.snapshot().graph_revision;
 std::vector<char> order;
 std::exception_ptr failure;
 bool queued=false;
 host.set_numeric_frame_handler([&](const auto& frame){
  if(frame.frame && frame.frame.stamp().available && frame.delivery.graph_revision==original+1 && value(frame)==41)order.push_back('D');
 });
 host.set_snapshot_handler([&](const auto& snapshot){
  if(snapshot.graph_revision==original+1){if(order.empty()||order.back()!='S')order.push_back('S');return;}
  if(snapshot.graph_revision!=original||queued||failure)return;
  try {
   require(host.submit(apply(g)) && wait_for_worker_revision(host,original+1),"new revision committed during the old snapshot callback");
   queued=finish_preview_publication(host,*publication,41);
  } catch(...) {failure=std::current_exception();}
 });
 require(wait([&]{return queued||failure;}),"held old snapshot never observed new frame publication");
 if(failure)std::rethrow_exception(failure);
 require(wait([&]{return std::ranges::find(order,'D')!=order.end();}),"one queued new-revision frame never reached its owner");
 require(order.size()>=2 && order[0]=='S' && order[1]=='D',"new-revision data escaped ahead of its snapshot");
}
static void rejected_apply_preserves_preview() {
 auto publication=std::make_shared<PreviewPublication>();
 NumericDesktopHost host({}, {},0,{},nullptr,PreviewPublication::factory(publication));
 const auto g=graph();
 {Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames({sink(g)}),"rejected Apply preview subscription");
 const auto revision=host.snapshot().graph_revision;
 std::vector<char> order;
 quint64 target=0;
 host.set_reply_handler([&](const auto& reply){
  if(reply.request_id==target && !reply.accepted && reply.snapshot.graph_revision==revision)order.push_back('R');
 });
 host.set_numeric_frame_handler([&](const auto& frame){
  if(frame.frame && frame.frame.stamp().available && frame.delivery.graph_revision==revision && value(frame)==41)order.push_back('D');
 });
 require(finish_preview_publication(host,*publication,41),"one scalar enqueued while the owner was paused");
 auto gate=std::make_shared<QSemaphore>();
 require(QMetaObject::invokeMethod(host.local_engine(),[gate]{gate->tryAcquire(1,3000);},Qt::QueuedConnection),"worker Apply hold queued");
 auto rejected=apply(g);rejected.expected_revision=revision+1;target=host.submit(std::move(rejected));
 QCoreApplication::sendPostedEvents(&host,QEvent::MetaCall);
 gate->release();
 require(target && order.empty(),"preview escaped while the rejected Apply was pending");
 require(wait([&]{return order.size()>=2;}),"same-revision rejection discarded the only queued scalar");
 QCoreApplication::sendPostedEvents(&host,QEvent::MetaCall);
 require(order==std::vector<char>{'R','D'},"rejected Apply must release its scalar exactly once after the correlated reply");
}
static void apply_does_not_block_owner() {
 NumericDesktopHost host;const auto graph=transport_fixture::graph("asynchronous-apply");
 std::atomic_bool preparing=false,release=false,timed_out=false;
 QMetaObject::invokeMethod(host.local_engine(),[&]{
   preparing.store(true,std::memory_order_release);
   const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
   while(!release.load(std::memory_order_acquire)&&std::chrono::steady_clock::now()<deadline)QThread::msleep(1);
   timed_out.store(!release.load(std::memory_order_acquire),std::memory_order_release);
 },Qt::QueuedConnection);
 const bool held=wait([&]{return preparing.load(std::memory_order_acquire);});
 Replies replies(host);const auto request=host.submit(apply(graph));
 bool owner_turn=false;
 QTimer::singleShot(0,&host,[&]{owner_turn=true;release.store(true,std::memory_order_release);});
 const bool completed=wait([&]{return replies.values.contains(request);});
 release.store(true,std::memory_order_release);
 require(held && request && owner_turn && !timed_out.load() && completed,"owner event loop stalled during accepted Apply");
 require(replies.values.at(request).accepted && host.snapshot().processing.id()==graph.graph_id,
         "asynchronous Apply reply lost correlation or committed the wrong graph");
}
static void reentrant(const char* mode){NumericDesktopHost host;Replies replies(host);auto g=graph();replies.accepted(apply(g));require(host.subscribe_numeric_frames({sink(g)}),"host subscription");
 std::size_t frames=0;bool changed=false;quint64 target=0;
 host.set_numeric_frame_handler([&](auto){++frames;});
 host.set_reply_handler([&](const EngineReply& r){if(r.request_id!=target||changed)return;changed=true;
  if(QByteArray(mode)=="apply"){g.nodes[1].enabled=false;host.submit(apply(g));}
  else host.subscribe_numeric_frames({});});
 feed(*host.local_engine(),1,1,41);feed(*host.local_engine(),1,2,42);QThread::msleep(40);
 target=host.submit(command(EngineCommand::Snapshot));QThread::msleep(20);
 require(wait([&]{return changed;}),"reentrant command completion");settle();require(frames==0,"popped data suffix delivered after reentrant Apply/subscription");
}
static void lifetime(){auto host=std::make_unique<NumericDesktopHost>();auto g=graph();{Replies replies(*host);replies.accepted(apply(g));}require(host->subscribe_numeric_frames({sink(g)}),"lifetime subscription");
 // Remove Replies before endpoint destruction; callback owns no borrowed payload.
 host->set_reply_handler({});std::size_t calls=0;
 host->set_numeric_frame_handler([&](auto){++calls;host.reset();});
 feed(*host->local_engine(),1,1,1);feed(*host->local_engine(),1,2,2);QThread::msleep(40);
 require(wait([&]{return !host;}),"reentrant host destruction");require(calls==1,"callback suffix after host destruction");
 // Replies references an endpoint, so its lifetime cannot outlive that endpoint.
}
static void newest_and_rebind(){NumericDesktopHost host;auto g=graph();{Replies replies(host);replies.accepted(apply(g));}require(host.subscribe_numeric_frames({sink(g)}),"newest subscription");
 std::size_t calls=0;bool unavailable=false;
 host.set_numeric_frame_handler([&](const DeliveredNumericFrame& f){++calls;unavailable=f.status==Status::unavailable||(f.frame&&!pipeline::frame_view(f.frame).stamp.available);});
 for(std::uint64_t i=1;i<=32;++i)feed(*host.local_engine(),1,i,i,0,nullptr,false);
 auto c=contract();auto stamp=feed_stamp(host.snapshot(),33);stamp.available=false;
 const DataFrameView terminal{stamp,NumericView{&c,{},{},{1,1}}};
 auto status=Status::would_block;
 require(wait([&]{status=desktop_frame_fixture::feed(host,0,terminal);return status!=Status::would_block;},3000,nullptr,false) && status==Status::ok,"unavailable terminal ingress");
 require(wait([&]{return host.local_engine()->scheduler_diagnostics()["terminal"].toString().toULongLong()>=33;},3000,nullptr,false),"unavailable terminal commits while GUI delivery is paused");
 require(wait([&]{return unavailable;})&&calls<=8,"bounded GUI saturation lost newest terminal unavailable");
 calls=0;host.set_numeric_frame_handler([&](auto){++calls;host.set_numeric_frame_handler({});});
 feed(*host.local_engine(),1,34,34);feed(*host.local_engine(),1,35,35);QThread::msleep(40);require(wait([&]{return calls==1;}),"rebind first frame");settle();require(calls==1,"old handler continued after reentrant unset");
 std::size_t replacement=0;host.set_numeric_frame_handler([&](auto){++replacement;});feed(*host.local_engine(),1,36,36);require(wait([&]{return replacement==1;}),"replacement handler did not receive fresh frame");
}
static domain::NumericProcessingGraph matrix_query_graph(){
 auto c=contract(6);c.shape={Rank::Matrix,{Axis::Declared,Axis::Declared},{ExtentBounds{2,2},ExtentBounds{3,3}}};
 domain::OwnedProcessingContract owner;require(domain::own_processing_contract(c,sdk_frame_limits(),16384,owner)==Status::ok,"async Matrix contract");
 auto g=graph("async.matrix",6);g.nodes[0].outputs[0].contract=owner;g.nodes[1].inputs[0].contract=owner;return g;
}
static void feed_query_matrix(NumericDesktopHost& host,const domain::NumericProcessingGraph& g){
 const auto c=std::get<NumericContract>(g.nodes[0].outputs[0].contract.view());
 std::array<std::uint64_t,6> values{41,42,43,44,45,46};PlaneLayout plane{0,{24,8}};FrameStamp stamp;
 stamp.producer_epoch=host.snapshot().epoch;stamp.generation=1;stamp.sequence=stamp.source_sequence=1;
 require(desktop_frame_fixture::feed(host,0,{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{2,3}}})==Status::ok,"async Matrix feed");
}

struct SubscriptionWorkerGate {
 QSemaphore entered,release;
 std::atomic_bool expired=false;
};

static std::shared_ptr<SubscriptionWorkerGate> hold_subscription_worker(NumericDesktopHost& host) {
 auto gate=std::make_shared<SubscriptionWorkerGate>();
 require(QMetaObject::invokeMethod(host.local_engine(),[gate]{
  gate->entered.release();
  gate->expired=!gate->release.tryAcquire(1,5000);
 },Qt::QueuedConnection),"subscription worker gate queued");
 require(gate->entered.tryAcquire(1,5000),"subscription worker gate entered");
 return gate;
}

static std::vector<EndpointIdentity> oversized_subscriptions(const std::string& graph_id) {
 std::vector<EndpointIdentity> endpoints;
 for(int id=4096;id<4096+2049;++id)endpoints.push_back({graph_id,id,pipeline::PortDirection::Input,0});
 return endpoints;
}

static void verify_rejected_subscription_recovery(NumericDesktopHost& host,const EndpointIdentity& retained,
 unsigned& received,unsigned& failures,const EnginePort::SubscriptionRejection& reject) {
 host.request_numeric_snapshot(retained);
 QCoreApplication::sendPostedEvents(&host,QEvent::MetaCall);
 const auto before=received;
 auto gate=hold_subscription_worker(host);
 host.request_numeric_frame_subscription(oversized_subscriptions(retained.graph_id),reject);
 QCoreApplication::sendPostedEvents(&host,QEvent::MetaCall);
 const bool withheld=received==before;
 gate->release.release();
 require(withheld,"a superseded Matrix was delivered before the rejection");
 require(wait([&]{return failures==1;},6000),"latest subscription rejection was lost");
 require(wait([&]{return received>before;},6000),"a rejected change did not restore the retained preview");
}

static void async_subscription() {
 NumericDesktopHost host;
 auto g=matrix_query_graph();
 auto other=g.nodes[1];other.id=2;g.nodes.push_back(std::move(other));g.edges.push_back({0,2,0,0});
 {Replies replies(host);replies.accepted(apply(g));}
 const auto first=sink(g);
 const EndpointIdentity second{g.graph_id,2,pipeline::PortDirection::Input,0};
 require(host.subscribe_numeric_frames({first,second}),"initial Matrix subscriptions");
 std::array<unsigned,3> received{};
 host.set_numeric_frame_handler([&](const auto& frame){
  if(frame.context&&frame.frame&&frame.status==Status::ok&&value(frame)==41)++received.at(frame.context->endpoint.node);
 });
 feed_query_matrix(host,g);
 require(wait([&]{return received[1]>0&&received[2]>0;},6000),"both Matrix ports have observed source data");
 {DeliveredNumericFrame cached;
  const auto status=desktop_frame_fixture::query_until_ready(host,second,cached);
  if(status!=Status::ok)std::fprintf(stderr,"retained Matrix query status=%d\n",int(status));
  require(status==Status::ok&&value(cached)==41,"retained Matrix supports cold recovery before changing subscribers");}
 received={};
 host.request_numeric_snapshot(first);
 QCoreApplication::processEvents();
 const auto before_retiring=received[1];
 auto gate=hold_subscription_worker(host);
 unsigned failures=0;
 auto reject=[&](QString error){
  require(QThread::currentThread()==QCoreApplication::instance()->thread()&&!error.isEmpty(),"subscription error delivery contract");
  ++failures;
 };
 host.request_numeric_frame_subscription(oversized_subscriptions(g.graph_id),reject);
 host.request_numeric_frame_subscription({second,second},reject);
 QCoreApplication::processEvents();
 const bool worker_was_held=!gate->expired;
 const auto retired_frames=received[1];
 received[2]=0;
 gate->release.release();
 require(worker_was_held,"submitting a changed subscription waited for the occupied worker");
 require(retired_frames==before_retiring,"a removed endpoint was delivered while the subscription was pending");
 require(wait([&]{return received[2]>0;},6000),"latest subscription did not recover its existing Matrix");
 require(received[1]==retired_frames&&failures==0,"a superseded subscription was exposed to the presentation");

 verify_rejected_subscription_recovery(host,second,received[2],failures,reject);
}
static void worker_queries_do_not_wait(){
 NumericDesktopHost host;auto g=matrix_query_graph();{Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames({sink(g)}),"worker query fixture subscription");
 const auto warning=host.network_warning();
 struct Gate {std::mutex mutex;std::condition_variable changed;bool entered=false,released=false,expired=false;};
 auto gate=std::make_shared<Gate>();
 require(QMetaObject::invokeMethod(host.local_engine(),[gate]{
  std::unique_lock lock(gate->mutex);gate->entered=true;gate->changed.notify_all();
  gate->expired=!gate->changed.wait_for(lock,std::chrono::seconds(2),[&]{return gate->released;});
 },Qt::QueuedConnection),"worker query gate queued");
 {std::unique_lock lock(gate->mutex);require(gate->changed.wait_for(lock,std::chrono::seconds(1),[&]{return gate->entered;}),"worker query gate entered");}
 QString error="previous failure";
 const bool subscribed=host.subscribe_numeric_frames({sink(g),sink(g)},&error);
 const auto actual_warning=host.network_warning();
 bool independent=false;
 {std::lock_guard lock(gate->mutex);independent=!gate->expired;gate->released=true;}gate->changed.notify_all();
 require(independent,"unchanged subscription or warning query waited for the occupied worker");
 require(subscribed && error.isEmpty() && actual_warning==warning,"cached query changed subscription or warning semantics");
}
static void asynchronous_snapshot_query(){
 worker_queries_do_not_wait();
 NumericDesktopHost host;auto g=matrix_query_graph();{Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames({sink(g)}),"async snapshot subscription");
 feed_query_matrix(host,g);settle();
 {DeliveredNumericFrame cached;require(desktop_frame_fixture::query(host,sink(g),cached)==Status::ok&&value(cached)==41,"async fixture must support owning cold Matrix query");}
 struct Gate {std::mutex mutex;std::condition_variable changed;bool entered=false,released=false;};
 auto gate=std::make_shared<Gate>();
 require(QMetaObject::invokeMethod(host.local_engine(),[gate]{std::unique_lock lock(gate->mutex);gate->entered=true;gate->changed.notify_all();gate->changed.wait_for(lock,std::chrono::seconds(2),[&]{return gate->released;});},Qt::QueuedConnection),"worker gate queued");
 {std::unique_lock lock(gate->mutex);require(gate->changed.wait_for(lock,std::chrono::seconds(1),[&]{return gate->entered;}),"worker gate entered");}
 std::size_t callbacks=0;host.set_numeric_frame_handler([&](const auto& f){if(f.frame&&value(f)==41)++callbacks;});
 for(int i=0;i<1000;++i)host.request_numeric_snapshots();
 QCoreApplication::processEvents();const bool bypassed_worker=callbacks!=0;
 {std::lock_guard lock(gate->mutex);gate->released=true;}gate->changed.notify_all();
 require(!bypassed_worker,"GUI queried local processing snapshot instead of worker");
 require(wait([&]{return callbacks>0;}),"coalesced snapshot response missing");settle();
 require(callbacks<=2,"request storm accumulated snapshot jobs");
 // Retire a requested owning snapshot before GUI delivery. Same worker result
 // cannot resurrect a removed subscription even if epoch/revision are unchanged.
 callbacks=0;host.request_numeric_snapshots();QCoreApplication::processEvents();
 require(host.subscribe_numeric_frames({}),"async snapshot unsubscribe");callbacks=0;settle();
 require(callbacks==0,"retired async snapshot delivered after unsubscribe");
}
static void slow_history_preview_preserves_taps(){
 auto g=slow_history_graph();
 PreviewHold gate;NumericEngine engine({},nullptr,{},4*1024*1024,DefaultComputeWorkers,gate.hooks());
 {Replies replies(engine);replies.accepted(apply(g));}
 require(engine.subscribe_numeric_frames({sink(g)}),"slow History GUI subscription");engine.set_numeric_preview_cadence_hz(1);
 constexpr std::uint64_t sequence=161;std::uint64_t tap_rows=0;bool bad=false,preview_overflow=false;
 engine.set_numeric_history_handler([&](const auto& row){preview_overflow|=row.compact.status==Status::exhausted;});
 const auto tap=engine.subscribe_numeric_tap({sink(g)},{},[&](const auto& row){
  bad|=row.compact.status!=Status::ok;
  if(row.event==NumericHistoryEvent::Row){++tap_rows;bad|=!row.compact.frame||row.accepted_row_ordinal!=tap_rows;}
 });require(tap!=0,"slow History tap subscription");
 gate.open=false;
 for(std::uint64_t row=1;row<=sequence;++row){
  feed(engine,2,row,row);
  require(wait([&]{return bad||tap_rows==row;}),"gated GUI History cannot delay independent tap order");
  require(!bad,"slow GUI History owners starved loss-sensitive tap arena");
 }
 require(!preview_overflow && tap_rows==sequence,"owning tap completed beyond preview capacity while GUI delivery remained gated");
 gate.open=true;engine.set_numeric_preview_cadence_hz(120);require(wait([&]{return preview_overflow;}),"slow GUI overflow lost resync marker");
 engine.unsubscribe_numeric_tap(tap);
}
static void compact_history_tap_retention_isolated_from_preview() {
 auto g=slow_history_graph();NumericEngine engine;Replies replies(engine);replies.accepted(apply(g));
 require(engine.subscribe_numeric_frames({sink(g)}),"compact History preview selected");
 std::array<DeliveredNumericHistoryRow,128> retained;
 DeliveredNumericHistoryRow tap_latest,preview_latest;
 engine.set_numeric_history_handler([&](auto row){preview_latest=std::move(row);});
 const auto tap=engine.subscribe_numeric_tap({sink(g)},{},[&](auto row){tap_latest=std::move(row);});
 require(tap!=0,"compact History tap selected");
 const auto publish_row=[&](std::uint64_t ordinal){
  feed(engine,2,ordinal,ordinal);
  require(wait([&]{return tap_latest.accepted_row_ordinal==ordinal && preview_latest.accepted_row_ordinal==ordinal;}),
      "both observers complete the current compact History ordinal");
 };
 for(std::size_t i=0;i<retained.size();++i){
  publish_row(i+1);require(bool(tap_latest.compact.frame) && tap_latest.compact.status==SessionStatus::ok,"tap owns its next distinct pool lease");
  retained[i]=std::move(tap_latest);
 }
 publish_row(129);
 require(tap_latest.event==NumericHistoryEvent::Unavailable && tap_latest.compact.status==SessionStatus::exhausted && !tap_latest.compact.frame,
     "full tap pool delivers an exact-ordinal loss marker without borrowed storage");
 require(preview_latest.compact.frame && !preview_latest.compact.frame.stamp().discontinuity,"tap pool loss leaves preview contiguous");
 require(wait([&]{return engine.snapshot().diagnostics.value("queues").toObject().value("transport_row_drops").toString().toULongLong()==1;}),
     "tap pool loss is counted even when its marker fits the queue");
 retained.front()={};publish_row(130);
 require(tap_latest.compact.frame && tap_latest.compact.frame.stamp().discontinuity && preview_latest.compact.frame &&
     !preview_latest.compact.frame.stamp().discontinuity,"tap-only recovery gap cannot escape into preview");
 engine.unsubscribe_numeric_tap(tap);engine.set_numeric_history_handler({});
}
static std::pair<domain::NumericProcessingGraph,std::vector<EndpointIdentity>> fanout_graph(int count=24){auto g=graph();g.nodes.resize(1);g.edges.clear();std::vector<EndpointIdentity> selected;
 for(int i=0;i<count;++i){auto output=graph().nodes[1];output.id=100+i;g.nodes.push_back(output);g.edges.push_back({0,output.id,0,0});selected.push_back({g.graph_id,output.id,pipeline::PortDirection::Input,0});}
 return {std::move(g),std::move(selected)};
}
static void wide_host_preview_fairness(){
 auto [g,selected]=fanout_graph(65);NumericDesktopHost host;{Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames(selected),"wide host subscription");host.set_numeric_preview_cadence_hz(240);
 FrameProbe peer(*host.local_engine(),{g.graph_id,0,pipeline::PortDirection::Output,0});
 struct Seen {unsigned count=0;std::uint64_t first=0,last=0;};std::array<Seen,65> seen{};bool invalid=false;
 host.set_numeric_frame_handler([&](const DeliveredNumericFrame& frame){
  if(!frame.context || frame.context->endpoint.node<100 || frame.context->endpoint.node>=165)return;
  if(frame.status!=Status::ok || !frame.frame || !pipeline::frame_view(frame.frame).stamp.available){invalid=true;return;}
  auto& lane=seen[std::size_t(frame.context->endpoint.node-100)];std::uint64_t exact=0;
  if(load_element(std::get<NumericView>(pipeline::frame_view(frame.frame).payload),{0,0,0},exact)!=Status::ok || exact!=pipeline::frame_view(frame.frame).stamp.source_sequence || (lane.count && exact<=lane.last)){invalid=true;return;}
  if(!lane.count)lane.first=exact;lane.last=exact;++lane.count;
 });
 auto complete=[&]{return std::all_of(seen.begin(),seen.end(),[](const auto& lane){return lane.count>=5 && lane.last>lane.first;});};
 QElapsedTimer deadline;deadline.start();std::uint64_t sequence=0;
 while(!complete() && !invalid && deadline.elapsed()<5000){
  ++sequence;feed(host,1,sequence,sequence,0,nullptr,false);
  // GUI intentionally paused. The independent loss-sensitive peer must keep
  // advancing while the worker fills the same fixed 32 GUI owning slots.
  QElapsedTimer peerDeadline;peerDeadline.start();while(!peer.equals(sequence) && peerDeadline.elapsed()<500)QThread::msleep(1);
  require(peer.equals(sequence),"paused wide GUI owners starved independent peer");
  QCoreApplication::processEvents();
 }
 if(invalid || !complete()){std::fprintf(stderr,"wide host rounds=%llu invalid=%d",(unsigned long long)sequence,int(invalid));for(std::size_t i=0;i<seen.size();++i)std::fprintf(stderr," %zu:%u/%llu..%llu",i,seen[i].count,(unsigned long long)seen[i].first,(unsigned long long)seen[i].last);std::fprintf(stderr,"\n");}
 require(!invalid && complete(),"65 producing endpoints did not each deliver five progressing GUI frames");
 require(peer.count()>=sequence,"wide GUI preview lost peer frames");host.set_numeric_frame_handler({});
 std::fprintf(stderr,"65-endpoint host fairness: five progressing frames each, rounds=%llu, paused GUI peer preserved\n",(unsigned long long)sequence);
}
static void local_delivery_saturation(){PreviewHold gate;NumericEngine engine({},nullptr,{},4*1024*1024,DefaultComputeWorkers,gate.hooks());
 auto [g,selected]=fanout_graph();{Replies replies(engine);replies.accepted(apply(g));}require(engine.subscribe_numeric_frames(selected),"core saturation selected ports");
 std::map<domain::NodeId,std::uint64_t> latest;std::set<domain::NodeId> gaps;engine.set_numeric_frame_handler([&](const auto& f){if(f.context&&f.frame&&pipeline::frame_view(f.frame).stamp.available){latest[f.context->endpoint.node]=value(f);if(f.frame.stamp().source_sequence>1 && f.frame.stamp().discontinuity)gaps.insert(f.context->endpoint.node);}});
 feed(engine,1,1,1);require(wait([&]{return latest.size()==24;}),"establish the producer boundary before testing coalescing");
 gate.open=false;
 for(std::uint64_t i=2;i<=200;++i)feed(engine,1,i,i);
 await_terminal(engine,200);gate.open=true;engine.set_numeric_preview_cadence_hz(60);
 require(wait([&]{return latest.size()==24&&std::all_of(latest.begin(),latest.end(),[](const auto& item){return item.second==200;});}),"core ordinary backlog exhausted delivery arena or lost latest ports");
 require(gaps.empty(),"GUI preview coalescing mutated signal discontinuity");
}
static void evicted_endpoint_gap(){NumericEngine engine;auto [g,selected]=fanout_graph(0);selected.push_back({g.graph_id,0,pipeline::PortDirection::Output,0});
 for(int i=0;i<43;++i){domain::ConfiguredProcessingNode splitter;splitter.id=100+i;splitter.kind="Splitter";splitter.parameters=domain::RouteProcessingParameters{3,0,true};splitter.inputs=graph().nodes[1].inputs;for(int j=0;j<3;++j){auto output=graph().nodes[0].outputs.front();output.id=j;splitter.outputs.push_back(output);selected.push_back({g.graph_id,splitter.id,pipeline::PortDirection::Output,domain::PortId(j)});}g.nodes.push_back(splitter);g.edges.push_back({0,splitter.id,0,0});}
 {Replies replies(engine);replies.accepted(apply(g));}require(engine.subscribe_numeric_frames(selected),"eviction selected ports");
 bool delivered=false,gap=false;engine.set_numeric_frame_handler([&](const auto& f){if(f.context&&f.context->endpoint==selected.front()&&f.frame){delivered=value(f)==2;gap=pipeline::frame_view(f.frame).stamp.discontinuity;}});
 feed(engine,1,1,1);require(engine.subscribe_numeric_frames({selected.front()}),"eviction selected endpoint");feed(engine,1,2,2);
 require(wait([&]{return delivered;}),"evicted endpoint fresh delivery");require(!gap,"GUI preview eviction mutated signal discontinuity");
}
static void resume_ingress(std::uint64_t sequence,std::uint64_t& lastSequence,auto& values,std::uint64_t producerEpoch,std::uint64_t generation,bool discontinuity,NumericDesktopHost& producer,const NumericContract& c,const PlaneLayout& plane,const auto& frequencyBytes,bool remote) {
 values.fill(float(sequence));FrameStamp stamp;stamp.producer_epoch=producerEpoch;stamp.generation=generation;
 stamp.discontinuity=discontinuity;stamp.sequence=stamp.source_sequence=sequence;stamp.timestamp_ticks=sequence;
 const DataFrameView frame{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{50,1},{},CoordinateView{{std::span<const std::byte>(frequencyBytes),{}}}}};
 auto status=Status::would_block;
 require(wait([&]{status=desktop_frame_fixture::feed(producer,1,frame);return status!=Status::would_block;},3000,nullptr,false),"resume ingress retries its exact frame while GUI is paused");
 if(status!=Status::ok)std::fprintf(stderr,"resume ingress remote=%d sequence=%llu producer=%llu generation=%llu discontinuity=%d status=%d\n",int(remote),(unsigned long long)sequence,(unsigned long long)producerEpoch,(unsigned long long)generation,int(discontinuity),int(status));
 require(status==Status::ok,"resume ingress");lastSequence=sequence;
}

static void resume_warm_history(NumericEngine& producer,const EndpointIdentity& selected,const auto& process,std::uint64_t& row,
 DeliveredNumericFrame& full,std::uint64_t& fullOrdinal,std::uint64_t& fullFilled,bool remote) {
 const auto published=std::make_shared<std::atomic_uint64_t>(0);
 const auto tap=producer.subscribe_numeric_tap({selected},{},[published](const auto& value){
  if(value.event==NumericHistoryEvent::Row)published->store(value.accepted_row_ordinal);
 });
 require(tap!=0,"observe committed producer History while GUI events are paused");
 struct Unsubscribe {NumericEngine& producer;std::uint64_t tap;~Unsubscribe(){producer.unsubscribe_numeric_tap(tap);}} unsubscribe{producer,tap};
 process(1);require(wait([&]{return row==1||fullOrdinal==1;}),"resume initial delivery");full={};fullOrdinal=row=0;
 for(std::uint64_t i=2;i<=80;++i)process(i);
 require(wait([&]{return published->load()==80;},3000,nullptr,false),"all eighty History rows publish while GUI delivery is paused");
 require(wait([&]{return bool(full.frame)&&fullOrdinal==80;}),"GUI History overflow did not restore authoritative full snapshot");auto view=std::get<NumericView>(pipeline::frame_view(full.frame).payload);float first=0,last=0;const auto firstStatus=load_element(view,{0,0,0},first),lastStatus=load_element(view,{0,63,0},last);
 if(fullOrdinal!=80||view.actual[0]!=64||first!=17||last!=80)std::fprintf(stderr,"remote=%d full ordinal=%llu rows=%llu first=%f last=%f\n",int(remote),(unsigned long long)fullOrdinal,(unsigned long long)view.actual[0],first,last);
 require(fullOrdinal==80&&fullFilled==64&&view.actual[0]==64&&firstStatus==Status::ok&&first==17&&lastStatus==Status::ok&&last==80,"resume lost History ring rows");require(pipeline::frame_view(full.frame).stamp.producer_epoch==701,"resume changed producer");
 process(81);require(wait([&]{return row==81;}),"compact History did not continue after resync");
}

static void resume_capacity_changes(auto& g,const NumericContract& hc,NumericDesktopHost& producer,NumericDesktopHost& host,const EndpointIdentity& selected,DeliveredNumericFrame& full,std::uint64_t& fullOrdinal,std::uint64_t& fullFilled) {
 // A full 64-row buffer expanded at ordinal81 has64 real rows, not81.
 // Exercise the actual local/remote cold bridge, including wire metadata.
 auto resize=[&](std::uint64_t capacity){
  auto resized=hc;resized.shape.extents[0].maximum=capacity;
  domain::OwnedProcessingContract contract;require(domain::own_processing_contract(resized,sdk_frame_limits(),16384,contract)==Status::ok,"resize bridge contract");
  g.nodes[1].outputs[0].contract=contract;g.nodes[1].parameters=domain::HistoryProcessingParameters{capacity};g.nodes[2].inputs[0].contract=contract;
  {Replies replies(producer);replies.accepted(apply(g));}
  require(wait([&]{return host.snapshot().graph_revision==producer.snapshot().graph_revision;}),"resize remote revision");
  // Selecting an unchanged set intentionally does not request another query.
  // Rebind explicitly so the oracle observes a new cold snapshot after Apply.
  require(host.subscribe_numeric_frames({}),"resize cold unsubscribe");
  full={};fullOrdinal=fullFilled=0;require(host.subscribe_numeric_frames({selected}),"resize cold subscription");
  require(wait([&]{return full.frame && fullOrdinal==81;}),"resize full snapshot absent");
 };
 resize(96);auto view=std::get<NumericView>(pipeline::frame_view(full.frame).payload);
 require(view.actual[0]==96 && fullFilled==64,"expanded snapshot fabricated occupancy from capacity or ordinal");
 float padding=1,retainedFirst=0,retainedLast=0;
 require(load_element(view,{0,0,0},padding)==Status::ok && padding==0 &&
         load_element(view,{0,32,0},retainedFirst)==Status::ok && retainedFirst==18 &&
         load_element(view,{0,95,0},retainedLast)==Status::ok && retainedLast==81,"resize snapshot lost fresh suffix or zero padding");
 resize(64);require(fullFilled==64,"shrink snapshot occupancy");
}

struct SelectedPortFrames {
 std::map<domain::NodeId,DeliveredNumericFrame> latest;
 void receive(const DeliveredNumericFrame& frame){
  if(frame.context&&frame.frame&&frame.frame.stamp().available)latest[frame.context->endpoint.node]=frame;
 }
 std::size_t count(std::uint64_t expected) const {
  return std::count_if(latest.begin(),latest.end(),[&](const auto& entry){return value(entry.second)==expected;});
 }
 std::size_t count_sequence(std::uint64_t sequence) const {
  return std::count_if(latest.begin(),latest.end(),[&](const auto& entry){return entry.second.frame.stamp().source_sequence==sequence;});
 }
 bool contiguous() const {
  return std::none_of(latest.begin(),latest.end(),[](const auto& entry){return entry.second.frame.stamp().discontinuity;});
 }
};
static void all_selected_local_ports(){
 SelectedPortFrames frames;NumericDesktopHost host;auto [g,selected]=fanout_graph();
 {Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames(selected),"all selected local ports subscription");
 host.set_numeric_frame_handler([&](const DeliveredNumericFrame& f){frames.receive(f);});
 for(std::uint64_t i=1;i<=20;++i)feed(*host.local_engine(),1,i,i);
 require(wait([&]{return frames.count(20)==selected.size();}),"local preview lost newest selected ports");
 feed(*host.local_engine(),1,21,21);
 require(wait([&]{return frames.count(21)==selected.size();}),"local renderer owners exhausted receiver arena");
}
struct SelectedRemotePeers {
 SelectedPortFrames host,wire,offered;
 bool received(std::uint64_t sequence,std::size_t endpoints) const {
  return host.count_sequence(sequence)==endpoints&&wire.count_sequence(sequence)==endpoints;
 }
};
static void settle_remote_data_bindings(NumericEngine& sender,QTimer& timer,const SelectedRemotePeers& frames,
 std::size_t endpoints,std::uint64_t& sequence){
 std::size_t polls=0,publication_poll=0;bool published=false;
 QObject poll_observer;
 QObject::connect(&timer,&QTimer::timeout,&poll_observer,[&]{++polls;});
 feed(sender,1,++sequence,0);
 // Let each upstream fanout finish and the server service it before probing
 // again while DATA ACKs are pending. Keep warmup out of the FIFO pressure.
 const auto bound=wait([&]{
  if(frames.host.count(0)==endpoints&&frames.wire.count(0)==endpoints)return true;
  if(!published&&frames.offered.count_sequence(sequence)==endpoints){published=true;publication_poll=polls;}
  if(published&&polls!=publication_poll){published=false;feed(sender,1,++sequence,0);}
  return false;
 });
 require(bound,"remote selected ports baseline delivery");
 require(wait([&]{return frames.offered.count_sequence(sequence)==endpoints;}),"last warmup source fanout reached the transport");
 const auto final_poll=polls;
 require(wait([&]{return polls!=final_poll;}),"actual server serviced the last warmup fanout");
 feed(sender,1,++sequence,0);
 const auto ready=wait([&]{return frames.received(sequence,endpoints);});
 if(!ready)std::fprintf(stderr,"final baseline sequence=%llu sender=%zu host=%zu wire=%zu polls=%zu\n",
  (unsigned long long)sequence,frames.offered.count_sequence(sequence),frames.host.count_sequence(sequence),frames.wire.count_sequence(sequence),polls);
 require(ready,"final baseline row drained from both bound peers");
}
static void require_selected_recovery(const SelectedPortFrames& prefix,const SelectedPortFrames& recovered,
 std::uint64_t sequence){
 for(const auto& [node,old]:prefix.latest){
  const auto before=value(old);
  const auto after=recovered.latest.at(node).frame.stamp();
  require((before==1||before==2)&&!old.frame.stamp().discontinuity,"retained FIFO prefix changed or carried a premature gap");
  require(after.source_sequence==sequence&&after.discontinuity==(before==1),"FIFO recovery gap did not match exact overflowed endpoint");
 }
}
struct WireFifoReceipt {
 std::vector<std::pair<EndpointIdentity,std::uint64_t>> events;
 void record(const DeliveredNumericFrame& frame){
  if(!frame.context||!frame.frame||!frame.frame.stamp().available)return;
  const auto number=value(frame);
  if(number==1||number==2)events.emplace_back(frame.context->endpoint,frame.frame.stamp().source_sequence);
 }
};
static void stage_selected_wire_burst(NumericEngine& sender,QTimer& timer,const SelectedPortFrames& offered,
 std::size_t endpoints,std::uint64_t& sequence){
 timer.stop();
 for(std::uint64_t i=1;i<=2;++i){
  feed(sender,1,++sequence,i);
  require(wait([&]{return offered.count(i)==endpoints;}),"each accepted fanout reaches the sender tap while wire transmission is held");
  require(offered.contiguous(),"test pressure must overflow the wire FIFO after the upstream sender tap");
 }
}
static void verify_selected_wire_recovery(NumericEngine& sender,const SelectedRemotePeers& frames,
 const WireFifoReceipt& wire_prefix,std::size_t endpoints,std::size_t fifo_capacity,std::uint64_t& sequence){
 const auto pinned_prefix=frames.host;const auto wire_pinned_prefix=frames.wire;
 feed(sender,1,++sequence,21);
 require(wait([&]{return frames.host.count(21)==endpoints&&frames.wire.count(21)==endpoints;}),"renderer owners exhausted receiver arena");
 require_selected_recovery(pinned_prefix,frames.host,sequence);
 require_selected_recovery(wire_pinned_prefix,frames.wire,sequence);
 feed(sender,1,++sequence,22);
 require(wait([&]{return frames.host.count(22)==endpoints;})&&frames.host.contiguous(),"wire recovery gap repeated after it was delivered");
 require(wait([&]{return frames.wire.count(22)==endpoints;})&&frames.wire.contiguous()&&
  wire_prefix.events.size()==fifo_capacity,"unexpected extra prefix delivery or repeated wire recovery gap");
}
static void all_selected_remote_ports(){
 constexpr std::size_t ordinary_fifo_capacity=32;
 SelectedRemotePeers frames;WireFifoReceipt wire_prefix,sender_order;
 auto [g,selected]=fanout_graph();NumericEngine sender;
 {Replies replies(sender);replies.accepted(apply(g));}
 NumericControlServer server(sender);require(server.listen(QHostAddress::LocalHost,0),"selected ports actual server");
 NumericDesktopHost receiver(AudioSourceFactory{},"127.0.0.1",server.port());receiver.connect_remote();
 require(receiver.subscribe_numeric_frames(selected),"all selected remote ports subscription");
 receiver.set_numeric_frame_handler([&](const auto& frame){frames.host.receive(frame);});
 // Both peers have the same actual wire selection. The direct peer records its
 // full wire FIFO before host preview coalescing can replace an endpoint's row.
 NumericRemoteEndpoint wire_peer("127.0.0.1",server.port());wire_peer.connect_remote();
 require(wire_peer.subscribe_numeric_frames(selected),"direct receipt peer selected ports");
 wire_peer.set_numeric_frame_handler([&](const auto& frame){frames.wire.receive(frame);wire_prefix.record(frame);});
 const auto revision=sender.snapshot().graph_revision;
 require(wait([&]{return receiver.snapshot().graph_revision==revision&&wire_peer.snapshot().graph_revision==revision;}),"selected ports remote connected");
 const auto tap=sender.subscribe_numeric_tap(selected,[&](const auto& frame){frames.offered.receive(frame);sender_order.record(frame);},{});
 require(tap!=0,"sender delivery tap witnesses every publication before wire loss");
 auto* timer=server.findChild<QTimer*>(QString{},Qt::FindDirectChildrenOnly);
 require(timer&&timer->isActive(),"actual server transmit timer");
 std::uint64_t sequence=0;settle_remote_data_bindings(sender,*timer,frames,selected.size(),sequence);
 stage_selected_wire_burst(sender,*timer,frames.offered,selected.size(),sequence);
 require(frames.host.count(0)==selected.size(),"held wire transmitted before the FIFO filled");
 require(wire_prefix.events.empty()&&sender_order.events.size()==2*selected.size(),"both complete source batches reached the paused wire");
 timer->start();
 const auto second_admitted=ordinary_fifo_capacity-selected.size();
 const auto prefix_ready=wait([&]{return frames.host.count(1)==selected.size()-second_admitted&&frames.host.count(2)==second_admitted;});
 if(!prefix_ready)std::fprintf(stderr,"wire FIFO first=%zu second=%zu expected capacity=%zu\n",
  frames.host.count(1),frames.host.count(2),ordinary_fifo_capacity);
 require(prefix_ready,"wire FIFO did not preserve the exact bounded prefix");
 require(wait([&]{return wire_prefix.events.size()>=ordinary_fifo_capacity;})&&
  std::ranges::equal(wire_prefix.events,std::span(sender_order.events).first(ordinary_fifo_capacity)),"wire must deliver all 24 first frames and exactly the next eight in sender order");
 verify_selected_wire_recovery(sender,frames,wire_prefix,selected.size(),ordinary_fifo_capacity,sequence);
 sender.unsubscribe_numeric_tap(tap);
}
static void all_selected_cold_matrices(){
 auto g=matrix_query_graph();auto sink_node=g.nodes[1];g.nodes.resize(1);g.edges.clear();std::vector<EndpointIdentity> selected;
 for(int i=0;i<24;++i){sink_node.id=100+i;g.nodes.push_back(sink_node);g.edges.push_back({0,sink_node.id,0,0});selected.push_back({g.graph_id,sink_node.id,pipeline::PortDirection::Input,0});}
 NumericDesktopHost host;{Replies replies(host);replies.accepted(apply(g));}
 require(host.subscribe_numeric_frames(selected),"cold Matrix fanout subscription");feed_query_matrix(host,g);settle();
 for(const auto& endpoint:selected){DeliveredNumericFrame cached;require(desktop_frame_fixture::query(host,endpoint,cached)==Status::ok&&value(cached)==41,"cold Matrix fanout query precondition");}
 std::set<domain::NodeId> restored;host.set_numeric_frame_handler([&](const auto& f){if(f.context&&f.frame&&value(f)==41)restored.insert(f.context->endpoint.node);});
 host.request_numeric_snapshots();require(wait([&]{return restored.size()==24;}),"bounded cold query batches evicted selected Matrix endpoints");
}
static void history_resume(bool remote){NumericDesktopHost producer;
 const auto capabilities=producer.local_engine()->capabilities();require(capabilities.numeric.has_value(),"resume numeric profile");
 auto g=resume_graph(capabilities.numeric->runtime.admission);
 const auto inputOwner=g.nodes[1].inputs[0].contract;const auto historyOwner=g.nodes[1].outputs[0].contract;
 auto c=std::get<NumericContract>(inputOwner.view());auto hc=std::get<NumericContract>(historyOwner.view());
 {Replies replies(producer);replies.accepted(apply(g));}std::unique_ptr<NumericDesktopHost> receiver;
 if(remote){require(producer.listen(QHostAddress::LocalHost,0),"resume actual server");receiver=std::make_unique<NumericDesktopHost>(AudioSourceFactory{},"127.0.0.1",producer.server_port());receiver->connect_remote();require(wait([&]{return receiver->snapshot().graph_revision==producer.snapshot().graph_revision;}),"resume remote connected");}
 auto& host=remote?*receiver:producer;const EndpointIdentity selected{"main",8,pipeline::PortDirection::Input,0};require(host.subscribe_numeric_frames({selected}),"resume subscription");
 DeliveredNumericFrame full;signal_contracts::FrameStamp compactStamp;std::uint64_t row=0,fullOrdinal=0,fullFilled=0;host.set_numeric_history_snapshot_handler([&](auto f,std::uint64_t ordinal,std::uint64_t filled_count){if(f.context&&f.context->endpoint==selected){full=std::move(f);fullOrdinal=ordinal;fullFilled=filled_count;}});host.set_numeric_history_handler([&](auto r){if(r.compact.context&&r.compact.context->endpoint==selected){row=r.accepted_row_ordinal;compactStamp=pipeline::frame_view(r.compact.frame).stamp;compactStamp.stream_id={};}});
 std::uint64_t producerEpoch=701,generation=9;bool discontinuity=false;
 std::uint64_t lastSequence=0;
 std::array<std::byte,50*8> frequencyBytes{};
 for(std::size_t band=0;band<50;++band){const auto bits=std::bit_cast<std::uint64_t>(double(band+1)*100.);for(std::size_t byte=0;byte<8;++byte)frequencyBytes[band*8+byte]=std::byte((bits>>(byte*8))&255);}
 std::array<float,50> values{};PlaneLayout plane{0,{4,0}};auto process=[&](std::uint64_t sequence){resume_ingress(sequence,lastSequence,values,producerEpoch,generation,discontinuity,producer,c,plane,frequencyBytes,remote);};
 resume_warm_history(*producer.local_engine(),selected,process,row,full,fullOrdinal,fullFilled,remote);
 resume_capacity_changes(g,hc,producer,host,selected,full,fullOrdinal,fullFilled);
 resume_provider_boundaries(host,full,fullOrdinal,fullFilled,row,compactStamp,generation,producerEpoch,discontinuity,lastSequence,process);


}
static void active_remote_rebind(){NumericDesktopHost producer;auto g=graph();g.nodes.clear();g.edges.clear();std::vector<EndpointIdentity> selected;
 for(int i=0;i<60;++i){auto pair=graph();pair.nodes[0].id=i;pair.nodes[1].id=100+i;g.nodes.push_back(pair.nodes[0]);g.nodes.push_back(pair.nodes[1]);g.edges.push_back({domain::NodeId(i),domain::NodeId(100+i),0,0});selected.push_back({g.graph_id,domain::NodeId(100+i),pipeline::PortDirection::Input,0});}
 {Replies replies(producer);replies.accepted(apply(g));}require(producer.listen(QHostAddress::LocalHost,0),"active rebind server");NumericDesktopHost receiver({},"127.0.0.1",producer.server_port());require(receiver.subscribe_numeric_frames(selected),"active initial60 subscription");receiver.connect_remote();require(wait([&]{return receiver.snapshot().graph_revision==producer.snapshot().graph_revision;}),"active rebind connected");
 std::map<domain::NodeId,DeliveredNumericFrame> retained;receiver.set_numeric_frame_handler([&](const auto& f){if(f.context&&f.frame&&pipeline::frame_view(f.frame).stamp.available)retained[f.context->endpoint.node]=f;});
 std::array<std::uint64_t,60> source_sequences{};
 auto deliver=[&](std::uint64_t expected){
  QElapsedTimer round;round.start();
  for(int i=0;i<60;++i){
   const auto remaining=10000-round.elapsed();
   require(remaining>0,"active rebind 60-port round timed out");
   const auto received=wait([&]{
    feed(producer,1,++source_sequences[i],expected,i);
    const auto found=retained.find(100+i);
    return found!=retained.end()&&value(found->second)==expected;
   },int(std::min<qint64>(remaining,3000)));
   if(!received)std::fprintf(stderr,"active rebind output=%d expected=%llu\n",100+i,static_cast<unsigned long long>(expected));
   require(received,"active rebind selected port delivery");
  }
 };
 deliver(20);require(retained.size()==60,"active rebind60 renderer owners");require(receiver.subscribe_numeric_frames(selected),"same60 active arena admission refused");deliver(21);for(const auto& [node,f]:retained)require(value(f)==21,"same60 rebind lost retained renderer or latest delivery");
}

static void preview_mailbox_wrap() {
 pipeline::NumericDeliveryMailbox<int,4> mailbox;
 require(mailbox.push(1) && mailbox.push(2) && mailbox.push(3),"fill preview mailbox prefix");
 require(mailbox.pop()==1 && mailbox.pop()==2,"advance physical mailbox head");
 require(mailbox.push(4) && mailbox.push(5) && mailbox.push(6),"wrap full preview mailbox");
 require(mailbox.erase_if([](int value){return value%2==0;})==2,"erase across wrap without dropping retained owners");
 require(mailbox.size()==2 && mailbox[0]==3 && mailbox[1]==5,"coalescing preserves logical order");
 require(mailbox.push(7) && mailbox.push(8) && !mailbox.push(9) && mailbox.dropped()==1,"compaction preserves bounded credit");
 require(mailbox.pop()==3 && mailbox.pop()==5 && mailbox.pop()==7 && mailbox.pop()==8 && !mailbox.pop(),"FIFO remains intact after wrapped compaction");
}
static void async_delivery() {
 preview_mailbox_wrap();
 apply_does_not_block_owner();
 live_replies();
 rebound_reply_handler_ignores_obsolete_request();
 snapshot_before_new_revision_data();
 rejected_apply_preserves_preview();
 reentrant("apply");
 reentrant("subscribe");
 lifetime();
 newest_and_rebind();
}

static void async_snapshots() {
 asynchronous_snapshot_query();
 selective_snapshot_query();
 ordinary_matrix_query(false,Semantic::Numeric);
 ordinary_matrix_query(false,Semantic::History);
 all_selected_cold_matrices();
}

static void preview_cadence() {
 event_preview_pending_and_reentrancy();
 cadence_fixture::preview_cadence();
}

static void check_native_preflight_bounds(const domain::NumericProcessingGraph& draft,std::size_t metadata_bytes) {
 const domain::ProcessingAdmissionLimits admission{32,1,16,16,256,65536,sdk_frame_limits()};
 domain::NumericProcessingGraph result;
 {
  PreflightAllocationProbe alloc;
  require(resolve_native_capture_graph(draft,result,admission),"native preflight consumes only executable links");
  require(alloc.maximum<metadata_bytes,"native preflight allocated durable-only links");
 }
 require(result.configuration_bindings.empty(),"native execution candidate carries durable-only links");
 auto over_budget=draft;
 over_budget.configuration_bindings.back().to=over_budget.nodes[1].id;
 result.graph_id="prior";
 QString error;
 PreflightAllocationProbe alloc;
 require(!resolve_native_capture_graph(over_budget,result,admission,{},&error)&&!error.isEmpty(),
         "native preflight exceeds combined execution edge budget");
 require(result.graph_id=="prior"&&alloc.maximum<metadata_bytes,"native preflight changed output or copied a rejected graph");
}
static void desktop_prepare_ignores_durable_metadata() {
 auto draft=graph("native-admission-projection");
 const auto input=draft.nodes[1].inputs[0].contract;
 domain::ConfiguredProcessingNode view;view.id=9;view.kind="ScalarView";
 view.inputs={{0,domain::PortDirection::Input,input}};
 draft.nodes.push_back(std::move(view));
 const domain::ConfigurationBinding legacy{0,9,domain::ConfigurationRole::FrequencyGrid,domain::ConfigurationRole::FrequencyGrid};
 constexpr std::size_t count=262144;
 constexpr auto metadata_bytes=count*sizeof(legacy);
 draft.configuration_bindings.assign(count,legacy);
 check_native_preflight_bounds(draft,metadata_bytes);
 auto owned=std::make_shared<const domain::NumericProcessingGraph>(std::move(draft));
 EngineCommand request;request.kind=EngineCommand::ValidateGraph;request.processing.definition=CoreGraphAccess::snapshot(owned);
 NumericEngine engine;Replies replies(engine);
 PreflightAllocationProbe alloc;
 const auto reply=replies.submit(std::move(request));
 require(reply.accepted&&alloc.maximum<metadata_bytes,"desktop Validate copied durable-only links before native preparation");
 require(owned->configuration_bindings.size()==count&&owned->configuration_bindings.back()==legacy,"desktop Validate changed durable metadata");
}
static void delivery_resources() {
 desktop_prepare_ignores_durable_metadata();
 capacity();
 local_delivery_saturation();
 all_selected_local_ports();
}

static void local_history() {
 slow_history_preview_preserves_taps();
 compact_history_tap_retention_isolated_from_preview();
 selective_history_overflow_recovery();
 owning_history_ingress();
 history_resume(false);
}

static void remote_data_clear_keeps_control() {
 NumericEngine producer;
 const auto g=graph();const auto selected=sink(g);
 {Replies replies(producer);replies.accepted(apply(g));}
 NumericControlServer server(producer);
 require(server.listen(QHostAddress::LocalHost,0),"DATA selection clear server");
 NumericDesktopHost released({},"127.0.0.1",server.port());
 NumericRemoteEndpoint other("127.0.0.1",server.port());
 std::uint64_t released_value=0,other_value=0;
 released.set_numeric_frame_handler([&](const auto& f){if(f.frame)released_value=value(f);});
 other.set_numeric_frame_handler([&](const auto& f){if(f.frame)other_value=value(f);});
 const auto binding_count=[&]{return server.diagnostics().value("data_bindings").toInt();};
 const auto sessions=[&]{return server.diagnostics().value("sessions_created").toString();};
 require(other.subscribe_numeric_frames({selected}),"independent peer selects one DATA endpoint");
 other.connect_remote();
 require(wait([&]{return binding_count()==1;}),"independent peer's initial DATA binding is active");
 released.request_numeric_frame_subscription({});
 released.connect_remote();
 // Snapshot completes after selection admission and all requested DATA ACKs.
 {Replies replies(released);replies.accepted(command(EngineCommand::Snapshot));}
 require(binding_count()==1,"initial explicit empty Host request leaves only the independent DATA binding");
 feed(producer,1,1,13);
 require(wait([&]{return other_value==13;}) && released_value==0,"initial empty Host still permits the other TCP peer to receive DATA");
 require(released.subscribe_numeric_frames({selected}),"initially empty Host can subscribe in the same session");
 require(wait([&]{return binding_count()==2;}),"both DATA routes reach the actual server");
 const auto original_sessions=sessions();
 feed(producer,1,2,17);
 require(wait([&]{return released_value==17 && other_value==17;}),"both peers receive DATA before release");
 require(released.subscribe_numeric_frames({}),"explicit empty selection admitted locally");
 require(wait([&]{return binding_count()==1;}),"server removes only the requesting peer's DATA demand");
 {Replies replies(released);replies.accepted(command(EngineCommand::Snapshot));}
 feed(producer,1,3,23);
 require(wait([&]{return other_value==23;}) && released_value==17,"CONTROL and independent peer survive DATA clear");
 require(released.subscribe_numeric_frames({selected}),"release can be reversed on the same connection");
 require(wait([&]{return binding_count()==2;}),"server restores exactly one DATA binding");
 feed(producer,1,4,29);
 require(wait([&]{return released_value==29 && other_value==29;}) && sessions()==original_sessions,
     "both clients receive the fresh frame without a new CONTROL session");
 released.set_numeric_frame_handler({});other.set_numeric_frame_handler({});
}
static void remote_delivery() {
 all_selected_remote_ports();
 active_remote_rebind();
 remote_data_clear_keeps_control();
}

static void remote_history() {
 ordinary_matrix_query(true,Semantic::Numeric);
 ordinary_matrix_query(true,Semantic::History);
 history_resume(true);
 number_accumulator_vector_history_snapshot(true);
}

int main(int argc,char** argv) {
 std::setvbuf(stderr,nullptr,_IONBF,0);
 QCoreApplication app(argc,argv);
 if(argc!=2){
  std::fputs("Select one host scenario: --async-delivery, --async-snapshot, --async-subscription, --preview-cadence, "
             "--wide-preview, --delivery-resources, --eviction-gap, --vector-history, "
             "--local-history, --remote-delivery, --remote-history\n",stderr);
  return 2;
 }
 const std::string_view scenario=argv[1];
 try {
  if(scenario=="--async-delivery")async_delivery();
  else if(scenario=="--async-snapshot")async_snapshots();
  else if(scenario=="--async-subscription")async_subscription();
  else if(scenario=="--preview-cadence")preview_cadence();
  else if(scenario=="--wide-preview")wide_host_preview_fairness();
  else if(scenario=="--delivery-resources")delivery_resources();
  else if(scenario=="--eviction-gap")evicted_endpoint_gap();
  else if(scenario=="--vector-history")number_accumulator_vector_history_snapshot(false);
  else if(scenario=="--local-history")local_history();
  else if(scenario=="--remote-delivery")remote_delivery();
  else if(scenario=="--remote-history")remote_history();
  else throw std::invalid_argument("unknown host scenario");
  return 0;
 }catch(const std::exception& error){
  std::fprintf(stderr,"%s: %s\n",argv[1],error.what());
  return 1;
 }
}
