#include "../support/rhythm_snapshot_fixture.h"
#include <core_app/numeric_graph_builder.h>
#include <core_app/numeric_snapshot_extent.h>
#include <dataflow_runtime/runtime.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
namespace {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;
std::size_t allocations=0;
void check(bool ok,const char* why){if(!ok){std::fprintf(stderr,"FAIL history epoch: %s\n",why);std::exit(1);}}
constexpr std::size_t capacity=64,window=4096,hop=600,rate=36000;
NumericRuntimeProfile profile(){return {{128,512,64,128,1048576,16777216,{1,1048576,8388608,1048576,4096,65536}},
    {{33554432,33554432,33554432,1048576},0,134217728},{1048576,8,8388608,8388608,4194304},{true,true,true}};}
NumericProcessingGraph graph(bool scalar,bool selector,bool known=true){
    examples::Builder b({rate,window,4096,capacity});b.add(1,"AudioSource");
    const auto value=b.output(1).view();auto pcm=std::get<NumericContract>(value);pcm.shape.extents[0].minimum=1;if(!known)pcm.clock.domain={};
    check(own_processing_contract(pcm,b.limits.frame,b.limits.max_owned_metadata_bytes,b.node(1).outputs[0].contract)==Status::ok,"variable packet ingress contract");
    if(selector){
        b.add(8,"InputSelector",examples::transform({{"selected_input",NumericLiteral{std::uint64_t{0}}},{"channels_per_stream",NumericLiteral{std::uint64_t{1}}}}));
        b.node(8).inputs.clear();b.node(8).outputs={{0,PortDirection::Output,b.output(1)}};
        b.connect(1,8);b.connect(1,8,0,1);b.derive(8);
    }
    b.chain(2,"FrameBuffer",selector?8:1,examples::transform({{"size",NumericLiteral{std::uint64_t(window)}},{"hop_samples",NumericLiteral{std::uint64_t(hop)}}}));
    auto input=NodeId{2};if(scalar){b.chain(5,"ScalarReduce",2);input=5;}
    b.chain(3,scalar?"NumberAccumulator":"Spectrogram",input,HistoryProcessingParameters{capacity,true});
    b.chain(4,"FrameStride",3,examples::transform({{"every_n",NumericLiteral{std::uint64_t{12}}},{"materialize",true}}));
    b.chain(9,"Splitter",3);return b.finish();
}
double coordinate(std::span<const std::byte> bytes,std::size_t i){
    std::uint64_t bits=0;for(std::size_t b=0;b<8;++b)bits|=std::uint64_t(std::to_integer<unsigned char>(bytes[i*8+b]))<<(b*8);
    return std::bit_cast<double>(bits);
}
struct Seen {
    std::uint64_t epoch=1,generation=1;std::int64_t origin=rate;std::size_t frames=0,history_rows=0,refreshes=0;float sample=1;bool known=true;
    void history(const NumericView& view,const FrameStamp& stamp,bool refresh){
        const auto published=refresh?1+12*refreshes:history_rows+1;
        const auto rows=std::min(published,capacity),first=published-rows;
        check(view.actual[0]==rows,"history contains only the current session rows");
        check(stamp.producer_epoch==epoch && stamp.generation==generation && stamp.epoch==epoch+100 && stamp.graph_revision==generation+900,"history session stamp");
        rhythm_frontend::SnapshotExtent extent;
        check(!known || (rhythm_snapshot_fixture::extent(view,{},extent) && extent.frames==rows),"shared vector/matrix snapshot time extent");
        for(std::size_t i=0;i<rows;++i){
            const double expected=double(origin)/rate+double(first+i)*hop/rate;
            check(!known || std::abs(coordinate(view.coordinates.axes[0],i)-expected)<1e-12,"uniform current-session time coordinates");
            float value=0;check(load_element(view,{0,i,0},value)==Status::ok && value==sample,"no payload from the previous session");
        }
        if(refresh)++refreshes;else ++history_rows;
    }
    void verify_packet(){
        check(history_rows==frames,"every completed window publishes exactly one History row before the packet terminal");
        check(refreshes==(frames+11)/12,"refresh cadence restarts at the session boundary");
    }
    static void output(void* user,const NumericPortFrameView& event){
        if(event.direction!=PortDirection::Output || event.identity.port || !event.frame.stamp.available)return;
        check(event.status==Status::ok,"available history output status");auto& s=*static_cast<Seen*>(user);
        if(event.identity.node==2)++s.frames;
        if(event.identity.node==3 || event.identity.node==4)s.history(std::get<NumericView>(event.frame.payload),event.frame.stamp,event.identity.node==4);
    }
};
struct Fixture {
    NumericProcessingGraph definition;NumericContract input;std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> state;
    Seen seen;std::array<float,4096> backing{};std::int64_t position=rate;std::uint64_t sequence=0;
    explicit Fixture(bool scalar,bool selector,bool known=true):definition(graph(scalar,selector,known)){
        seen.known=known;
        input=std::get<NumericContract>(definition.nodes.front().outputs[0].contract.view());
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,state)==Status::ok,"prepare history graph");
    }
    void feed(std::size_t count,bool discontinuity=false){
        backing.fill(seen.sample);const PlaneLayout plane{0,{sizeof(float),0}};FrameStamp stamp;
        stamp.sequence=++sequence;stamp.producer_epoch=seen.epoch;stamp.epoch=seen.epoch+100;stamp.generation=seen.generation;stamp.graph_revision=seen.generation+900;stamp.stream_id="history-source";
        stamp.timestamp_ticks=stamp.sample_begin=position;stamp.sample_count=count;stamp.has_sample_interval=true;stamp.discontinuity=discontinuity;
        const NumericView view{&input,std::as_bytes(std::span(backing)),{&plane,1},{count,1}};const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{stamp,view},*state,{}, {Seen::output,nullptr,nullptr,&seen});
        if(status!=Status::ok)std::fprintf(stderr,"ingress position=%lld count=%zu epoch=%llu status=%u\n",static_cast<long long>(position),count,static_cast<unsigned long long>(seen.epoch),unsigned(status));
        check(status==Status::ok,"process source packet");
        check(allocations==before,"boundary/refresh processing allocates no C++ memory");seen.verify_packet();position+=std::int64_t(count);
    }
    void stream(std::size_t samples,std::size_t packet){while(samples){const auto count=std::min(samples,packet);feed(count);samples-=count;}}
    void session(std::uint64_t epoch,std::uint64_t generation,std::int64_t origin){
        seen.epoch=epoch;seen.generation=generation;seen.origin=position=origin;seen.frames=seen.history_rows=seen.refreshes=0;seen.sample+=1;
    }
    void empty_history(){
        for(const auto id:{3,9}){
            DataFrameView frame;std::uint64_t filled=99,ordinal=99;
            check(plan->history(id,0,*state,frame,&filled,&ordinal)==(seen.known?Status::ok:Status::unavailable),"empty result availability follows known clock");
            check(filled==0 && ordinal==0 && std::get<NumericView>(frame.payload).actual[0]==0,"old rows invalidated before first complete new window");
            const auto& s=frame.stamp;
            check(s.producer_epoch==seen.epoch && s.generation==seen.generation && s.epoch==seen.epoch+100 && s.graph_revision==seen.generation+900,"empty query carries validated current session lineage through history and route");
            check(s.stream_id=="history-source" && s.available==seen.known && s.discontinuity,"empty session stream identity and availability");
            check(!s.sequence && !s.source_sequence && !s.timestamp_ticks && !s.has_sample_interval && !s.sample_begin && !s.sample_count && !s.latency_samples && s.latency_seconds==Ratio{0,1} && !s.frequency_dependent_latency,"empty query invents no row, interval or time");
        }
    }
};
void epoch_case(bool scalar,std::size_t packet,bool selector,bool known){
    Fixture f(scalar,selector,known);f.feed(97);f.empty_history();f.stream(19096-97,packet);check(f.seen.frames==26,"26 original rows reproduce the failing snapshot prefix");
    f.session(2,1,0);f.feed(97);f.empty_history();f.stream(16000-97,packet);
    check(f.seen.frames==20 && f.seen.refreshes==2,"epoch2 first and following refresh contain only new rows");
    f.stream(40000,packet);check(f.seen.frames>capacity,"new-session ring wraps without older epoch payload");
    f.session(2,2,2*rate);f.feed(97);f.empty_history();f.stream(16000-97,packet);
    check(f.seen.frames==20 && f.seen.refreshes==2,"generation boundary independently resets history and refresh");
    f.session(2,2,4*rate);f.feed(97,true);f.empty_history();f.stream(16000-97,packet);
    check(f.seen.frames==20 && f.seen.refreshes==2,"explicit PCM gap resets retained rows");
    (void)f.plan->clear_ingress(1,*f.state);f.empty_history();
    f.seen.frames=f.seen.history_rows=f.seen.refreshes=0;f.seen.origin=f.position;f.feed(97);f.empty_history();f.stream(16000-97,packet);
    check(f.seen.frames==20 && f.seen.refreshes==2,"explicit clear restarts first and subsequent refresh without older rows");
}
void snapshot_contracts(){
    NumericContract c;c.shape.rank=Rank::Vector;c.coordinates[0]={CoordinateMode::ExplicitFloat64LE,NumericUnit::Seconds};
    std::array<std::byte,24> bytes{};
    for(std::size_t i=0;i<3;++i){const auto bits=std::bit_cast<std::uint64_t>(double(i)/60);for(std::size_t b=0;b<8;++b)bytes[i*8+b]=std::byte((bits>>(8*b))&255);}
    NumericView view;view.contract=&c;view.actual={3,1};view.coordinates.axes[0]=bytes;rhythm_frontend::SnapshotExtent extent;
    check(rhythm_snapshot_fixture::extent(view,{},extent) && extent.frames==3,"valid explicit vector extent");
    for(std::size_t b=0;b<8;++b)bytes[8+b]=std::byte((UINT64_C(0x7ff8000000000000)>>(8*b))&255);
    check(!rhythm_snapshot_fixture::extent(view,{},extent) && extent.frames==0,"nonfinite middle coordinate rejected even with valid endpoints");
    view.actual[0]=0;check(!rhythm_snapshot_fixture::extent(view,{},extent) && extent.frames==0,"empty snapshot is not a numerical zero result");
}
}
void* operator new(std::size_t size){++allocations;if(auto* p=std::malloc(size?size:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t n){return ::operator new(n);}void operator delete[](void* p) noexcept {std::free(p);}void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(){snapshot_contracts();for(const auto packet:{97u,4096u})for(const bool scalar:{false,true})for(const bool selector:{false,true})for(const bool known:{false,true})epoch_case(scalar,packet,selector,known);
    std::puts("PASS history epoch: vector/scalar filled-only histories, 26 old rows -> new epoch, generation/gap, packet97/4096, first/subsequent refresh, ring wrap, no C++ allocations");}
