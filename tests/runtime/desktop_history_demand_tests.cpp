#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include <algorithm>
#include <cmath>
#include <domain/numeric/contracts.h>
#include "../support/numeric_transport_fixture.h"
#include <core_app/numeric_default_graph.h>
#include <desktop/numeric_frame_budget.h>
#include <dataflow_runtime/runtime.h>
#include <bit>
#include <array>
#include <QEvent>
#include <QEventLoop>
#include <QTimer>
#include <cstdlib>
#include <new>
#include <cstdio>
using namespace transport_fixture;
static thread_local bool measuring=false;
static thread_local std::size_t allocations=0,allocation_bytes=0;
void* operator new(std::size_t size){if(measuring){++allocations;allocation_bytes+=size;}if(auto*p=std::malloc(size?size:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t size){return ::operator new(size);}
void operator delete(void*p)noexcept{std::free(p);}void operator delete[](void*p)noexcept{std::free(p);}
void operator delete(void*p,std::size_t)noexcept{std::free(p);}void operator delete[](void*p,std::size_t)noexcept{std::free(p);}
static void frequency_coordinates(std::size_t columns,std::vector<std::byte>& frequencyBytes) {
 for(std::size_t band=0;band<columns;++band){const auto bits=std::bit_cast<std::uint64_t>(double(band+1)*100.);for(std::size_t byte=0;byte<8;++byte)frequencyBytes[band*8+byte]=std::byte((bits>>(byte*8))&255);}
}

static auto demand_graph(std::uint64_t capacity,std::size_t columns) {
 auto defaults=numeric_default_graph();auto history=*std::find_if(defaults.nodes.begin(),defaults.nodes.end(),[](const auto& n){return n.id==7;}),sink=*std::find_if(defaults.nodes.begin(),defaults.nodes.end(),[](const auto& n){return n.id==8;});
 auto c=std::get<NumericContract>(history.inputs[0].contract.view());c.shape.extents[0]={columns,columns};
 auto hc=std::get<NumericContract>(history.outputs[0].contract.view());hc.shape.extents[0].maximum=capacity;hc.shape.extents[1]={columns,columns};
 constexpr FrameLimits geometryLimits{8,131072,524288,16384,256,8192};
 domain::OwnedProcessingContract owner;require(domain::own_processing_contract(hc,geometryLimits,16384,owner)==Status::ok,"own History geometry");
 require(domain::own_processing_contract(c,geometryLimits,16384,history.inputs[0].contract)==Status::ok,"own History row geometry");
 history.outputs[0].contract=owner;sink.inputs[0].contract=owner;history.parameters=domain::HistoryProcessingParameters{capacity};
 domain::ConfiguredProcessingNode input;input.id=1;input.kind="NetworkInput";input.outputs.push_back({0,domain::PortDirection::Output,history.inputs[0].contract});
 domain::NumericProcessingGraph graph;graph.graph_id="main";graph.nodes={input,history,sink};graph.edges={{1,7,0,0},{7,8,0,0}};
return graph;
}

static auto large_history_graph(const NumericContract& input,std::size_t rows=400,std::size_t columns=220) {
 constexpr FrameLimits limits{8,desktop::NumericFrameBudget::elements,desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::metadata_bytes,256,desktop::NumericFrameBudget::coordinate_bytes};
  auto historyContract=input;historyContract.semantic=Semantic::History;historyContract.history_element=input.semantic;
  historyContract.shape={Rank::Matrix,{Axis::Time,Axis::Band},{ExtentBounds{0,rows},ExtentBounds{columns,columns}}};
  historyContract.coordinates[0]={CoordinateMode::ExplicitFloat64LE,NumericUnit::Seconds,{0,1},{1,1}};
  auto own=[&](const NumericContract& value){domain::OwnedProcessingContract owned;require(domain::own_processing_contract(value,limits,16384,owned)==Status::ok,"own large cold History contract");return owned;};
  domain::ConfiguredProcessingNode source;source.id=1;source.kind="NetworkInput";source.outputs={{0,domain::PortDirection::Output,own(input)}};
  domain::ConfiguredProcessingNode history;history.id=7;history.kind="Spectrogram";history.parameters=domain::HistoryProcessingParameters{rows};history.inputs={{0,domain::PortDirection::Input,own(input)}};history.outputs={{0,domain::PortDirection::Output,own(historyContract)}};
  auto count=input;count.dtype=DType::UInt64;count.semantic=Semantic::Scalar;count.shape={};count.quantity=Quantity::FilledFrameCount;count.unit=NumericUnit::Frames;count.coordinates={};count.representation.alignment=alignof(std::uint64_t);
  history.outputs.push_back({domain::filled_count_output,domain::PortDirection::Output,own(count)});
  domain::NumericProcessingGraph graph;graph.graph_id="large-history-leases";graph.nodes={source,history};graph.edges={{1,7,0,0}};
return graph;
}

static void verify_cold_snapshot(NumericEngine& engine,const DeliveredNumericFrame& current,const DeliveredNumericFrame& retained,std::vector<float>& values,std::size_t capacity,std::size_t columns,float oldest) {
 const auto view=std::get<NumericView>(pipeline::frame_view(current.frame).payload);float last=0,oldAgain=0;
 require(view.actual[0]==capacity&&load_element(view,{0,capacity-1,0},last)==Status::ok&&last==412,"cold latest state incorrect");
 require(load_element(std::get<NumericView>(pipeline::frame_view(retained.frame).payload),{0,0,0},oldAgain)==Status::ok&&oldAgain==oldest,"cold owned snapshot changed after ingress");
 const auto state=engine.snapshot();const auto observedStamp=pipeline::frame_view(current.frame).stamp;
 require(observedStamp.producer_epoch==701&&observedStamp.generation==9&&observedStamp.epoch==state.epoch&&observedStamp.graph_revision==state.graph_revision&&current.delivery.epoch==state.epoch&&current.delivery.graph_revision==state.graph_revision,"cold History producer provenance or service delivery identity changed");
 std::fill(values.begin(),values.end(),-1);require(load_element(view,{0,capacity-1,0},last)==Status::ok&&last==412,"History retained borrowed ingress memory");
 require(view.actual[1]==columns,"History snapshot columns changed");
 if(columns==220)require(view.storage.size()>262144,"wide History did not cross old 256KiB snapshot limit");

}
struct HistoryStorage {
    const void* identity=nullptr;
    std::size_t bytes=0,count=0;
    static void observe(void* target,const dataflow_runtime::NumericBufferAllocation& allocation) {
        if(allocation.node!=7 || allocation.port!=0 || !allocation.owned ||
            (allocation.role!="output-bytes" && allocation.role!="output-floats"))return;
        auto& storage=*static_cast<HistoryStorage*>(target);
        storage.identity=allocation.storage_identity;storage.bytes+=allocation.bytes;++storage.count;
    }
    bool operator==(const HistoryStorage&) const=default;
};
static HistoryStorage history_storage(NumericEngine& engine,std::uint64_t terminal) {
    await_terminal(engine,terminal);
    HistoryStorage result;
    require(wait([&]{return engine.inspect_numeric_buffers(HistoryStorage::observe,&result);}),"inspect the idle prepared History operation");
    return result;
}
struct RowProjectionAllocations {
    std::size_t payload=0;
    std::atomic_bool armed{false};
    std::atomic_size_t copies{0},failures{0},heap_allocations{0};
    static void before(void* user,std::size_t bytes) noexcept {
        auto& probe=*static_cast<RowProjectionAllocations*>(user);
        if(probe.armed && probe.payload==bytes){allocations=allocation_bytes=0;measuring=true;}
    }
    static void after(void* user,std::size_t,graph_core::frames::Status status) noexcept {
        if(!measuring)return;
        measuring=false;auto& probe=*static_cast<RowProjectionAllocations*>(user);
        probe.heap_allocations+=allocations;++probe.copies;
        if(status!=graph_core::frames::Status::ok)++probe.failures;
    }
};
static void seed_history_rows(const auto& process) {
    for(std::uint64_t sequence=1;sequence<=400;++sequence){
        process(sequence);
        if(sequence%32==0)QCoreApplication::processEvents();
    }
}
struct HistoryIngressWait {
    NumericEngine& engine;
    QEventLoop events;
    QTimer deadline;
    explicit HistoryIngressWait(NumericEngine& owner):engine(owner){deadline.setSingleShot(true);}
    template<class Attempt>
    Status ready_turn(Attempt& attempt) {
        QCoreApplication::sendPostedEvents(&engine,QEvent::MetaCall);
        return attempt();
    }
    template<class Attempt>
    Status until_ready(Attempt&& attempt) {
        auto status=attempt();
        if(status!=Status::would_block)return status;
        status=ready_turn(attempt);
        if(status!=Status::would_block)return status;
        deadline.start(3000);
        while(status==Status::would_block && deadline.isActive()){
            events.processEvents(QEventLoop::WaitForMoreEvents);
            status=ready_turn(attempt);
        }
        deadline.stop();return status;
    }
};
static void measure(std::uint64_t capacity,bool subscribe,std::size_t columns=50){
 std::fprintf(stderr,"History demand begin capacity=%llu columns=%zu subscribed=%d\n",
     (unsigned long long)capacity,columns,int(subscribe));
 auto graph=demand_graph(capacity,columns);
 auto c=std::get<NumericContract>(graph.nodes[0].outputs[0].contract.view());
 auto projection=std::make_shared<RowProjectionAllocations>();projection->payload=columns*sizeof(float);
 NumericEngine engine({},nullptr,{},4*1024*1024,DefaultComputeWorkers,
     {RowProjectionAllocations::before,projection.get(),projection,RowProjectionAllocations::after});
 Replies replies(engine);replies.accepted(apply(graph));
 std::fputs("History demand applied; seeding 400 rows\n",stderr);
 HistoryIngressWait ingress_wait(engine);
 const EndpointIdentity output{"main",8,pipeline::PortDirection::Input,0},source{"main",1,pipeline::PortDirection::Output,0};
 if(subscribe)require(engine.subscribe_numeric_frames({source}),"selected source subscription");
 std::vector<std::byte> frequencyBytes(columns*8);
 frequency_coordinates(columns,frequencyBytes);
 std::vector<float> values(columns);PlaneLayout plane{0,{4,0}};FrameStamp stamp;stamp.epoch=700;stamp.graph_revision=800;stamp.producer_epoch=701;stamp.generation=9;
 auto process=[&](std::uint64_t sequence,bool countAllocations=false){
  stamp.sequence=stamp.source_sequence=sequence;stamp.timestamp_ticks=std::int64_t(sequence);std::fill(values.begin(),values.end(),float(sequence));
  const DataFrameView frame{stamp,NumericView{&c,std::as_bytes(std::span(values)),std::span(&plane,1),{columns,1},{},CoordinateView{{std::span<const std::byte>(frequencyBytes),{}}}}};
  const auto status=ingress_wait.until_ready([&]{
   measuring=countAllocations;const auto result=desktop_frame_fixture::feed(engine,1,frame);measuring=false;return result;
  });
  require(status==Status::ok,"canonical Mel ingress");
 };
 seed_history_rows(process);
 const auto before=history_storage(engine,400);
 std::fputs("History demand seed terminal; checking retention and measured appends\n",stderr);
 require(before.count==1 && before.bytes==capacity*columns*sizeof(float),"exactly one prepared History ring owns the declared payload");
 auto retained=query(engine,output);const auto old=std::get<NumericView>(pipeline::frame_view(retained.frame).payload);float oldest=0;require(load_element(old,{0,0,0},oldest)==Status::ok,"retained oldest row");
 const auto oldOrdinal=std::uint64_t{400};std::uint64_t ordinal=0;
 allocations=allocation_bytes=0;projection->armed=true;
 for(std::uint64_t sequence=401;sequence<=412;++sequence)process(sequence,true);
 const auto after=history_storage(engine,412);projection->armed=false;
 require(allocations==0 && allocation_bytes==0,"offline ingress admission performs no heap allocation");
 require(before==after,"committed History appends reuse the same exactly sized prepared ring");
 require(projection->copies==(subscribe?12u:0u) && projection->failures==0 && projection->heap_allocations==0,
     "selected worker row projections are exact and allocate no heap storage");
 auto current=query(engine,output);require(desktop_frame_fixture::query_until_ready(engine,output,current,&ordinal)==Status::ok&&ordinal>oldOrdinal,"unsubscribed History stopped");
 verify_cold_snapshot(engine,current,retained,values,capacity,columns,oldest);
 std::printf("capacity=%llu columns=%zu subscribed=%d ingress_allocations=%zu worker_row_allocations=%zu ring_bytes=%zu ordinal=%llu owned_snapshot_preserved\n",
     (unsigned long long)capacity,columns,int(subscribe),allocations,projection->heap_allocations.load(),after.bytes,(unsigned long long)ordinal);
}
static void large_snapshot_lifetime_and_bound(){
 constexpr std::size_t rows=400,columns=220;constexpr FrameLimits limits{8,131072,524288,16384,256,8192};
 DeliveredNumericFrame survivor;std::weak_ptr<const void> retainedOwner;
 {
  NumericContract input=contract(columns);input.dtype=DType::Float32;input.semantic=Semantic::Numeric;input.representation.alignment=alignof(float);input.shape.axes[0]=Axis::Band;
  auto graph=large_history_graph(input);
  NumericEngine engine;Replies replies(engine);replies.accepted(apply(graph));
  std::array<float,columns> values{};values.fill(.125f);values.back()=.75f;const PlaneLayout plane{0,{sizeof(float),0}};
  FrameStamp stamp;stamp.sequence=stamp.source_sequence=1;stamp.producer_epoch=19;stamp.generation=1;stamp.timestamp_ticks=1;
  require(desktop_frame_fixture::feed(engine,1,{stamp,NumericView{&input,std::as_bytes(std::span(values)),std::span(&plane,1),{columns,1},{},{}}})==Status::ok,"feed large cold History");
  const EndpointIdentity endpoint{graph.graph_id,7,pipeline::PortDirection::Output,0};std::array<DeliveredNumericFrame,8> snapshots;
  for(auto& snapshot:snapshots){require(desktop_frame_fixture::query_until_ready(engine,endpoint,snapshot)==Status::ok,"all eight cold snapshot leases available");const auto view=std::get<NumericView>(pipeline::frame_view(snapshot.frame).payload);require(view.storage.size()==rows*columns*sizeof(float),"full large History bytes preserved");}
  auto rejected=snapshots[0];const auto oldData=std::get<NumericView>(pipeline::frame_view(rejected.frame).payload).storage.data();
  require(desktop_frame_fixture::query_until_ready(engine,endpoint,rejected)==Status::exhausted,"ninth cold snapshot bounded instead of fallback allocation");
  require(std::get<NumericView>(pipeline::frame_view(rejected.frame).payload).storage.data()==oldData,"exhausted query does not replace caller-owned output");
  snapshots[3]={};require(desktop_frame_fixture::query_until_ready(engine,endpoint,snapshots[3])==Status::ok,"released cold snapshot slot reusable");
  survivor=snapshots[3];retainedOwner=survivor.context->retention_owner;require(!retainedOwner.expired(),"snapshot pins owning arena");
 }
 require(!retainedOwner.expired(),"cold snapshot arena survives NumericEngine teardown");
 const auto owned=std::get<NumericView>(pipeline::frame_view(survivor.frame).payload);float first=0,last=0;
 require(owned.actual==std::array<std::size_t,2>{rows,columns} && load_element(owned,{0,rows-1,0},first)==Status::ok && first==.125f && load_element(owned,{0,rows-1,columns-1},last)==Status::ok && last==.75f,"full retained History remains readable after engine destruction");
 survivor={};require(retainedOwner.expired(),"last snapshot release frees detached arena ownership");
 std::puts("large History snapshot: 352000 bytes, eight bounded leases, exhaustion, reuse, retained teardown PASS");
}
static auto long_coordinate_graph(const NumericContract& input) {
    auto graph=large_history_graph(input,4096,1);
    const auto history=graph.nodes[1].outputs[0].contract;
    domain::OwnedProcessingContract transposed;
    require(domain::matrix_transpose_output_contract(std::get<NumericContract>(history.view()),transposed)==Status::ok,"derive long ordinary matrix");
    domain::ConfiguredProcessingNode node;node.id=9;node.kind="MatrixTranspose";node.parameters=domain::TransformProcessingParameters{};
    node.inputs={{0,domain::PortDirection::Input,history}};node.outputs={{0,domain::PortDirection::Output,std::move(transposed)}};
    graph.nodes.push_back(std::move(node));graph.edges.push_back({7,9,0,0});
    return graph;
}
static void feed_long_value(NumericEngine& engine,const NumericContract& input,float value,std::uint64_t sequence) {
    const PlaneLayout plane{0,{sizeof(float),0}};
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=sequence;stamp.producer_epoch=19;stamp.generation=1;stamp.timestamp_ticks=std::int64_t(sequence);
    const NumericView view{&input,std::as_bytes(std::span(&value,1)),std::span(&plane,1),{1,1},{},{}};
    require(desktop_frame_fixture::feed(engine,1,{stamp,view})==Status::ok,"feed long coordinate fixture");
}
static double long_time(const DeliveredNumericFrame& frame,bool transposed) {
    const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
    const auto bytes=view.coordinates.axes[transposed?1:0];
    require(bytes.size()==4096*sizeof(double),"all 4096 explicit timestamps retained");
    std::uint64_t bits=0;
    for(std::size_t byte=0;byte<8;++byte)bits|=std::uint64_t(std::to_integer<unsigned char>(bytes[(4096-1)*8+byte]))<<(8*byte);
    return std::bit_cast<double>(bits);
}
static void verify_long_frame(const DeliveredNumericFrame& frame,bool transposed,float value,std::uint64_t sequence,pipeline::DeliveryStamp expected) {
    require(frame.status==Status::ok&&frame.frame&&pipeline::frame_view(frame.frame).stamp.available,"long coordinate delivery available");
    const auto current=pipeline::frame_view(frame.frame);const auto view=std::get<NumericView>(current.payload);
    const auto shape=transposed?std::array<std::size_t,2>{1,4096}:std::array<std::size_t,2>{4096,1};
    require(view.actual==shape&&view.contract->dtype==DType::Float32,"long coordinate matrix geometry and dtype");
    require(current.stamp.producer_epoch==19&&current.stamp.generation==1&&current.stamp.source_sequence==sequence,"long coordinate provenance");
    require(frame.context&&frame.context->endpoint==EndpointIdentity{"large-history-leases",transposed?9:7,pipeline::PortDirection::Output,0},"long coordinate endpoint identity");
    if(frame.delivery!=expected)std::fprintf(stderr,"long fence actual=(%llu,%llu) expected=(%llu,%llu) node=%d\n",(unsigned long long)frame.delivery.epoch,(unsigned long long)frame.delivery.graph_revision,(unsigned long long)expected.epoch,(unsigned long long)expected.graph_revision,int(frame.context->endpoint.node));
    require(frame.delivery==expected,"long coordinate delivery fence");
    require(current.stamp.epoch==(transposed?0:expected.epoch)&&current.stamp.graph_revision==(transposed?0:expected.graph_revision),"stream producer stamp or cold snapshot stamp");
    const auto axis=transposed?1:0;
    require(view.contract->coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE&&view.contract->coordinates[axis].unit==NumericUnit::Seconds,"explicit Time coordinate contract");
    for(std::size_t index=0;index<4096;++index){
        float sample=0;require(load_element(view,{0,transposed?0:index,transposed?index:0},sample)==Status::ok&&std::isfinite(sample),"read all long matrix values");
    }
    float last=0;require(load_element(view,{0,transposed?std::size_t{0}:std::size_t{4095},transposed?std::size_t{4095}:std::size_t{0}},last)==Status::ok&&last==value,"long newest value");
    require(std::isfinite(long_time(frame,transposed))&&long_time(frame,transposed)>0,"long newest Time coordinate");
}
static void bounded_long_snapshots(NumericEngine& engine,const EndpointIdentity& endpoint,std::array<DeliveredNumericFrame,8>& snapshots,pipeline::DeliveryStamp expected) {
    std::uint64_t ordinal=0,filled=0;
    for(auto& frame:snapshots){
        require(desktop_frame_fixture::query_until_ready(engine,endpoint,frame,&ordinal,&filled)==Status::ok,"eight long coordinate snapshot leases");
        require(ordinal==1&&filled==1,"partial History needs no 4096-row warmup");
        verify_long_frame(frame,false,.75f,1,expected);
    }
    auto rejected=snapshots[0];const auto prior=std::get<NumericView>(pipeline::frame_view(rejected.frame).payload).storage.data();
    require(desktop_frame_fixture::query_until_ready(engine,endpoint,rejected)==Status::exhausted,"ninth long snapshot remains bounded");
    require(std::get<NumericView>(pipeline::frame_view(rejected.frame).payload).storage.data()==prior,"exhausted long query retains caller output");
    snapshots[3]={};require(desktop_frame_fixture::query_until_ready(engine,endpoint,snapshots[3])==Status::ok,"released long coordinate lease reusable");
}
static void advance_long_delivery(NumericEngine& engine,const NumericContract& input,DeliveredNumericFrame& tap,DeliveredNumericFrame& preview,DeliveredNumericFrame& rearmedTap,
                                  const DeliveredNumericFrame& retainedTap,const DeliveredNumericFrame& retainedPreview,double before,pipeline::DeliveryStamp expected) {
    // Qt publication rearm creates a callable; measure coalesced processing while it stays pending.
    feed_long_value(engine,input,.5f,2);
    require(tap.frame&&preview.frame&&pipeline::frame_view(tap.frame).stamp.source_sequence==1&&pipeline::frame_view(preview.frame).stamp.source_sequence==1,"platform publication remains queued before the event pump");
    allocations=allocation_bytes=0;measuring=true;feed_long_value(engine,input,.25f,3);measuring=false;
    if(allocations)std::fprintf(stderr,"long_coordinate coalesced feed allocations=%zu bytes=%zu seen_tap=%llu seen_preview=%llu expected_source_sequence=3\n",allocations,allocation_bytes,(unsigned long long)(tap.frame?pipeline::frame_view(tap.frame).stamp.source_sequence:0),(unsigned long long)(preview.frame?pipeline::frame_view(preview.frame).stamp.source_sequence:0));
    require(allocations==0,"coalesced long coordinate processing and retention do not allocate");
    require(wait([&]{return tap.frame&&preview.frame&&pipeline::frame_view(tap.frame).stamp.source_sequence==3&&pipeline::frame_view(preview.frame).stamp.source_sequence==3;}),"long coordinate delivery publishes the latest queued frame");
    verify_long_frame(rearmedTap,true,.5f,2,expected);
    verify_long_frame(tap,true,.25f,3,expected);verify_long_frame(preview,true,.25f,3,expected);
    verify_long_frame(retainedTap,true,.75f,1,expected);verify_long_frame(retainedPreview,true,.75f,1,expected);
    require(long_time(retainedTap,true)==before&&long_time(retainedPreview,true)==before&&long_time(rearmedTap,true)>before&&long_time(tap,true)>long_time(rearmedTap,true),"owned Time coordinates survive later ingress");
}

static void long_coordinate_delivery_and_snapshot() {
    DeliveredNumericFrame survivor;std::weak_ptr<const void> retainedOwner;pipeline::DeliveryStamp retainedDelivery;
    {
        NumericContract input=contract(1);input.dtype=DType::Float32;input.semantic=Semantic::Numeric;input.representation.alignment=alignof(float);input.shape={Rank::Vector,{Axis::Band},{ExtentBounds{1,1}}};input.coordinates={};input.clock.tick_seconds={1,60};
        auto graph=long_coordinate_graph(input);
        DeliveredNumericFrame tap,preview,rearmedTap;
        NumericEngine engine;Replies replies(engine);replies.accepted(apply(graph));
        const auto applied=engine.snapshot();retainedDelivery={applied.graph_revision,applied.epoch};
        const EndpointIdentity output{graph.graph_id,9,pipeline::PortDirection::Output,0},history{graph.graph_id,7,pipeline::PortDirection::Output,0};
        engine.set_numeric_frame_handler([&](DeliveredNumericFrame frame){preview=std::move(frame);});
        require(engine.subscribe_numeric_frames({output}),"long ordinary matrix preview subscribed");
        const auto token=engine.subscribe_numeric_tap({output},[&](DeliveredNumericFrame frame){if(frame.frame&&pipeline::frame_view(frame.frame).stamp.source_sequence==2)rearmedTap=frame;tap=std::move(frame);},{});
        require(token!=0,"long ordinary matrix tap subscribed");
        feed_long_value(engine,input,.75f,1);
        require(wait([&]{return tap.frame&&preview.frame;}),"long Time coordinates cross tap and preview boundaries");
        verify_long_frame(tap,true,.75f,1,retainedDelivery);verify_long_frame(preview,true,.75f,1,retainedDelivery);
        const auto retainedTap=tap,retainedPreview=preview;const auto before=long_time(tap,true);
        std::array<DeliveredNumericFrame,8> snapshots;bounded_long_snapshots(engine,history,snapshots,retainedDelivery);
        advance_long_delivery(engine,input,tap,preview,rearmedTap,retainedTap,retainedPreview,before,retainedDelivery);
        survivor=snapshots[3];retainedOwner=survivor.context->retention_owner;
        engine.unsubscribe_numeric_tap(token);engine.set_numeric_frame_handler({});
    }
    require(!retainedOwner.expired(),"long snapshot pins its arena after engine teardown");
    verify_long_frame(survivor,false,.75f,1,retainedDelivery);
    survivor={};require(retainedOwner.expired(),"last long coordinate snapshot releases arena");
    std::puts("4096 explicit Time coordinates: tap, preview, partial cold snapshots, bounded leases, hot allocations and retained teardown PASS");
}

static void verify_spectrogram_resize(NumericEngine& engine,const NumericContract& input,Replies& replies,std::size_t capacity,std::size_t filled) {
    replies.accepted(apply(large_history_graph(input,capacity,2048)));
    DeliveredNumericFrame snapshot;std::uint64_t count=0;
    const EndpointIdentity output{"large-history-leases",7,pipeline::PortDirection::Output,0};
    require(desktop_frame_fixture::query_until_ready(engine,output,snapshot,nullptr,&count)==Status::ok && count==filled,"resized history preserves occupancy");
    const auto view=std::get<NumericView>(pipeline::frame_view(snapshot.frame).payload);std::uint8_t last=0;
    require(view.actual==std::array<std::size_t,2>{capacity,2048} && load_element(view,{0,capacity-1,2047},last)==Status::ok && last==std::uint8_t(8200%256),"resized history preserves newest UInt8 row");
}
static void spectrogram_phase(const NumericEngine& engine,const QElapsedTimer& elapsed,const char* phase,std::uint64_t sequence=0) {
    const auto count=engine.scheduler_diagnostics();
    std::fprintf(stderr,"spectrogram History phase=%s ms=%lld sequence=%llu accepted=%llu terminal=%llu active=%llu ready=%llu failed=%llu\n",
        phase,(long long)elapsed.elapsed(),(unsigned long long)sequence,count.value("accepted").toString().toULongLong(),
        count.value("terminal").toString().toULongLong(),count.value("active_ingress").toString().toULongLong(),
        count.value("ready").toString().toULongLong(),count.value("failed").toString().toULongLong());
}
static void spectrogram_history_resize() {
    QElapsedTimer elapsed;elapsed.start();
    auto input=contract(2048);input.dtype=DType::UInt8;input.representation.alignment=1;input.shape.axes[0]=Axis::Band;input.clock.tick_seconds={1,60};
    NumericEngine engine;Replies replies(engine);spectrogram_phase(engine,elapsed,"prepare");replies.accepted(apply(large_history_graph(input,8193,2048)));
    const auto applied=engine.snapshot();HistoryIngressWait ingress_wait(engine);spectrogram_phase(engine,elapsed,"applied");
    std::array<std::uint8_t,2048> values{};const PlaneLayout plane{0,{1,0}};
    for(std::uint64_t sequence=1;sequence<=8200;++sequence) {
        values.fill(std::uint8_t(sequence%256));const auto stamp=feed_stamp(applied,sequence);
        const DataFrameView frame{stamp,NumericView{&input,std::as_bytes(std::span(values)),{&plane,1},{2048,1}}};
        const auto status=ingress_wait.until_ready([&]{return desktop_frame_fixture::feed(engine,1,frame);});
        if(status!=Status::ok || sequence%1024==0)spectrogram_phase(engine,elapsed,"feed",sequence);
        require(status==Status::ok,"feed full-width spectrogram row");
    }
    spectrogram_phase(engine,elapsed,"drain",8200);await_terminal(engine,8200);
    DeliveredNumericFrame snapshot;std::uint64_t filled=0;
    const EndpointIdentity output{"large-history-leases",7,pipeline::PortDirection::Output,0};
    spectrogram_phase(engine,elapsed,"snapshot");
    require(desktop_frame_fixture::query_until_ready(engine,output,snapshot,nullptr,&filled)==Status::ok && filled==8193,"deliver full 8193x2048 history");
    const auto view=std::get<NumericView>(pipeline::frame_view(snapshot.frame).payload);
    require(view.storage.size()==8193u*2048 && view.contract->dtype==DType::UInt8,"user-sized processing history stays UInt8");
    for(size_t row=0;row<8193;++row)for(const size_t column:{0u,2047u}) {
        std::uint8_t code=0;require(load_element(view,{0,row,column},code)==Status::ok && code==std::uint8_t((8+row)%256),"wrapped rows retain chronological order");
    }
    spectrogram_phase(engine,elapsed,"shrink");verify_spectrogram_resize(engine,input,replies,128,128);
    spectrogram_phase(engine,elapsed,"grow");verify_spectrogram_resize(engine,input,replies,256,128);
    std::uint8_t retained=0;require(load_element(view,{0,8192,2047},retained)==Status::ok && retained==std::uint8_t(8200%256),"leased history survives graph resize");
    std::puts("SPECTROGRAM_HISTORY_PASS 8193x2048 UInt8, ring order, shrink/grow continuity and owned delivery");
}
int main(int argc,char**argv){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    std::setvbuf(stderr,nullptr,_IONBF,0);
    std::fputs("desktop History demand: entering Qt setup\n",stderr);
    QCoreApplication app(argc,argv);
    try {
        spectrogram_history_resize();
        if(argc==2 && QString::fromLocal8Bit(argv[1])=="--spectrogram-history")return 0;
        measure(8,false);measure(400,false);measure(8,true);measure(400,true);
        measure(400,false,220);measure(400,true,220);
        large_snapshot_lifetime_and_bound();long_coordinate_delivery_and_snapshot();
        return 0;
    }catch(const std::exception&e){measuring=false;std::fprintf(stderr,"%s\n",e.what());return 1;}
}
