#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <dsp_kernels/rhythm.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <cmath>
#include <type_traits>

namespace {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;
constexpr FrameLimits frames{1,65536,1048576,65536,1024,65536};
constexpr ProcessingAdmissionLimits limits{64,128,16,32,1048576,4194304,frames};
template<class T> void check(const T& condition,const std::source_location where=std::source_location::current()) {
    if(!condition){std::fprintf(stderr,"rhythm runtime check failed line %u\n",where.line());std::exit(1);}
}
NumericRuntimeProfile profile() {
    NumericRuntimeProfile p{limits,{{4194304,4194304,4194304,131072},0,16777216},{65536,8,1048576,1048576,1048576},{true,true,true}};
    p.music_enabled=true;return p;
}
ConfiguredProcessingNode analyzer_node() {
    ConfiguredProcessingNode node;
    check(make_processing_node("RhythmAnalyzer",2,limits,node,NodeFactorySettings{32768,4096,256,512}));
    return node;
}
NumericProcessingGraph graph(DType dtype=DType::Float32) {
    auto analyzer=analyzer_node();ConfiguredProcessingNode source;
    source.id=1;source.kind="NetworkInput";source.parameters=EndpointProcessingParameters{};
    auto input=std::get<NumericContract>(analyzer.inputs[0].contract.view());
    input.dtype=dtype;input.representation.alignment=dtype==DType::Float32?alignof(float):1;
    input.shape={Rank::Vector,{Axis::Band,Axis::None},{ExtentBounds{64,64},ExtentBounds{}}};input.semantic=Semantic::Numeric;
    OwnedProcessingContract owned;check(own_processing_contract(input,frames,65536,owned)==Status::ok);
    source.outputs={{0,PortDirection::Output,owned}};
    ConfiguredProcessingNode history;check(make_processing_node("Spectrogram",3,limits,history,NodeFactorySettings{32768,4096,256,512}));
    check(configure_processing_input(history,input,limits));
    check(configure_processing_input(analyzer,history.outputs[0].contract.view(),limits));
    NumericProcessingGraph result;result.graph_id="rhythm-runtime";result.execution_interval={1,60};
    result.nodes={source,history,analyzer};result.edges={{1,3,0,0},{3,2,0,0}};return result;
}
struct Observation {
    std::array<float,rhythm_output_count> values{};
    std::array<bool,rhythm_output_count> available{};
    static void receive(void* user,const NumericPortFrameView& event) {
        if(event.identity.node!=2 || event.direction!=PortDirection::Output)return;
        auto& self=*static_cast<Observation*>(user);const auto port=event.identity.port;
        check(port<rhythm_output_count);check(event.status==Status::ok || event.status==Status::unavailable);
        check(validate_view(event.frame,frames)==event.status);
        self.available[port]=event.frame.stamp.available;
        const auto& view=std::get<NumericView>(event.frame.payload);
        self.values[port]=0;
        if(!view.storage.empty())check(load_element(view,{0,0,0},self.values[port])==Status::ok);
        if(!self.available[port])check(self.values[port]==0);
    }
};
template<class T=float> struct Fixture {
    NumericProcessingGraph definition=graph(std::is_same_v<T,float>?DType::Float32:DType::UInt8);
    NumericContract contract=std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view());
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    std::array<T,64> storage{};
    PlaneLayout plane{0,{sizeof(T),0}};
    Observation result;
    Fixture(){check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);}
    void step(unsigned index,bool available=true) {
        storage.fill(index%30==0?T(std::is_same_v<T,float>?200./255:200):T(0));
        NumericView view{&contract,std::as_bytes(std::span{storage}),{&plane,1},{64,1}};
        if(!available)view.storage={};
        FrameStamp stamp;stamp.sequence=index;stamp.epoch=1;stamp.producer_epoch=1;stamp.available=available;
        stamp.timestamp_ticks=std::int64_t(std::llround(double(index)*32768/60));
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{}, {Observation::receive,nullptr,nullptr,&result});
        if(status!=Status::ok && (available || status!=Status::unavailable))std::fprintf(stderr,"frame %u status %u\n",index,unsigned(status));
        check(status==Status::ok || (!available && status==Status::unavailable));
    }
};
Status submit_features(Fixture<>& fixture,unsigned index,bool discontinuity=false) {
    NumericView view{&fixture.contract,std::as_bytes(std::span{fixture.storage}),{&fixture.plane,1},{64,1}};
    FrameStamp stamp;stamp.sequence=index;stamp.epoch=1;stamp.producer_epoch=1;stamp.available=true;
    stamp.timestamp_ticks=std::int64_t(std::llround(double(index)*32768/60));
    stamp.discontinuity=discontinuity;
    return fixture.plan->process_numeric_ports(1,{stamp,view},*fixture.context,{});
}

