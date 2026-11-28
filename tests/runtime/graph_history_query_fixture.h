#pragma once
#include "graph_scheduler_fixture.h"
#include "../support/owned_history_fixture.h"
#include <graph_core/frame_contract.h>
#include <cstring>

namespace graph_history_query_fixture {
using namespace graph_scheduler_fixture;
inline NumericContract contract(std::size_t rows=4,std::size_t columns=2,bool known=true) {
    auto result=pcm_contract();
    result.semantic=Semantic::History;result.history_element=Semantic::Numeric;
    result.quantity=Quantity::Unspecified;result.unit=NumericUnit::Values;
    result.representation.normalization=Normalization::None;
    result.shape={Rank::Matrix,{Axis::Time,Axis::Band},{ExtentBounds{0,rows},ExtentBounds{columns,columns}}};
    result.coordinates={AxisCoordinates{CoordinateMode::ExplicitFloat64LE,NumericUnit::Seconds},
        AxisCoordinates{CoordinateMode::ExplicitFloat64LE,NumericUnit::Values}};
    if(!known)result.clock.domain={};
    return result;
}
inline ConfiguredProcessingNode input(NodeId id,const NumericContract& value) {
    return input_node(id,value);
}
inline NumericProcessingGraph multiport_graph(bool enabled=true) {
    auto producer=input(1,contract());producer.enabled=enabled;
    producer.outputs.push_back({1,PortDirection::Output,own(contract(3,3))});
    ConfiguredProcessingNode first{4,"SpectrogramView",EndpointProcessingParameters{},{{0,PortDirection::Input,producer.outputs[0].contract}}, {}};
    ConfiguredProcessingNode second{5,"SpectrogramView",EndpointProcessingParameters{},{{0,PortDirection::Input,producer.outputs[1].contract}}, {}};
    return {"history-per-port-publication",{},{producer,first,second},{{1,4,0,0},{1,5,1,0}}};
}
inline NumericProcessingGraph mixed_source_graph(bool history_second,bool history_first=false) {
    auto producer=input(1,history_first?contract():pcm_contract(8));
    producer.outputs.push_back({1,PortDirection::Output,own(history_second?contract(3,3):pcm_contract(8))});
    return {"history-nonprimary-source-port",{},{producer},{}};
}
inline NumericProcessingGraph missing_graph(bool history,bool known=true) {
    auto target=history?contract(3,3,known):pcm_contract(4);target.coordinates={};
    if(!known)target.clock.domain={};
    auto producer=input(1,pcm_contract(8));
    producer.outputs.push_back({1,PortDirection::Output,own(target)});
    return {"history-source-port-missing",{},{producer},{}};
}
inline NumericProcessingGraph selector_graph() {
    const auto value=contract();
    ConfiguredProcessingNode selector{3,"InputSelector",TransformProcessingParameters{{
        {"selected_input",NumericLiteral{std::uint64_t{1}}},{"channels_per_stream",NumericLiteral{std::uint64_t{1}}}}},
        {{0,PortDirection::Input,own(value)},{1,PortDirection::Input,own(value)}},{{0,PortDirection::Output,own(value)}}};
    return {"history-actual-selector-origin",{},{input(1,value),input(2,value),selector},{{1,3,0,0},{2,3,0,1}}};
}
inline NumericProcessingGraph cadence_graph(bool materialize) {
    auto source=input(1,contract());auto stride=history_stride(source,3,materialize);
    std::get<TransformProcessingParameters>(stride.parameters).values[0].value=NumericLiteral{std::uint64_t{2}};
    return {"history-cadence-provenance",{},{source,stride},{{1,3,0,0}}};
}
inline NumericProcessingGraph local_history_graph(bool filled_only=true,std::uint64_t capacity=8) {
    auto producer=source(8),frame=framed(producer,8);
    ConfiguredProcessingNode history;
    require(bool(make_processing_node("Spectrogram",6,profile().admission,history)),"make local History query endpoint");
    history.parameters=HistoryProcessingParameters{capacity,filled_only};history.inputs[0].contract=frame.outputs[0].contract;
    require(bool(derive_processing_node_contracts(history,profile().admission)),"derive local History query endpoint");
    auto alias=history_stride(history,7,false);
    return {"history-query-causal-fence",{},{producer,frame,history,alias},{{1,2,0,0},{2,6,0,0},{6,7,0,0}}};
}
struct Packet {
    std::shared_ptr<history_fixture::Arena> arena=std::make_shared<history_fixture::Arena>();
    OwnedDataFrame frame;
};
inline FrameStamp stamp(std::uint64_t sequence,bool available=true,std::uint64_t generation=1) {
    auto result=clock_stamp(std::int64_t(sequence*8),1,sequence);
    result.producer_epoch=71;result.generation=generation;result.available=available;
    result.stream_id="history-query-source";return result;
}
inline void write_packet_samples(std::span<float> samples,std::size_t capacity,std::size_t columns,
        std::size_t oldest,float first) {
    for(std::size_t row=0;row<capacity;++row)for(std::size_t column=0;column<columns;++column)
        samples[((oldest+row)%capacity)*columns+column]=first+float(row*columns+column);
}
inline void write_packet_coordinates(std::span<double> times,std::span<double> features,std::uint64_t sequence) {
    for(std::size_t at=0;at<times.size();++at){times[at]=double(sequence*100+at);features[at]=double(at+10);}
}
inline Packet packet(const NumericContract& value,std::size_t rows,float first,std::uint64_t sequence,
        bool available=true,std::uint64_t generation=1,std::size_t oldest=0) {
    Packet result;std::array<float,64> samples{};std::array<double,8> times{},features{};
    const auto columns=value.shape.extents[1].maximum,capacity=value.shape.extents[0].maximum;
    write_packet_samples(samples,capacity,columns,oldest,first);
    write_packet_coordinates(times,features,sequence);
    const PlaneLayout plane{0,{columns*sizeof(float),sizeof(float)}};
    const auto time=value.coordinates[0].mode==CoordinateMode::ExplicitFloat64LE?std::as_bytes(std::span(times)).first(rows*8):std::span<const std::byte>{};
    const auto feature=value.coordinates[1].mode==CoordinateMode::ExplicitFloat64LE?std::as_bytes(std::span(features)).first(columns*8):std::span<const std::byte>{};
    NumericView view{&value,std::as_bytes(std::span(samples)).first(capacity*columns*sizeof(float)),{&plane,1},
        {rows,columns},{capacity,oldest,{}},{{time,feature}}};
    if(!available)view={&value};
    require(retain_frame({stamp(sequence,available,generation),view},profile().admission.frame,
        result.arena->values,result.arena->descriptors,result.frame)==Status::ok,"retain independent external History payload/coordinates");
    return result;
}
inline void publish(Running& run,NodeId node,PortId port,const Packet& packet,std::uint64_t filled,
        std::uint64_t ordinal,bool drain=true) {
    require(run.executor.process_numeric_owned_ports(node,port,packet.frame,{1,1},run.capture.callbacks(),
        ordinal,packet.arena,filled)==Status::ok,"accept port-specific owning History packet exactly once");
    if(drain)run.drain();
}
struct Snapshot {
    Status status=Status::invalid_argument;
    DataFrameView frame;
    std::uint64_t filled=UINT64_MAX,ordinal=UINT64_MAX;
};
inline Snapshot query(Running& run,NodeId node,PortId port=0) {
    Snapshot result;
    result.status=run.executor.plan()->history(node,port,*run.executor.context(),result.frame,&result.filled,&result.ordinal);
    return result;
}
inline Snapshot query_ready(Running& run,NodeId node,PortId port=0) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(;;){
        auto result=query(run,node,port);if(result.status!=Status::would_block)return result;
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"drain accepted History query watermark");
        require(std::chrono::steady_clock::now()<deadline,"History fence drains accepted promises before writer pins");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline void values(const Snapshot& snapshot,std::span<const float> expected) {
    require(snapshot.status==Status::ok && snapshot.frame.stamp.available,"available endpoint History snapshot");
    const auto& view=std::get<NumericView>(snapshot.frame.payload);
    require(view.actual[0]*view.actual[1]==expected.size(),"endpoint-specific actual History geometry");
    for(std::size_t at=0;at<expected.size();++at){
        float actual=0;
        require(load_element(view,{0,at/view.actual[1],at%view.actual[1]},actual)==Status::ok && actual==expected[at],"independent endpoint row-major History payload oracle");
    }
}
inline void identity(const Snapshot& snapshot,std::uint64_t sequence,std::uint64_t filled,std::uint64_t ordinal) {
    require(snapshot.filled==filled && snapshot.ordinal==ordinal,"endpoint has its own exact filled/ordinal counters");
    require(snapshot.frame.stamp.sequence==sequence && snapshot.frame.stamp.producer_epoch==71,"payload and stamp name the same committed endpoint publication");
}
inline Packet own_snapshot(const Snapshot& snapshot) {
    Packet result;
    require(snapshot.status==Status::ok,"only a completed read fence can be copied cold");
    require(retain_frame(snapshot.frame,profile().admission.frame,result.arena->values,result.arena->descriptors,result.frame)==Status::ok,"own exact cold History snapshot before releasing fence");
    return result;
}
inline Snapshot retained(const Packet& packet,std::uint64_t filled,std::uint64_t ordinal) {
    return {Status::ok,packet.frame.view(),filled,ordinal};
}
inline void dispose(Packet& packet) {
    std::thread cold([owned=std::move(packet)]() mutable {owned.frame={};owned.arena.reset();});cold.join();
}
inline graph_core::frames::Stamp missing_stamp(std::uint64_t sequence=900,std::size_t count=4) {
    graph_core::frames::Stamp result;
    result.producer_epoch=71;result.generation=1;result.sequence=result.source_sequence=sequence;
    result.timestamp_ticks=result.sample_begin=8000;result.sample_count=count;result.has_sample_interval=true;
    result.available=false;return result;
}
inline void missing(Running& run,PortId port,const graph_core::frames::Stamp& stamp) {
    graph_core::frames::Runtime& endpoint=run.executor;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(;;){
        const auto status=endpoint.advance_missing_port_frame(1,port,stamp,{1,1});
        if(status==graph_core::frames::Status::ok)break;
        require(status==graph_core::frames::Status::would_block && std::chrono::steady_clock::now()<deadline,"only whole NotAccepted missing event is retried unchanged");
        run.drain();
    }
    run.drain();
}
inline void targeted_marker(const Capture& capture,bool available,std::array<std::size_t,2> shape) {
    require(!capture.records.empty(),"actual target-port missing publication reaches commit callback");
    for(const auto& output:capture.records){
        require(output.node==1 && output.port==1 && output.available==available && output.shape==shape,"missing event publishes only exact requested source output geometry/status");
        for(const auto value:output.bits)require(value==std::bit_cast<std::uint32_t>(0.f),"known-clock target publication contains exact typed zeros");
        if(!available)require(output.bits.empty(),"unknown/explicit-axis missing marker contains no stale values");
    }
}
struct ColdQuery {
    graph_core::frames::Pool pool;
    std::array<graph_core::frames::OwnedFrame,2> frames;
    std::array<graph_core::frames::Status,2> status{};
    std::array<std::uint64_t,2> filled{},ordinal{};
    std::mutex mutex;
    std::condition_variable changed;
    bool ready=false,proceed=false,timed_out=false;
    explicit ColdQuery(const NumericRuntimeProfile& settings):pool(2,graph_core::frames::frame_limits(settings.admission),512,4096){}
    void read(const GraphExecutor& executor,const GraphExecutor::PreparationBase& base) {
        std::array<graph_core::frames::View,2> borrowed;
        for(PortId port=0;port<2;++port)status[port]=executor.pinned_history_frame(base,1,port,borrowed[port],&filled[port],&ordinal[port]);
        if(!wait_for_retention())return;
        for(std::size_t port=0;port<2;++port)if(status[port]==graph_core::frames::Status::ok)status[port]=pool.retain(borrowed[port],frames[port]);
    }
    bool wait_for_retention() {
        std::unique_lock lock(mutex);ready=true;changed.notify_all();
        if(changed.wait_for(lock,std::chrono::seconds(10),[this]{return proceed;}))return true;
        timed_out=true;return false;
    }
    void wait_ready() {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock,std::chrono::seconds(10),[this]{return ready;}),"cold facade reaches prepared retention boundary");
    }
    void release() {
        {std::lock_guard lock(mutex);proceed=true;}changed.notify_all();
    }
};
inline void neutral_values(const graph_core::frames::OwnedFrame& frame,std::span<const float> expected,
        std::array<std::size_t,2> shape) {
    const auto current=frame.view();const auto& numeric=std::get<graph_core::frames::NumericView>(current.payload);
    require(frame && current.stamp.available && numeric.actual==shape && numeric.planes.size()==1 && expected.size()==shape[0]*shape[1],"owning neutral cold result keeps exact available geometry");
    const auto plane=numeric.planes[0];
    for(std::size_t at=0;at<expected.size();++at){
        const auto row=numeric.ring.capacity?(numeric.ring.oldest+at/shape[1])%numeric.ring.capacity:at/shape[1];
        const auto offset=plane.offset+row*plane.stride_bytes[0]+(at%shape[1])*plane.stride_bytes[1];
        require(offset<=numeric.storage.size() && sizeof(float)<=numeric.storage.size()-offset,"neutral cold result retains its own payload bytes");
        float actual=0;std::memcpy(&actual,numeric.storage.data()+offset,sizeof(actual));
        require(actual==expected[at],"independent exact Float32 cold snapshot oracle");
    }
}
inline void unchanged_readside(const SchedulerDiagnostics& before,const SchedulerDiagnostics& after) {
    require(!after.active_tasks && !after.ready && !after.finished && !after.active_output_leases && !after.pinned_history && !after.active_projections,"cold facade does not acquire live scheduler/readside/projection credits");
    require(after.accepted==before.accepted && after.terminal==before.terminal && after.prepared_reserved_bytes==before.prepared_reserved_bytes,"cold inspection preserves compact processing diagnostics and prepared reservation");
    require(after.peak_pinned_history==before.peak_pinned_history && after.peak_projections==before.peak_projections,"cold facade makes no transient live pin/projection diagnostic writes");
}
}