void check_clipping(const Fixture<>& fixture,std::uint64_t frames,std::uint64_t values,float maximum,std::uint64_t errors=0) {
    const auto stats=fixture.plan->node_stats(2,*fixture.context);
    check(stats && stats->clipped_frames==frames && stats->clipped_values==values);
    check(stats->maximum_before_clamp==maximum && stats->errors==errors);
}

void clipping_retains_raw_history() {
    Fixture fixture;fixture.storage.fill(.0005f);
    fixture.storage[42]=1.3394404649734497f;fixture.storage[43]=2.f;
    check(submit_features(fixture,1)==Status::ok);
    check_clipping(fixture,1,2,2.f);
    DataFrameView history;std::uint64_t filled=0,ordinal=0;
    check(fixture.plan->history(3,0,*fixture.context,history,&filled,&ordinal)==Status::ok);
    const auto& view=std::get<NumericView>(history.payload);
    check((view.actual==std::array<std::size_t,2>{512,64}) && filled==1 && ordinal==1);
    float value=0;
    check(load_element(view,{0,511,42},value)==Status::ok && value==fixture.storage[42]);
    check(load_element(view,{0,511,43},value)==Status::ok && value==2.f);
    check(load_element(view,{0,511,0},value)==Status::ok && value==.0005f);
    check(history.stamp.epoch==1 && history.stamp.sequence==1);
    check(history.stamp.timestamp_ticks==std::llround(32768./60));
}

void clipping_statistics_continuity() {
    Fixture fixture;fixture.storage.fill(0.f);fixture.storage[42]=1.3394404649734497f;
    check(submit_features(fixture,1)==Status::ok);
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(fixture.definition,profile(),next,context,fixture.plan.get(),fixture.context.get())==Status::ok);
    fixture.plan=std::move(next);fixture.context=std::move(context);
    check_clipping(fixture,1,1,fixture.storage[42]);
    fixture.storage.fill(.0005f);fixture.storage[0]=1.f;
    check(submit_features(fixture,2,true)==Status::ok);
    check_clipping(fixture,1,1,1.3394404649734497f);
    fixture.storage[42]=2.f;
    check(submit_features(fixture,3)==Status::ok);
    check_clipping(fixture,2,2,2.f);
    fixture.storage[0]=-.1f;
    check(submit_features(fixture,4)==Status::invalid_argument);
    check_clipping(fixture,2,2,2.f,1);
    fixture.storage.fill(.0005f);
    check(submit_features(fixture,5,true)==Status::ok);
    check_clipping(fixture,2,2,2.f,1);
    Fixture fresh;check_clipping(fresh,0,0,0.f);
    fresh.storage.fill(.0005f);check(submit_features(fresh,1)==Status::ok);
    check_clipping(fresh,0,0,.0005f);
}

void ring_and_unavailable() {
    Fixture f;
    for(unsigned i=0;i<620;++i)f.step(i);
    check(f.result.available[0] && f.result.values[0]>=60 && f.result.values[0]<=180);
    check(!f.result.available[1]);check(f.result.values[3]==1);check(!f.result.available[4]);
    f.step(620,false);check(!f.result.available[0] && !f.result.available[1]);
    f.step(621);check(!f.result.available[0]);check(f.result.values[3]==0);
}
void refuses_wrong_input() {
    auto node=analyzer_node();auto input=std::get<NumericContract>(node.inputs[0].contract.view());
    std::array<OwnedProcessingContract,rhythm_output_count> output;
    input.dtype=DType::Float32;check(rhythm_output_contracts(node,input,output)==Status::ok);
    input.unit=NumericUnit::Decibels;check(rhythm_output_contracts(node,input,output)!=Status::ok);
    input.unit=NumericUnit::Values;input.dtype=DType::Float64;check(rhythm_output_contracts(node,input,output)!=Status::ok);
    input.dtype=DType::UInt8;check(rhythm_output_contracts(node,input,output)!=Status::ok);
    input.dtype=DType::Float32;input.shape.extents[1]={65,65};check(rhythm_output_contracts(node,input,output)!=Status::ok);
    input.shape.extents[1]={64,64};input.clock.sample_rate=48000;check(rhythm_output_contracts(node,input,output)!=Status::ok);
    auto p=profile();p.music_enabled=false;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph(),p,plan,context)!=Status::ok);
}
}

int main() {
    clipping_retains_raw_history();
    clipping_statistics_continuity();
    ring_and_unavailable();
    refuses_wrong_input();
}
