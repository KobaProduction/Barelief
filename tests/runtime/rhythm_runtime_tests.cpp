#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <domain/music/contracts.h>
#include <domain/music/rhythm_projection.h>
#include <dsp_kernels/controlled_accents.h>
#include <dsp_kernels/rhythm.h>
#include <signal_contracts/window_timing.h>
#include "../support/streaming_rhythm_evidence_fixture.h"
#include "../support/test_aligned_allocation.h"
#include "../../libs/dataflow_runtime/src/runtime_internal.h"
#include "../../libs/dataflow_runtime/src/operation_kernel_state.h"
#include "../../libs/dataflow_runtime/src/graph_tasks.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <source_location>
#include <cmath>
#include <type_traits>
#include <algorithm>
#include <limits>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <new>
#include <string>
#include <tuple>

namespace {bool count_native_allocations=false;std::size_t native_allocations=0;}
void* operator new(std::size_t size) {
    if(count_native_allocations)++native_allocations;
    if(auto* value=std::malloc(size?size:1))return value;
    std::abort();
}
void* operator new[](std::size_t size){return ::operator new(size);}
void operator delete(void* value) noexcept {std::free(value);}
void operator delete(void* value,std::size_t) noexcept {std::free(value);}
void operator delete[](void* value) noexcept {std::free(value);}
void operator delete[](void* value,std::size_t) noexcept {std::free(value);}
void* operator new(std::size_t size,std::align_val_t alignment) {
    if(count_native_allocations)++native_allocations;
    if(auto* value=test_allocation::allocate_aligned(size,std::size_t(alignment)))return value;
    std::abort();
}
void* operator new[](std::size_t size,std::align_val_t alignment){return ::operator new(size,alignment);}
void operator delete(void* value,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete(void* value,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete[](void* value,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete[](void* value,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}

namespace dataflow_runtime::detail {
// Test-only private inspection/fault injection, after a manual worker returns
// and before its owner acknowledgement. No production hot hook or public API.
struct StreamingRhythmTestAccess {
    static constexpr unsigned last_version_port=17; // Last native Matrix/history slot; layout fault still uses port19.
    static auto stamp_fields(const FrameStamp& stamp) {
        return std::tuple{stamp.sequence,stamp.generation,stamp.epoch,stamp.graph_revision,stamp.source_sequence,
            stamp.producer_epoch,stamp.timestamp_ticks,stamp.available,stamp.discontinuity,stamp.sample_begin,
            stamp.sample_count,stamp.latency_samples,stamp.has_sample_interval,stamp.latency_seconds,stamp.frequency_dependent_latency};
    }
    struct StampState {
        FrameStamp value;std::string stream;
        bool operator==(const StampState& other) const {return stamp_fields(value)==stamp_fields(other.value) && stream==other.stream;}
    };
    struct Snapshot {
        std::array<std::vector<std::byte>,20> live,capture;
        std::array<std::array<std::size_t,2>,20> live_actual{},capture_actual{};
        std::array<std::uint64_t,20> versions{};
        std::array<StampState,20> live_stamps,capture_stamps;
        std::array<bool,20> history_known{},history_dense{};
        std::array<std::size_t,20> history_stream_sizes{};
        StampState marker_stamp;bool marker=false;
        bool operator==(const Snapshot&) const=default;
    };
    static StampState saved_stamp(const FrameStamp& stamp) {
        StampState result;result.value=stamp;result.stream=stamp.stream_id;result.value.stream_id={};return result;
    }
    static bool matches_stamp(const FrameStamp& stamp,const StampState& saved,bool invalidate=false) {
        auto actual=stamp;auto expected=saved.value;
        if(invalidate)actual.available=expected.available=false;
        return stamp_fields(actual)==stamp_fields(expected) && stamp.stream_id==saved.stream;
    }
    static bool same_stamp(const FrameStamp& a,const FrameStamp& b) {
        return stamp_fields(a)==stamp_fields(b) && a.stream_id==b.stream_id;
    }
    static State& state(RuntimeContext& context,NodeId node=2) {
        const auto at=index(context.impl_->plan->impl_->nodes,node);
        if(at==absent)std::abort();return context.impl_->states[at];
    }
    static dsp_kernels::rhythm::Analyzer& analyzer(RuntimeContext& context,NodeId node=2) {
        return *std::get<PreparedOperationKernel>(state(context,node).kernel).value_->rhythm;
    }
    static PreparedOperationKernel& operation(RuntimeContext& context,NodeId node=2) {
        return std::get<PreparedOperationKernel>(state(context,node).kernel);
    }
    static OperationKernelState& kernel(RuntimeContext& context,NodeId node=2) {
        return *operation(context,node).value_;
    }
    static std::span<const float> materialized_input(RuntimeContext& context) {
        return std::get<PreparedOperationKernel>(state(context).kernel).value_->input;
    }
    static std::optional<std::size_t> computing_slot(RuntimeContext& context,NodeId node=2) {
        for(const auto& task:context.impl_->tasks->work_->tasks)
            if(task.nodes[task.node].node.id==node && task.phase==GraphTask::Phase::Computing)return task.slot;
        return {};
    }
    static std::size_t streaming_slot(RuntimeContext& context,NodeId node=2) {
        const auto slot=computing_slot(context,node);if(!slot)std::abort();return *slot;
    }
    static bool refused(RuntimeContext& context) {
        for(const auto& task:context.impl_->tasks->work_->tasks)
            if(task.nodes[task.node].node.id==2 && task.phase==GraphTask::Phase::Computing && task.streaming_receipt &&
                task.streaming_receipt->header.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate)return true;
        return false;
    }
    static const GraphTaskOutput& output(const GraphTask& task,unsigned port) {
        const auto found=std::find_if(task.outputs.begin(),task.outputs.end(),[port](const auto& value){return value.port==port;});
        if(found==task.outputs.end())std::abort();return *found;
    }
    static const GraphTask& receipt_task(RuntimeContext& context,const StreamingPublicationReceipt& receipt) {
        for(const auto& task:context.impl_->tasks->work_->tasks)
            if(task.streaming_receipt && task.streaming_receipt->header==receipt.header)return task;
        std::abort();
    }
    static std::array<std::uint64_t,20> versions(RuntimeContext& context) {
        std::array<std::uint64_t,20> result;const auto& source=state(context).history_versions;
        if(source.size()!=20)std::abort();std::copy(source.begin(),source.end(),result.begin());return result;
    }
    static void snapshot_live_port(Snapshot& result,const State& live,unsigned port) {
        const auto payload=live.numeric_outputs[port].storage();result.live[port].assign(payload.begin(),payload.end());
        result.live_actual[port]=live.numeric_outputs[port].actual;result.live_stamps[port]=saved_stamp(live.numeric_frames[port].stamp);
        result.history_known[port]=live.history_sources[port].known;result.history_dense[port]=live.history_sources[port].dense;
        result.history_stream_sizes[port]=live.history_stream_sizes[port];
    }
    static Snapshot public_snapshot(RuntimeContext& context) {
        Snapshot result;const auto& live=state(context);result.versions=versions(context);
        result.marker=live.numeric_marker;result.marker_stamp=saved_stamp(live.numeric_stamp);
        for(unsigned port=0;port<20;++port)snapshot_live_port(result,live,port);
        return result;
    }
    static void snapshot_capture_port(Snapshot& result,const GraphTask& task,unsigned port) {
        const auto& frame=output(task,port).frame;const auto payload=frame.storage_.storage();
        result.capture[port].assign(payload.begin(),payload.end());result.capture_stamps[port]=saved_stamp(frame.frame_.stamp);
        if(const auto* view=std::get_if<signal_contracts::NumericView>(&frame.frame_.payload))result.capture_actual[port]=view->actual;
    }
    static Snapshot snapshot(RuntimeContext& context,std::size_t slot) {
        auto result=public_snapshot(context);const auto& task=context.impl_->tasks->work_->tasks[slot];
        for(unsigned port=0;port<20;++port)snapshot_capture_port(result,task,port);
        return result;
    }
    static bool live_port_matches(const State& live,const Snapshot& expected,unsigned port,bool invalidate) {
        return std::ranges::equal(live.numeric_outputs[port].storage(),expected.live[port]) &&
            live.numeric_outputs[port].actual==expected.live_actual[port] &&
            matches_stamp(live.numeric_frames[port].stamp,expected.live_stamps[port],invalidate) &&
            live.history_sources[port].known==(invalidate?false:expected.history_known[port]) &&
            live.history_sources[port].dense==(invalidate?false:expected.history_dense[port]) &&
            live.history_stream_sizes[port]==(invalidate?0:expected.history_stream_sizes[port]);
    }
    static bool capture_port_matches(const GraphTask& task,const Snapshot& expected,unsigned port) {
        const auto& frame=output(task,port).frame;const auto* view=std::get_if<NumericView>(&frame.frame_.payload);
        return std::ranges::equal(frame.storage_.storage(),expected.capture[port]) &&
            view && view->actual==expected.capture_actual[port] && matches_stamp(frame.frame_.stamp,expected.capture_stamps[port]);
    }
    static bool public_targets_match(RuntimeContext& context,const Snapshot& expected,bool invalidate) {
        const auto& live=state(context);
        if(versions(context)!=expected.versions || !matches_stamp(live.numeric_stamp,expected.marker_stamp,invalidate))return false;
        if(live.numeric_marker!=(invalidate?false:expected.marker))return false;
        for(unsigned port=0;port<20;++port)if(!live_port_matches(live,expected,port,invalidate))return false;
        return true;
    }
    static bool same_storage(const Snapshot& a,const Snapshot& b) {
        return a.live==b.live && a.capture==b.capture && a.live_actual==b.live_actual && a.capture_actual==b.capture_actual && a.versions==b.versions;
    }
    static bool failed_targets_match(RuntimeContext& context,const StreamingPublicationReceipt& receipt,const Snapshot& expected) {
        const auto& task=receipt_task(context,receipt);
        const bool invalidate=receipt.header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss;
        if(!public_targets_match(context,expected,invalidate))return false;
        for(unsigned port=0;port<20;++port)if(!capture_port_matches(task,expected,port))return false;
        return true;
    }
    static bool outer_matches(const FrameStamp& stamp,const StreamingOuterIdentity& outer) {
        return stamp.epoch==outer.frame_epoch && stamp.producer_epoch==outer.frame_producer_epoch &&
            stamp.generation==outer.frame_generation && stamp.graph_revision==outer.frame_graph_revision &&
            stamp.sequence==outer.frame_sequence && stamp.source_sequence==outer.frame_source_sequence;
    }
    static bool same_values(const NumericView& a,const NumericView& b) {
        if(!a.contract || !b.contract || a.contract->dtype!=b.contract->dtype || a.actual!=b.actual || a.planes.size()!=b.planes.size())return false;
        for(std::size_t plane=0;plane<a.planes.size();++plane)
            for(std::size_t row=0;row<a.actual[0];++row)for(std::size_t column=0;column<a.actual[1];++column){
                std::uint64_t left=0,right=0;
                if(load_bits(a,{plane,row,column},a.contract->dtype,left)!=Status::ok ||
                    load_bits(b,{plane,row,column},b.contract->dtype,right)!=Status::ok || left!=right)return false;
            }
        return true;
    }
    static bool coherent_port(const State& live,const GraphTask& task,const StreamingOuterIdentity& outer,unsigned port) {
        const auto& captured=output(task,port).frame;const auto& a=live.numeric_frames[port];const auto& b=captured.frame_;
        if(!same_stamp(a.stamp,b.stamp) || !outer_matches(a.stamp,outer))return false;
        const auto* left=std::get_if<NumericView>(&a.payload);const auto* right=std::get_if<NumericView>(&b.payload);
        if(!left || !right || left->actual!=right->actual || live.numeric_outputs[port].actual!=left->actual)return false;
        if(!a.stamp.available)return left->storage.empty() && right->storage.empty();
        if((!left->storage.empty() && left->storage.data()!=live.numeric_outputs[port].storage().data()) ||
            (!right->storage.empty() && right->storage.data()!=captured.storage_.storage().data()))return false;
        return same_values(*left,*right);
    }
    static bool diagnostic_key(const State& live,const StreamingOutcomeHeader& header) {
        const auto* view=std::get_if<NumericView>(&live.numeric_frames[18].payload);if(!view || !live.numeric_frames[18].stamp.available)return false;
        const std::array expected{header.prepared_context_generation,header.producer_invocation,header.analysis_version,header.kernel_profile};
        for(unsigned index=0;index<4;++index){
            std::uint64_t value=0;if(load_element(*view,{0,index+15,0},value)!=Status::ok || value!=expected[index])return false;
        }
        std::uint64_t kind=0,schema=0,presence=0;
        return load_element(*view,{0,13,0},kind)==Status::ok && kind==2 &&
            load_element(*view,{0,14,0},schema)==Status::ok && schema==2 &&
            load_element(*view,{0,19,0},presence)==Status::ok && (presence&15)==15;
    }
    static bool coherent_cohort(RuntimeContext& context,const StreamingPublicationReceipt& receipt) {
        const auto& live=state(context);const auto& task=receipt_task(context,receipt);
        if(!task.streaming_publications_committed || task.output_count!=20 || !live.numeric_marker)return false;
        for(unsigned port=0;port<20;++port)if(!coherent_port(live,task,receipt.outer,port))return false;
        return receipt.header.disposition!=StreamingOutcomeDisposition::Issued || diagnostic_key(live,receipt.header);
    }
    static bool invalidated(RuntimeContext& context) {
        const auto& value=state(context);
        return !value.numeric_marker && std::ranges::all_of(value.numeric_frames,[](const auto& frame){return !frame.stamp.available;}) &&
            std::ranges::none_of(value.history_sources,[](const auto& history){return history.known;});
    }
    static dsp_kernels::rhythm::StageReceipt clock_fence(RuntimeContext& context){return context.impl_->tasks->streaming_clock_fence_;}
    static void last_version(RuntimeContext& context,std::uint64_t value){state(context).history_versions[last_version_port]=value;}
    static void last_layout(RuntimeContext& context){state(context).numeric_outputs[19].bytes.resize(1);}
    static void retire(RuntimeContext& context){context.impl_->tasks->retire_streaming_context();}
    static void invocation(RuntimeContext& context,std::uint64_t value){context.impl_->tasks->invocation_=value;}
    static std::optional<std::uint64_t> generation(RuntimeContext& context){return context.impl_->tasks->streaming_context_generation_;}
};
}

namespace {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;
constexpr FrameLimits frames{1,65536,1048576,65536,1024,65536};
constexpr ProcessingAdmissionLimits limits{64,128,20,32,1048576,4194304,frames};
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
    std::array<float,rhythm_scalar_output_count> values{};
    std::array<bool,rhythm_scalar_output_count> available{};
    static void receive(void* user,const NumericPortFrameView& event) {
        if(event.identity.node!=2 || event.direction!=PortDirection::Output)return;
        auto& self=*static_cast<Observation*>(user);const auto port=event.identity.port;
        check(port<rhythm_output_count);check(event.status==Status::ok || event.status==Status::unavailable);
        check(validate_view(event.frame,frames)==event.status);
        if(port>=rhythm_scalar_output_count)return;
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
struct ProjectionStorage {
    std::array<const void*,rhythm_projection::output_count> identities{};
    std::array<std::size_t,rhythm_projection::output_count> bytes{};
    static void receive(void* user,const NumericBufferAllocation& allocation) {
        if(allocation.node!=2 || allocation.port<rhythm_projection::first_port || allocation.role!="output-bytes")return;
        auto& self=*static_cast<ProjectionStorage*>(user);
        const auto index=allocation.port-rhythm_projection::first_port;
        check(index<self.bytes.size() && allocation.owned && allocation.storage_identity);
        self.identities[index]=allocation.storage_identity;self.bytes[index]=allocation.bytes;
    }
    void verify() const {
        constexpr std::array<std::size_t,8> minimum{1008,3024,16384,2048,208,144,760,48};
        std::size_t total=0;
        for(std::size_t i=0;i<bytes.size();++i){
            check(identities[i] && bytes[i]>=minimum[i]);total+=bytes[i];
            for(std::size_t j=0;j<i;++j)check(identities[i]!=identities[j]);
        }
        check(total>=rhythm_projection::maximum_payload_bytes);
        std::printf("rhythm projection unconnected prepared output capacity=%zu bytes\n",total);
    }
};
void projection_storage_is_admitted_when_unconnected() {
    Fixture full;auto definition=graph();definition.nodes.pop_back();definition.edges.pop_back();
    std::shared_ptr<const PreparedGraph> base;std::unique_ptr<RuntimeContext> base_context;
    check(PreparedGraph::prepare_numeric(definition,profile(),base,base_context)==Status::ok);
    const auto admission=full.plan->numeric_admission(),baseline=base->numeric_admission();
    check(admission && baseline);
    check(admission->resources.payload_bytes>=baseline->resources.payload_bytes+rhythm_projection::maximum_payload_bytes);
    check(full.plan->memory_requirements().buffer_bytes>=base->memory_requirements().buffer_bytes+rhythm_projection::maximum_payload_bytes);
    ProjectionStorage storage;full.plan->inspect_numeric_buffers(*full.context,ProjectionStorage::receive,&storage);storage.verify();
    auto p=profile();p.resources.maximum.payload_bytes=admission->resources.payload_bytes-1;
    auto preserved=base;auto* preserved_context=base_context.get();
    check(PreparedGraph::prepare_numeric(full.definition,p,base,base_context)!=Status::ok);
    check(base==preserved && base_context.get()==preserved_context);
    p=profile();p.resources.max_peak_bytes=admission->peak_bytes-1;
    check(PreparedGraph::prepare_numeric(full.definition,p,base,base_context)!=Status::ok);
    check(base==preserved && base_context.get()==preserved_context);
    const auto memory=full.plan->memory_requirements();
    std::printf("rhythm projection graph state=%zu buffers=%zu scratch=%zu admitted_peak=%zu; query is not process peak RAM\n",memory.state_bytes,memory.buffer_bytes,memory.scratch_bytes,admission->peak_bytes);
}
void cadence_parameters(ConfiguredProcessingNode& node,std::uint64_t window=4096,std::uint64_t hop=600) {
    auto& fields=std::get<TransformProcessingParameters>(node.parameters).values;
    std::erase_if(fields,[](const auto& field){return field.key=="sample_rate" || field.key=="feature_window_samples" || field.key=="feature_hop_samples";});
    fields.push_back({"sample_rate",NumericLiteral{std::uint64_t{36000}}});
    fields.push_back({"feature_window_samples",NumericLiteral{window}});
    fields.push_back({"feature_hop_samples",NumericLiteral{hop}});
}
double configured_number(const ConfiguredProcessingNode& node,std::string_view key) {
    const ResolvedProcessingNode resolved{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,
        node.inputs,node.outputs,&node.parameters,node.enabled};
    ProcessingParameterView value;
    check(resolve_processing_parameter(resolved,key,value)==Status::ok);
    const auto* literal=std::get_if<NumericLiteral>(&value);check(literal);
    return std::visit([](auto number){return double(number);},*literal);
}
void check_verified_configuration(const ConfiguredProcessingNode& node) {
    check(configured_number(node,"sample_rate")==36000);
    check(configured_number(node,"feature_window_samples")==4096);
    check(configured_number(node,"feature_hop_samples")==600);
}
void factory_defaults_require_explicit_cadence() {
    auto node=analyzer_node();
    const auto default_window=configured_number(node,"feature_window_samples");
    const auto default_hop=configured_number(node,"feature_hop_samples");
    check(default_window==0 && default_hop==0);
    cadence_parameters(node);check_verified_configuration(node);
    std::printf("rhythm factory effective N=%.0f H=%.0f; explicit fixture Fs=%.0f N=%.0f H=%.0f\n",
        default_window,default_hop,configured_number(node,"sample_rate"),
        configured_number(node,"feature_window_samples"),configured_number(node,"feature_hop_samples"));
}
NumericProcessingGraph verified_graph(bool history) {
    auto result=graph();auto& source=result.nodes[0];auto& analyzer=result.nodes[2];
    cadence_parameters(analyzer);
    auto input=std::get<NumericContract>(source.outputs[0].contract.view());
    input.clock.sample_rate=36000;input.clock.tick_seconds={1,36000};
    check(own_processing_contract(input,frames,65536,source.outputs[0].contract)==Status::ok);
    // Reacquire borrowed metadata after replacing its source snapshot owner.
    if(history) {
        check(configure_processing_input(result.nodes[1],source.outputs[0].contract.view(),limits));
        check(configure_processing_input(analyzer,result.nodes[1].outputs[0].contract.view(),limits));
    } else {
        check(configure_processing_input(analyzer,source.outputs[0].contract.view(),limits));
        result.nodes.erase(result.nodes.begin()+1);result.edges={{1,2,0,0}};
    }
    check(same_contract(result.nodes[0].outputs[0].contract.view(),result.nodes[1].inputs[0].contract.view()));
    return result;
}
struct StreamingProjection {
    static constexpr std::array<std::size_t,8> offsets{0,126,504,2552,2808,2834,2852,2947};
    std::array<std::uint64_t,2953> bits{};
    std::array<std::array<std::size_t,2>,8> shapes{};
    std::uint8_t observed_mask=0,error_mask=0;
    static void receive(void* user,const NumericPortFrameView& event) {
        if(event.identity.node!=2 || event.direction!=PortDirection::Output || event.identity.port<12)return;
        auto& self=*static_cast<StreamingProjection*>(user);
        const auto index=std::size_t(event.identity.port-12);
        check(index<8 && !(self.observed_mask&(1u<<index)));
        self.observed_mask|=std::uint8_t(1u<<index);
        const auto& view=std::get<NumericView>(event.frame.payload);
        if(event.status!=Status::ok) {
            check(event.status==Status::invalid_argument && !event.frame.stamp.available && view.storage.empty());
            self.error_mask|=std::uint8_t(1u<<index);return;
        }
        check(event.frame.stamp.available);
        self.shapes[index]=view.actual;
        const auto& layout=rhythm_projection::layouts[index];
        for(std::size_t row=0;row<view.actual[0];++row)for(std::size_t column=0;column<layout.columns;++column)
            check(load_bits(view,{0,row,column},layout.dtype,self.bits[offsets[index]+row*layout.columns+column])==Status::ok);
    }
    std::uint64_t diagnostic(std::size_t index) const {return bits[offsets[6]+index];}
    bool operator==(const StreamingProjection&) const=default;
};
void report_postfailure_resolution(const NumericProcessingGraph& definition,const NumericRuntimeProfile& settings) {
    const auto& provider=settings.preparation_values;
    if(provider.context || provider.resolve || provider.resolve_vector){
        std::fprintf(stderr,"postFailure structural resolution skipped: external preparation provider is not empty\n");return;
    }
    const graph_core::NumericRuntimeLimits limits{settings.admission,settings.resources,{}};
    graph_core::ProcessingPreparationDefinition resolved;
    const auto result=graph_core::resolve_processing_graph(definition,limits,resolved);
    const auto& diagnostic=result.numeric_validation;
    std::fprintf(stderr,"postFailure structural resolution (not original prepare moment): status=%u error=%u node=%lld port=%u reason=%u edgeKnown=%u edge=%zu parameter=%.*s\n",
        unsigned(result.status),unsigned(diagnostic.error),static_cast<long long>(diagnostic.node),unsigned(diagnostic.port),
        unsigned(diagnostic.reason),unsigned(diagnostic.edge.has_value()),diagnostic.edge.value_or(0),
        int(diagnostic.parameter.size()),diagnostic.parameter.empty()?"":diagnostic.parameter.data());
}

void report_verified_prepare(Status status,const ConfiguredProcessingNode& node,const NumericContract& source,
    const NumericRuntimeProfile& settings,bool history,std::source_location caller,const NumericProcessingGraph& definition) {
    std::fprintf(stderr,"verified prepare status=%u history=%u caller=%s:%u %s\n",
        unsigned(status),unsigned(history),caller.file_name(),caller.line(),caller.function_name());
    std::fprintf(stderr,"configured Fs=%.17g fps=%.17g N=%.17g H=%.17g bins=%.17g budget=%.17g inputs=%zu outputs=%zu\n",
        configured_number(node,"sample_rate"),configured_number(node,"feature_rate_fps"),
        configured_number(node,"feature_window_samples"),configured_number(node,"feature_hop_samples"),
        configured_number(node,"feature_bins"),configured_number(node,"budget_ops"),node.inputs.size(),node.outputs.size());
    std::fprintf(stderr,"source Fs=%llu ticks=%lld/%llu dtype=%u rank=%u; profile ports=%zu peak=%zu music=%u history=%u\n",
        static_cast<unsigned long long>(source.clock.sample_rate),static_cast<long long>(source.clock.tick_seconds.numerator),
        static_cast<unsigned long long>(source.clock.tick_seconds.denominator),unsigned(source.dtype),unsigned(source.shape.rank),
        settings.admission.max_ports_per_node,settings.resources.max_peak_bytes,unsigned(settings.music_enabled),unsigned(settings.history_enabled));
    report_postfailure_resolution(definition,settings);
}

struct VerifiedFixture {
    NumericProcessingGraph definition;
    NumericContract source;
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    StreamingProjection projection;
    std::array<float,64> features{};
    PlaneLayout plane{0,{sizeof(float),0}};
    explicit VerifiedFixture(bool history=false,std::source_location caller=std::source_location::current()):definition(verified_graph(history)),
        source(std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view())) {
        const auto configured=std::find_if(definition.nodes.begin(),definition.nodes.end(),[](const auto& node){return node.id==2;});
        check(configured!=definition.nodes.end());check_verified_configuration(*configured);
        const auto settings=profile();
        const auto status=PreparedGraph::prepare_numeric(definition,settings,plan,context);
        if(status!=Status::ok)report_verified_prepare(status,*configured,source,settings,history,caller,definition);
        check(status==Status::ok);
        const auto* prepared=plan->numeric_definition();check(prepared);
        const auto actual=std::find_if(prepared->nodes.begin(),prepared->nodes.end(),[](const auto& node){return node.id==2;});
        check(actual!=prepared->nodes.end());check_verified_configuration(*actual);
    }
    Status step(std::uint64_t sequence,std::int64_t begin,bool gap=false,bool interval=true,std::uint64_t count=4096,
                std::uint64_t epoch=1) {
        const NumericView view{&source,std::as_bytes(std::span{features}),{&plane,1},{64,1}};
        FrameStamp stamp;stamp.sequence=sequence;stamp.epoch=epoch;stamp.producer_epoch=epoch;
        stamp.timestamp_ticks=stamp.sample_begin=begin;stamp.sample_count=count;stamp.has_sample_interval=interval;
        stamp.discontinuity=gap;
        projection={};
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{}, {StreamingProjection::receive,nullptr,nullptr,&projection});
        if(status==Status::ok)check(projection.observed_mask==255 && projection.error_mask==0);
        return status;
    }
};
void direct_features_equal_meaningful_history() {
    VerifiedFixture direct(false),history(true);
    for(unsigned frame=0;frame<240;++frame) {
        direct.features.fill(frame%30==0?.75f:.0005f);history.features=direct.features;
        check(direct.step(frame+1,std::int64_t(frame)*600)==Status::ok);
        check(history.step(frame+1,std::int64_t(frame)*600)==Status::ok);
        check(direct.projection==history.projection);
    }
    check(direct.projection.diagnostic(0)==240);
    DataFrameView retained;std::uint64_t filled=0;
    check(history.plan->history(3,0,*history.context,retained,&filled)==Status::ok && filled==240);
    float latest=0;check(load_element(std::get<NumericView>(retained.payload),{0,511,0},latest)==Status::ok);
    check(latest==history.features[0]);
}
void verified_interval_refusal_and_runtime_recovery() {
    // Pure-kernel refusal atomicity has its own test. An accepted source frame
    // keeps its provider sequence even if the downstream operation rejects it;
    // failed nonstaged tasks clear the affected node before fresh warmup.
    for(unsigned which=0;which<4;++which) {
        VerifiedFixture fixture;
        check(fixture.step(1,0)==Status::ok && fixture.projection.diagnostic(0)==1);
        if(which==2)fixture.features[0]=std::numeric_limits<float>::quiet_NaN();
        if(which==3)fixture.features[0]=-.1f;
        const auto refused=fixture.step(2,600,false,which!=0,which==1?4095:4096);
        if(refused!=Status::invalid_argument)std::fprintf(stderr,"rhythm invalid case=%u status=%u observed=%u errors=%u\n",
            which,unsigned(refused),unsigned(fixture.projection.observed_mask),unsigned(fixture.projection.error_mask));
        check(refused==Status::invalid_argument);
        check(fixture.projection.observed_mask==255 && fixture.projection.error_mask==255);
        fixture.features[0]=0;
        check(fixture.step(2,600)==Status::invalid_argument && fixture.projection.observed_mask==0);
        check(fixture.step(3,1200)==Status::ok);
        check(fixture.projection.diagnostic(0)==1 && fixture.projection.diagnostic(8)==0);
        check(fixture.step(4,1800)==Status::ok);
        check(fixture.projection.diagnostic(0)==2 && fixture.projection.diagnostic(8)==0);
    }
}
void exact_hop_and_explicit_gap_restart_warmup() {
    VerifiedFixture fixture;
    check(fixture.step(1,0,true)==Status::ok && fixture.projection.diagnostic(8)==0);
    check(fixture.step(2,600)==Status::ok && fixture.projection.diagnostic(0)==2);
    check(fixture.step(3,1800)==Status::ok);
    check(fixture.projection.diagnostic(8)==3 && fixture.projection.diagnostic(0)==1);
    check(fixture.step(4,2400)==Status::ok && fixture.projection.diagnostic(0)==2);
    // An explicit SOURCE boundary clears descendants before the kernel sees
    // the frame. Its reset diagnostic therefore describes fresh startup.
    check(fixture.step(5,3000,true)==Status::ok);
    check(fixture.projection.diagnostic(8)==0 && fixture.projection.diagnostic(0)==1);
    check(fixture.projection.diagnostic(1)==0 && fixture.projection.diagnostic(11)==0 && fixture.projection.diagnostic(12)==0);
    check(fixture.step(6,3600,true,true,4096,2)==Status::ok);
    check(fixture.projection.diagnostic(8)==0 && fixture.projection.diagnostic(0)==1);
    check(fixture.projection.diagnostic(1)==0 && fixture.projection.diagnostic(11)==0 && fixture.projection.diagnostic(12)==0);
    check(fixture.step(7,4200,false,true,4096,2)==Status::ok);
    check(fixture.projection.diagnostic(8)==0 && fixture.projection.diagnostic(0)==2);
}
void verified_sample_index_never_roundtrips_through_double() {
    VerifiedFixture fixture;
    constexpr std::int64_t first=INT64_C(9007199254740993);
    check(fixture.step(1,first)==Status::ok);
    check(fixture.step(2,first+600)==Status::ok);
    check(fixture.projection.diagnostic(8)==0 && fixture.projection.diagnostic(0)==2);
    check(fixture.step(3,first+1201)==Status::ok);
    check(fixture.projection.diagnostic(8)==3 && fixture.projection.diagnostic(0)==1);
}
void verified_cadence_is_explicit_prepare_configuration() {
    for(const auto pair:std::array{std::pair{4096u,0u},std::pair{0u,600u},std::pair{500u,600u},std::pair{4096u,601u}}) {
        auto definition=verified_graph(false);cadence_parameters(definition.nodes[1],pair.first,pair.second);
        std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)!=Status::ok);
    }
    auto definition=verified_graph(false);cadence_parameters(definition.nodes[1],0,0);
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
    auto input=std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view());
    std::array<OwnedProcessingContract,rhythm_output_count> outputs;
    input.coordinates[0].mode=CoordinateMode::Regular;
    check(rhythm_output_contracts(definition.nodes[1],input,outputs)!=Status::ok);
}
namespace r=dsp_kernels::rhythm;
using StreamingAccess=dataflow_runtime::detail::StreamingRhythmTestAccess;
NumericProcessingGraph policy_graph(std::string mode,std::uint64_t budget,std::uint64_t period) {
    auto definition=verified_graph(false);
    auto& fields=std::get<TransformProcessingParameters>(definition.nodes[1].parameters).values;
    std::erase_if(fields,[](const auto& value){return value.key=="tempo_refinement" || value.key=="budget_ops" || value.key=="refinement_period_frames";});
    fields.push_back({"tempo_refinement",std::move(mode)});fields.push_back({"budget_ops",NumericLiteral{budget}});
    fields.push_back({"refinement_period_frames",NumericLiteral{period}});return definition;
}
void retired_rhythm_settings_are_rejected() {
    using Setting=std::pair<std::string_view,std::string_view>;
    const auto accepted=policy_graph("refine-when-needed",30000,1);
    for(const auto& [key,value]:std::array{Setting{"mode","gated"},Setting{"pcm_energy_policy","fixed"},
            Setting{"pcm_energy_source_node","17"},Setting{"tempo_refinement","fixed-light"},
            Setting{"tempo_refinement","fixed-full"},Setting{"tempo_refinement","gated"},
            Setting{"beat_phase_update","fixed"},Setting{"beat_phase_update","managed"}}){
        auto candidate=accepted;
        auto& parameters=std::get<TransformProcessingParameters>(candidate.nodes.back().parameters).values;
        std::erase_if(parameters,[&](const auto& parameter){return parameter.key==key;});
        parameters.push_back({std::string(key),std::string(value)});
        std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
        check(PreparedGraph::prepare_numeric(candidate,profile(),plan,context)!=Status::ok);
    }
}
void configured_policy_reaches_prepared_analyzer() {
    struct Case {const char* name;r::TempoRefinementMode mode;unsigned budget,period;};
    const std::array cases{Case{"refine-when-needed",r::TempoRefinementMode::RefineWhenNeeded,30000,2},
        Case{"refine-when-ready",r::TempoRefinementMode::RefineWhenReady,15000,1},Case{"preliminary-only",r::TempoRefinementMode::PreliminaryOnly,0,1}};
    for(const auto item:cases){
        auto definition=policy_graph(item.name,item.budget,item.period);
        std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
        r::Config expected;expected.feature_hop_samples=600;
        expected.default_budget_ops=item.budget;expected.refinement_period_frames=item.period;
        r::Analyzer matching;check(matching.prepare(expected,item.mode));
        check(matching.copy_state_from(StreamingAccess::analyzer(*context)));
        ++expected.default_budget_ops;r::Analyzer different;check(different.prepare(expected,item.mode));
        check(!different.copy_state_from(StreamingAccess::analyzer(*context)));
    }
}
struct ManualNativeExecutor final:ReadyTaskExecutor {
    void ready(ReadyTaskQueue&) noexcept override {}
    void completed() noexcept override {}
};
struct StreamingClock {
    std::atomic<std::uint64_t> calls{0},reverse_at{0},now{UINT64_C(100000000000)};
    std::atomic<std::uint32_t> flags{7};
    std::array<std::uint64_t,8> scheduled{};
    std::uint64_t schedule_begin=0;std::size_t schedule_count=0;
    std::int64_t sample_origin=0;double source_origin=0;
    RuntimeContext* input_probe=nullptr;float expected_input=0;std::atomic_bool copied_input_seen=false;
    struct Root {std::uint64_t ticket=0,end=0,offer=0;std::uint32_t flags=0;};
    std::array<Root,4> roots{};
    std::uint64_t reading(std::uint64_t call) const noexcept {
        if(schedule_begin && call>=schedule_begin && call-schedule_begin<schedule_count)return scheduled[call-schedule_begin];
        return now.load();
    }
    // Configured between manual execution turns, never during a sample call.
    void schedule(std::span<const std::uint64_t> values) {
        check(values.size()<=scheduled.size());std::copy(values.begin(),values.end(),scheduled.begin());
        schedule_count=values.size();schedule_begin=calls.load()+1;
        if(!values.empty())now=values.back();
    }
    static r::ClockReading sample(const void* raw) noexcept {
        auto& self=*const_cast<StreamingClock*>(static_cast<const StreamingClock*>(raw));
        const auto call=self.calls.fetch_add(1)+1;
        if(call==2 && self.input_probe){
            const auto values=StreamingAccess::materialized_input(*self.input_probe);
            check(values.size()==64 && std::ranges::all_of(values,[&](auto value){return value==self.expected_input;}));
            check(StreamingAccess::analyzer(*self.input_probe).analysis_version()==0);self.copied_input_seen=true;
        }
        return {self.reading(call)-(call==self.reverse_at.load()?1:0),1,self.flags.load(),0};
    }
    static bool dependency(const void* raw,std::uint64_t context,std::uint64_t ticket,const FrameStamp&,r::DependencyTiming& value) noexcept {
        const auto& self=*static_cast<const StreamingClock*>(raw);
        for(const auto& root:self.roots)if(root.ticket==ticket){value={context,ticket,root.end,root.offer,root.flags==7?127U:7U,0,1};return true;}
        return false;
    }
    void accept(std::uint64_t ticket,const FrameStamp& stamp,r::ClockReading offer) {
        const auto free=std::find_if(roots.begin(),roots.end(),[](const auto& root){return !root.ticket;});check(free!=roots.end());
        *free={ticket,std::uint64_t(stamp.sample_begin)+stamp.sample_count,offer.ns,offer.flags};
    }
    void terminal(std::uint64_t ticket) {
        const auto root=std::find_if(roots.begin(),roots.end(),[ticket](const auto& value){return value.ticket==ticket;});
        check(root!=roots.end());*root={};
    }
};
bool streaming_dense_output(unsigned port) {
    return port>=rhythm_projection::first_port && port<rhythm_projection::first_port+rhythm_projection::output_count &&
        rhythm_projection::layouts[port-rhythm_projection::first_port].rank==Rank::Matrix;
}
// Streaming dense credits are reserved before G for either issued disposition.
// These history-cache revisions are distinct from the receipt K/version.
std::array<std::uint64_t,20> expected_streaming_history_versions(const StreamingAccess::Snapshot& before,
    StreamingOutcomeDisposition disposition) {
    auto expected=before.versions;
    if(disposition!=StreamingOutcomeDisposition::Issued && disposition!=StreamingOutcomeDisposition::IssuedUnavailable)return expected;
    for(unsigned port=0;port<20;++port){
        if(!before.history_known[port] && !before.history_dense[port] && !streaming_dense_output(port))continue;
        check(expected[port]!=UINT64_MAX);++expected[port];
    }
    return expected;
}
void check_streaming_history_versions(const std::array<std::uint64_t,20>& actual,const std::array<std::uint64_t,20>& expected) {
    for(unsigned port=0;port<20;++port){
        const bool same=actual[port]==expected[port];
        if(!same)std::fprintf(stderr,"streaming history version port%u expected%llu actual%llu\n",port,
            static_cast<unsigned long long>(expected[port]),static_cast<unsigned long long>(actual[port]));
        check(same);
    }
}

struct CorrectedCapture {
    const PreparedGraph* plan=nullptr;RuntimeContext* context=nullptr;const RuntimeContext* other=nullptr;StreamingClock* clock=nullptr;
    DeliveryStamp delivery{31,37};bool allow_control=false,failure_targets_checked=false;
    std::uint32_t ports=0,available=0;unsigned failures=0,terminals=0,downstream_outputs=0,stale_rejections=0;
    std::array<std::optional<StreamingPublicationReceipt>,20> receipts;
    std::optional<StreamingPublicationReceipt> failure;
    graph_core::frames::PublicationToken token;
    std::optional<graph_core::frames::PublicationToken> stale_token;
    std::optional<std::size_t> published_slot;
    const StreamingAccess::Snapshot* before_ack=nullptr;
    const StreamingAccess::Snapshot* before_failure=nullptr;
    std::optional<std::array<std::uint64_t,20>> finalized_versions;
    std::uint64_t owner_ns=0;
    void reject_stale(const graph_core::frames::PublicationToken& current) {
        if(stale_token){check(!context->streaming_publication_receipt(*stale_token));++stale_rejections;}
        if(other)check(!other->streaming_publication_receipt(current));
    }
    void first_callback(const StreamingPublicationReceipt& receipt) {
        check(receipt.outer.analyzer_node_id==2);
        check(StreamingAccess::coherent_cohort(*context,receipt));
        published_slot=StreamingAccess::receipt_task(*context,receipt).slot;
        const auto versions=StreamingAccess::versions(*context);finalized_versions=versions;
        if(before_ack)check_streaming_history_versions(versions,expected_streaming_history_versions(*before_ack,receipt.header.disposition));
    }
    void record(const NumericPortFrameView& event,const StreamingPublicationReceipt& receipt) {
        check(event.identity.port<20 && !(ports&(1U<<event.identity.port)));
        ports|=1U<<event.identity.port;if(event.frame.stamp.available)available|=1U<<event.identity.port;
        receipts[event.identity.port]=receipt;token=event.publication;
        if(event.identity.port==18 && event.frame.stamp.available)
            check(load_element(std::get<NumericView>(event.frame.payload),{0,24,0},owner_ns)==Status::ok);
    }
    void observe_other(const NumericPortFrameView& event) {
        check(!context->streaming_publication_receipt(event.publication));
        if(event.identity.node==5)++downstream_outputs;
    }
    bool control(const NumericPortFrameView& event) {
        if(event.streaming_control==StreamingControlDisposition::None)return false;
        check(allow_control && !context->streaming_publication_receipt(event.publication));
        ports|=1U<<event.identity.port;return true;
    }
    void verify_callback(const graph_core::frames::PublicationToken& current) {
        reject_stale(current);auto wrong=current;wrong.kind=graph_core::frames::PublicationKind::History;
        check(!context->streaming_publication_receipt(wrong));check(plan->commit_ready_tasks(*context,delivery)==Status::would_block);
        check(finalized_versions.has_value());check_streaming_history_versions(StreamingAccess::versions(*context),*finalized_versions);
    }
    static void output(void* raw,const NumericPortFrameView& event) {
        auto& self=*static_cast<CorrectedCapture*>(raw);
        if(event.identity.node!=2){self.observe_other(event);return;}
        check(event.identity.port<20);check(event.status==Status::ok || event.status==Status::unavailable);
        check(validate_view(event.frame,frames)==event.status);if(self.control(event))return;
        const auto receipt=self.context->streaming_publication_receipt(event.publication);check(receipt && receipt->header.key_presence_mask==15);
        if(!self.ports)self.first_callback(*receipt);
        self.verify_callback(event.publication);self.record(event,*receipt);
    }
    static void failed(void* raw,const NumericNodeFailure& event) noexcept {
        auto& self=*static_cast<CorrectedCapture*>(raw);++self.failures;self.token=event.publication;
        self.failure=self.context->streaming_publication_receipt(event.publication);check(self.failure);
        self.published_slot=StreamingAccess::receipt_task(*self.context,*self.failure).slot;
        self.reject_stale(event.publication);
        if(self.before_failure){check(StreamingAccess::failed_targets_match(*self.context,*self.failure,*self.before_failure));self.failure_targets_checked=true;}
    }
    static void terminal(void* raw,const NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<CorrectedCapture*>(raw);++self.terminals;self.clock->terminal(event.ticket);
    }
    NumericRuntimeCallbacks callbacks() noexcept {return {output,nullptr,nullptr,this,terminal};}
    void reset() {
        ports=available=0;failures=terminals=downstream_outputs=stale_rejections=0;receipts.fill(std::nullopt);failure.reset();
        published_slot.reset();before_ack=before_failure=nullptr;owner_ns=0;failure_targets_checked=false;finalized_versions.reset();
    }
};
struct CorrectedFixture {
    ManualNativeExecutor workers;
    std::shared_ptr<StreamingClock> clock=std::make_shared<StreamingClock>();
    NumericProcessingGraph definition=verified_graph(false);
    NumericContract source=std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view());
    NumericRuntimeProfile settings=profile();
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    std::array<float,64> values{};PlaneLayout plane{0,{sizeof(float),0}};
    CorrectedCapture capture;
    std::shared_ptr<const StreamingRhythmTimingPort> timing_port(std::uint64_t generation) {
        auto port=std::make_shared<StreamingRhythmTimingPort>();
        port->timing.policy.mapping={1,1,1,7,1,0,0,UINT64_MAX,clock->sample_origin,clock->source_origin,1,0,0,0,8191};
        port->timing.policy.source_boundary=r::SourceDataBoundary::SourceOfferEntryReceipt;
        port->timing.clock={StreamingClock::sample,clock.get(),clock};port->source_clock_domain=source.clock.domain;
        port->source_tick_seconds=source.clock.tick_seconds;port->source_sample_rate=36000;port->kernel_profile=11;
        port->resolve_dependency=StreamingClock::dependency;port->user=clock.get();port->owner=clock;port->prepared_context_generation=generation;
        port->reserved_bytes=sizeof(StreamingClock)+sizeof(StreamingRhythmTimingPort);return port;
    }
    void add_history_consumer() {
        ConfiguredProcessingNode history;check(make_processing_node("Spectrogram",5,limits,history,{36000,4096,256,512}));
        check(configure_processing_input(history,definition.nodes[1].outputs[3].contract.view(),limits));
        definition.nodes.push_back(std::move(history));definition.edges.push_back({2,5,3,0});
    }
    void bind_capture() {
        capture.plan=plan.get();capture.context=context.get();capture.clock=clock.get();
        context->set_numeric_failure_observer(CorrectedCapture::failed,&capture);
    }
    void prepare() {
        check(PreparedGraph::prepare_numeric(definition,settings,plan,context)==Status::ok);bind_capture();
    }
    explicit CorrectedFixture(std::uint64_t generation=41,bool enabled=true,std::shared_ptr<StreamingClock> shared_clock={},bool history=false) {
        if(shared_clock)clock=std::move(shared_clock);
        settings.streaming_rhythm_timing=timing_port(generation);
        settings.ready_task_executor=&workers;settings.ready_task_workers=1;settings.ready_task_slots=4;
        definition.nodes[1].enabled=enabled;if(history)add_history_consumer();prepare();
    }
    FrameStamp stamp(unsigned index,bool gap=false) const {
        FrameStamp result;result.epoch=7;result.producer_epoch=13;result.generation=17;result.graph_revision=19;
        result.sequence=index+23;result.source_sequence=index+29;result.sample_begin=result.timestamp_ticks=std::int64_t(index)*600;
        result.sample_count=4096;result.has_sample_interval=true;result.discontinuity=gap;result.stream_id="corrected-runtime-fixture";return result;
    }
    NumericSubmission submit(unsigned index,bool gap=false,bool available=true) {
        auto frame_stamp=stamp(index,gap);frame_stamp.available=available;const auto offer=StreamingClock::sample(clock.get());
        NumericView view{&source,std::as_bytes(std::span(values)),{&plane,1},{64,1}};
        if(!available)view.storage={};
        const auto submission=plan->submit_numeric_ports(1,0,{frame_stamp,view},*context,capture.delivery,capture.callbacks());
        if(submission.admission==NumericAdmission::Accepted)clock->accept(submission.ticket,frame_stamp,offer);
        return submission;
    }
    void commit(){check(plan->commit_ready_tasks(*context,capture.delivery,capture.callbacks())==Status::ok);}
    void drain() {
        for(unsigned turns=0;context->has_pending_tasks();++turns){check(turns<2000);while(context->ready_task_queue()->run_one()){}commit();}
        check(!context->streaming_publication_receipt(capture.token));
    }
    std::size_t dispatch_without_compute(NodeId node=2) {
        for(unsigned turns=0;turns<100;++turns){
            if(const auto slot=StreamingAccess::computing_slot(*context,node))return *slot;
            context->ready_task_queue()->run_one();commit();
        }
        check(false);return 0;
    }
    std::size_t compute_without_ack(std::uint64_t version,NodeId node=2) {
        for(unsigned turns=0;turns<100;++turns){
            context->ready_task_queue()->run_one();if(StreamingAccess::analyzer(*context,node).analysis_version()==version)return StreamingAccess::streaming_slot(*context,node);
            commit();
        }
        check(false);return 0;
    }
};
constexpr std::uint32_t all_streaming_ports=(1U<<20)-1;
constexpr std::uint32_t selected_streaming_ports=255U<<12;
void corrected_step(CorrectedFixture& fixture,unsigned index) {
    fixture.capture.reset();check(fixture.submit(index).admission==NumericAdmission::Accepted);fixture.drain();
}
void core_pcm_energy_requires_exact_owner_clock() {
    using Request=BeatPhaseUpdateRequest;
    using Unavailable=StreamingPcmEnergyUnavailable;
    CorrectedFixture fixture;
    auto port=*fixture.settings.streaming_rhythm_timing;
    const auto missing=select_streaming_pcm_energy(Request::Auto,nullptr);
    check(missing.requested==Request::Auto && !missing.effective && missing.unavailable==Unavailable::TimingRequired);
    const auto no_leases=select_streaming_pcm_energy(Request::Auto,&port);
    check(!no_leases.effective && no_leases.unavailable==Unavailable::RankAndPhaseLeasesRequired);
    for(auto primitive:{r::Primitive::OnsetFusion,r::Primitive::IOIGroup,r::Primitive::CachedACF,r::Primitive::AnchorSubdivision})
        port.timing.policy.leases[unsigned(primitive)]=9.;
    const auto automatic=select_streaming_pcm_energy(Request::Auto,&port);
    check(automatic.requested==Request::Auto && automatic.effective==r::BeatPhaseUpdate::HoldAndRecalculate && automatic.unavailable==Unavailable::None);
    const auto fixed=select_streaming_pcm_energy(Request::PerBlock,&port);
    check(fixed.requested==Request::PerBlock && fixed.effective==r::BeatPhaseUpdate::PerBlock && fixed.unavailable==Unavailable::None);
    port.timing.policy.source_boundary=r::SourceDataBoundary::Unknown;
    const auto unknown_boundary=select_streaming_pcm_energy(Request::Auto,&port);
    check(!unknown_boundary.effective && unknown_boundary.unavailable==Unavailable::IncompatibleClock);
    port.timing.policy.source_boundary=r::SourceDataBoundary::SourceOfferEntryReceipt;
    port.timing.policy.mapping.offset_error_s=.001;
    const auto estimated=select_streaming_pcm_energy(Request::PerBlock,&port);
    check(!estimated.effective && estimated.unavailable==Unavailable::IncompatibleClock);
    port.timing.policy.mapping.offset_error_s=0;
    port.resolve_dependency=nullptr;
    const auto no_receipt=select_streaming_pcm_energy(Request::HoldAndRecalculate,&port);
    check(!no_receipt.effective && no_receipt.unavailable==Unavailable::IncompatibleClock);
}
void core_pcm_energy_does_not_activate_on_feature_only_route() {
    CorrectedFixture fixture;
    const auto clock=fixture.settings.streaming_rhythm_timing;
    const auto declined=prepare_streaming_pcm_energy(fixture.settings,fixture.definition,BeatPhaseUpdateRequest::PerBlock,{1,1,2,0,0,1});
    check(declined.unavailable==StreamingPcmEnergyUnavailable::IncompatibleRoute && !declined.effective);
    check(fixture.settings.streaming_rhythm_timing==clock && !fixture.settings.streaming_pcm_energy);
    fixture.prepare();
    corrected_step(fixture,0);
    check(fixture.capture.ports==all_streaming_ports);
}
void configure_adaptive(NumericProcessingGraph& graph,NumericLiteral maximum,NumericLiteral stable) {
    auto& fields=std::get<TransformProcessingParameters>(graph.nodes[1].parameters).values;
    fields.push_back({std::string(rhythm_adaptive_maximum_period_key),maximum});
    fields.push_back({std::string(rhythm_adaptive_stable_frames_key),stable});
}
void corrected_adaptive_policy_reaches_prepared_analyzer() {
    CorrectedFixture adaptive,uniform;
    configure_adaptive(adaptive.definition,std::uint64_t{8},std::uint64_t{1});adaptive.prepare();
    r::Config expected;expected.feature_hop_samples=600;expected.adaptive_refinement=r::AdaptiveRefinement{8,1};
    r::Analyzer matching;
    check(matching.prepare(expected,r::TempoRefinementMode::RefineWhenNeeded,adaptive.settings.streaming_rhythm_timing->timing));
    check(matching.copy_state_from(StreamingAccess::analyzer(*adaptive.context)));
    for(unsigned index=0;index<=94;++index){
        corrected_step(adaptive,index);corrected_step(uniform,index);
    }
    const auto& held=StreamingAccess::analyzer(*adaptive.context).output();
    const auto& direct=StreamingAccess::analyzer(*uniform.context).output();
    check(held.history_frames==95 && direct.history_frames==95);
    check(held.schedule==r::Schedule::Budget && !held.heavy_executed && held.possible_cost_units>0);
    check(direct.schedule==r::Schedule::RefineWhenNeeded && direct.heavy_executed && direct.cost_units>0);
}
void corrected_adaptive_policy_rejects_malformed_preparation() {
    CorrectedFixture fixture;const auto initial=fixture.plan;const auto* context=fixture.context.get();
    auto invalid=fixture.definition;auto legacy=fixture.settings;legacy.streaming_rhythm_timing.reset();
    configure_adaptive(invalid,std::uint64_t{8},std::uint64_t{1});
    check(PreparedGraph::prepare_numeric(invalid,legacy,fixture.plan,fixture.context)!=Status::ok);
    auto missing=invalid;std::get<TransformProcessingParameters>(missing.nodes[1].parameters).values.pop_back();
    check(PreparedGraph::prepare_numeric(missing,fixture.settings,fixture.plan,fixture.context)!=Status::ok);
    auto floating=fixture.definition;configure_adaptive(floating,8.0,std::uint64_t{1});
    check(PreparedGraph::prepare_numeric(floating,fixture.settings,fixture.plan,fixture.context)!=Status::ok);
    auto zero=fixture.definition;configure_adaptive(zero,std::uint64_t{0},std::uint64_t{0});
    check(PreparedGraph::prepare_numeric(zero,fixture.settings,fixture.plan,fixture.context)!=Status::ok);
    auto periodic=policy_graph("refine-when-needed",30000,2);configure_adaptive(periodic,std::uint64_t{8},std::uint64_t{1});
    check(PreparedGraph::prepare_numeric(periodic,fixture.settings,fixture.plan,fixture.context)!=Status::ok);
    check(fixture.plan==initial && fixture.context.get()==context);
}
std::array<std::byte,23624> corrected_raw_projection(CorrectedFixture& fixture) {
    streaming_rhythm_test::Projection projection([](bool condition,const char*){check(condition);});projection.storage.fill(std::byte{});
    check(projection.project(StreamingAccess::analyzer(*fixture.context).output())==Status::ok);return projection.storage;
}

struct StreamingHistorySnapshot {
    std::uint64_t filled=0,ordinal=0;
    StreamingAccess::StampState stamp;
    std::array<std::size_t,2> actual{};
    std::size_t ring_capacity=0,ring_oldest=0;bool semantic_silence=false;
    std::vector<std::uint64_t> bits;
    std::vector<std::byte> silence_mask;
    std::array<std::vector<std::byte>,2> coordinates;
    bool operator==(const StreamingHistorySnapshot&) const=default;
};

void streaming_history_metadata(StreamingHistorySnapshot& result,const NumericView& view) {
    result.ring_capacity=view.ring.capacity;result.ring_oldest=view.ring.oldest;result.semantic_silence=view.semantic_silence;
    result.silence_mask.assign(view.ring.silence_mask.begin(),view.ring.silence_mask.end());
    for(unsigned axis=0;axis<2;++axis)result.coordinates[axis].assign(view.coordinates.axes[axis].begin(),view.coordinates.axes[axis].end());
}
StreamingHistorySnapshot streaming_history_snapshot(CorrectedFixture& fixture) {
    StreamingHistorySnapshot result;DataFrameView frame;
    check(fixture.plan->history(5,0,*fixture.context,frame,&result.filled,&result.ordinal)==Status::ok);
    const auto& view=std::get<NumericView>(frame.payload);
    result.stamp=StreamingAccess::saved_stamp(frame.stamp);result.actual=view.actual;streaming_history_metadata(result,view);
    result.bits.resize(view.actual[0]*view.actual[1]);
    for(std::size_t row=0;row<view.actual[0];++row)for(std::size_t column=0;column<view.actual[1];++column)
        check(load_bits(view,{0,row,column},view.contract->dtype,result.bits[row*view.actual[1]+column])==Status::ok);
    fixture.context->release_read_barriers();return result;
}
std::uint64_t failed_event_frontier(const r::Output& output) {
    check(output.event_count && output.event_count<=output.events.size());std::uint64_t result=0;
    for(std::size_t index=0;index<output.event_count;++index)result=std::max(result,output.events[index].sequence);
    return result;
}
std::pair<graph_core::frames::PublicationToken,std::size_t> streaming_no_delivery_token(CorrectedFixture& fixture,unsigned index) {
    fixture.capture.reset();check(fixture.submit(index).admission==NumericAdmission::Accepted);
    const auto slot=fixture.compute_without_ack(index+1);const auto version=StreamingAccess::versions(*fixture.context)[StreamingAccess::last_version_port];
    StreamingAccess::last_version(*fixture.context,UINT64_MAX);const auto before=StreamingAccess::snapshot(*fixture.context,slot);
    fixture.capture.before_failure=&before;fixture.drain();
    check(fixture.capture.failures==1 && fixture.capture.failure_targets_checked && fixture.capture.published_slot);
    StreamingAccess::last_version(*fixture.context,version);return {fixture.capture.token,*fixture.capture.published_slot};
}
void corrected_stale_tokens_fail_inside_both_callback_kinds() {
    CorrectedFixture fixture;corrected_step(fixture,0);
    const auto old=fixture.capture.token;const auto slot=*fixture.capture.published_slot;
    fixture.capture.stale_token=old;bool reused=false;unsigned index=1;
    for(;index<8;++index){
        corrected_step(fixture,index);check(fixture.capture.stale_rejections==20);
        if(fixture.capture.published_slot==slot){reused=true;++index;break;}
    }
    check(reused);const auto failure=streaming_no_delivery_token(fixture,index++);
    fixture.capture.stale_token=failure.first;reused=false;
    for(unsigned attempt=0;attempt<8;++attempt){
        const auto current=streaming_no_delivery_token(fixture,index++);check(fixture.capture.stale_rejections==1);
        if(current.second==failure.second){reused=true;break;}
    }
    check(reused && !fixture.context->streaming_publication_receipt(fixture.capture.token));
}
void corrected_cohort_is_one_atomic_owner_transaction() {
    CorrectedFixture fixture,other(42);fixture.capture.other=other.context.get();
    fixture.values.fill(.125f);fixture.clock->input_probe=fixture.context.get();fixture.clock->expected_input=.125f;
    StreamingAccess::invocation(*fixture.context,UINT64_C(9007199254740992));
    const auto submitted=fixture.submit(0);check(submitted.admission==NumericAdmission::Accepted);
    const auto slot=fixture.dispatch_without_compute();const auto targets=StreamingAccess::snapshot(*fixture.context,slot);
    fixture.compute_without_ack(1);check(StreamingAccess::snapshot(*fixture.context,slot)==targets);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==1);
    const auto revision=fixture.context->mutation_revision();const auto refused=fixture.submit(1,true);
    check(refused.admission==NumericAdmission::NotAccepted && !refused.ticket && fixture.context->mutation_revision()==revision);
    check(StreamingAccess::snapshot(*fixture.context,slot)==targets);fixture.capture.before_ack=&targets;
    const auto old_allocations=native_allocations;count_native_allocations=true;fixture.drain();count_native_allocations=false;
    check(native_allocations==old_allocations && fixture.capture.ports==all_streaming_ports && !fixture.capture.failures && fixture.capture.terminals==1);
    check(fixture.clock->copied_input_seen && fixture.capture.published_slot==slot);
    const auto& receipt=*fixture.capture.receipts[0];check(receipt.header.disposition==StreamingOutcomeDisposition::Issued);
    const auto expected=expected_streaming_history_versions(targets,receipt.header.disposition);
    check_streaming_history_versions(StreamingAccess::versions(*fixture.context),expected);
    check(fixture.capture.finalized_versions.has_value());check_streaming_history_versions(*fixture.capture.finalized_versions,expected);
    check(receipt.header.prepared_context_generation==41 && receipt.header.analysis_version==1 && receipt.header.kernel_profile==11);
    check(receipt.header.producer_invocation>UINT64_C(9007199254740992) && receipt.header.flags==1843);
    check(receipt.header.producer_invocation!=submitted.ticket && receipt.outer.source_node_id==1 && receipt.outer.analyzer_node_id==2 && receipt.outer.source_port_id==0);
    for(const auto& value:fixture.capture.receipts)check(value && *value==receipt);
    check(receipt.outer.frame_epoch==7 && receipt.outer.frame_producer_epoch==13 && receipt.outer.frame_generation==17);
    check(receipt.outer.frame_graph_revision==19 && receipt.outer.frame_sequence==23 && receipt.outer.frame_source_sequence==29);
    check(receipt.outer.delivery_graph_revision==31 && receipt.outer.delivery_epoch==37 && receipt.outer.identity_mask==31);
    check(!fixture.context->streaming_publication_receipt(fixture.capture.token));
}
void corrected_missing_clock_is_unavailable_without_raw_rollback() {
    CorrectedFixture fixture;fixture.clock->flags=0;corrected_step(fixture,0);
    check(fixture.capture.ports==all_streaming_ports && !fixture.capture.available && !fixture.capture.failures);
    check(fixture.capture.receipts[0]->header.disposition==StreamingOutcomeDisposition::IssuedUnavailable);
    check(fixture.capture.receipts[0]->header.analysis_version==1 && StreamingAccess::analyzer(*fixture.context).output().history_frames==1);
    fixture.clock->flags=7;corrected_step(fixture,1);
    check((fixture.capture.available&selected_streaming_ports)==selected_streaming_ports && fixture.capture.receipts[0]->header.analysis_version==2);
    check(StreamingAccess::analyzer(*fixture.context).output().history_frames==2);
    CorrectedFixture backwards;backwards.clock->reverse_at=3;corrected_step(backwards,0);
    check(!backwards.capture.available && backwards.capture.receipts[0]->header.streaming_reason==r::StreamingReason::CounterOrder);
    backwards.clock->reverse_at=0;corrected_step(backwards,1);
    check(!backwards.capture.available && backwards.capture.receipts[0]->header.analysis_version==2);
    check(backwards.capture.receipts[0]->header.streaming_reason==r::StreamingReason::CounterOrder);
    check(StreamingAccess::analyzer(*backwards.context).output().history_frames==2);
}
void corrected_clock_fault_scope_is_context_and_pinned_binding() {
    CorrectedFixture first;first.clock->reverse_at=3;corrected_step(first,0);
    check(first.capture.receipts[0]->header.streaming_reason==r::StreamingReason::CounterOrder);
    first.clock->reverse_at=0;
    CorrectedFixture independent(42,true,first.clock);corrected_step(independent,0);
    check((independent.capture.available&selected_streaming_ports)==selected_streaming_ports);
    check(independent.capture.receipts[0]->header.prepared_context_generation==42);
    corrected_step(first,1);
    check(!first.capture.available && first.capture.receipts[0]->header.streaming_reason==r::StreamingReason::CounterOrder);
}
struct SharedStreamingCapture {
    RuntimeContext* context=nullptr;StreamingClock* clock=nullptr;
    std::source_location scenario,submit_caller;
    SharedStreamingCapture(RuntimeContext* owner,StreamingClock* source,std::source_location caller=std::source_location::current())
        :context(owner),clock(source),scenario(caller) {}
    std::array<std::uint32_t,2> masks{},available{};
    std::array<std::optional<std::uint64_t>,2> owner_ns;
    std::array<r::StreamingReason,2> reasons{r::StreamingReason::CounterOrder,r::StreamingReason::CounterOrder};
    std::array<StreamingOutcomeDisposition,2> dispositions{StreamingOutcomeDisposition::IssuedUnavailable,StreamingOutcomeDisposition::IssuedUnavailable};
    unsigned terminals=0;std::uint64_t expected_version=1;
    void record(const NumericPortFrameView& event,unsigned index) {
        check(event.identity.port<20 && !(masks[index]&(1u<<event.identity.port)));
        masks[index]|=1u<<event.identity.port;if(event.frame.stamp.available)available[index]|=1u<<event.identity.port;
        if(event.identity.port==18 && event.frame.stamp.available){
            std::uint64_t ns=0;check(load_element(std::get<NumericView>(event.frame.payload),{0,24,0},ns)==Status::ok);owner_ns[index]=ns;
        }
    }
    void report_outcome(const NumericPortFrameView& event,unsigned index,const StreamingPublicationReceipt& receipt) const {
        std::fprintf(stderr,"shared streaming outcome case=%s:%u %s lastSubmit=%s:%u %s node=%lld index=%u port=%u\n",
            scenario.file_name(),scenario.line(),scenario.function_name(),submit_caller.file_name(),submit_caller.line(),submit_caller.function_name(),
            static_cast<long long>(event.identity.node),index,unsigned(event.identity.port));
        std::fprintf(stderr,"shared streaming outcome expectedReason=%u actualReason=%u expectedDisposition=%u actualDisposition=%u expectedV=%llu actualV=%llu\n",
            unsigned(reasons[index]),unsigned(receipt.header.streaming_reason),unsigned(dispositions[index]),unsigned(receipt.header.disposition),
            static_cast<unsigned long long>(expected_version),static_cast<unsigned long long>(receipt.header.analysis_version));
        std::fprintf(stderr,"shared streaming outcome Kctx=%llu invocation=%llu profile=%llu keyMask=%u flags=%u status=%u sourceNode=%lld analyzerNode=%lld clockCallsPostPredicate=%llu\n",
            static_cast<unsigned long long>(receipt.header.prepared_context_generation),static_cast<unsigned long long>(receipt.header.producer_invocation),
            static_cast<unsigned long long>(receipt.header.kernel_profile),unsigned(receipt.header.key_presence_mask),receipt.header.flags,receipt.header.status_code,
            static_cast<long long>(receipt.outer.source_node_id),static_cast<long long>(receipt.outer.analyzer_node_id),
            static_cast<unsigned long long>(clock->calls.load()));
    }

    static void output(void* raw,const NumericPortFrameView& event) {
        if(event.identity.node!=2 && event.identity.node!=4)return;
        auto& self=*static_cast<SharedStreamingCapture*>(raw);const unsigned index=event.identity.node==2?0:1;
        const auto receipt=self.context->streaming_publication_receipt(event.publication);
        check(receipt && receipt->header.analysis_version==self.expected_version && receipt->header.key_presence_mask==15);
        const bool outcome_matches=receipt->header.streaming_reason==self.reasons[index] && receipt->header.disposition==self.dispositions[index];
        if(!outcome_matches)self.report_outcome(event,index,*receipt);
        check(outcome_matches);
        check(validate_view(event.frame,frames)==event.status);
        if(self.dispositions[index]==StreamingOutcomeDisposition::IssuedUnavailable)check(!event.frame.stamp.available && event.status==Status::unavailable);
        else if(event.identity.port>=12)check(event.frame.stamp.available && event.status==Status::ok);
        self.record(event,index);
    }
    static void terminal(void* raw,const NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<SharedStreamingCapture*>(raw);self.clock->terminal(event.ticket);++self.terminals;
    }
    NumericRuntimeCallbacks callbacks() noexcept {return {output,nullptr,nullptr,this,terminal};}
    void clear_ports(){masks={};available={};owner_ns={};}
};
void shared_streaming_graph(CorrectedFixture& fixture,bool separate_sources);
void submit_shared_native(CorrectedFixture& fixture,SharedStreamingCapture& capture,NodeId source,unsigned index,
    std::source_location caller=std::source_location::current()) {
    capture.submit_caller=caller;
    const auto stamp=fixture.stamp(index);const auto offer=StreamingClock::sample(fixture.clock.get());
    const NumericView view{&fixture.source,std::as_bytes(std::span(fixture.values)),{&fixture.plane,1},{64,1}};
    const auto submitted=fixture.plan->submit_numeric_ports(source,0,{stamp,view},*fixture.context,{31,37},capture.callbacks());
    check(submitted.admission==NumericAdmission::Accepted);fixture.clock->accept(submitted.ticket,stamp,offer);
    for(unsigned turns=0;fixture.context->has_pending_tasks();++turns){
        check(turns<2000);while(fixture.context->ready_task_queue()->run_one()){}
        check(fixture.plan->commit_ready_tasks(*fixture.context,{31,37},capture.callbacks())==Status::ok);
    }
}
void corrected_clock_fault_covers_all_nodes_on_the_context_binding() {
    CorrectedFixture fixture;shared_streaming_graph(fixture,true);
    SharedStreamingCapture capture{fixture.context.get(),fixture.clock.get()};fixture.clock->reverse_at=3;
    submit_shared_native(fixture,capture,1,0);
    check(capture.masks[0]==all_streaming_ports && !capture.available[0] && !capture.masks[1] && capture.terminals==1);
    fixture.clock->reverse_at=0;
    submit_shared_native(fixture,capture,6,0);
    check(capture.masks[0]==all_streaming_ports && capture.masks[1]==all_streaming_ports && !capture.available[1] && capture.terminals==2);
    capture.clear_ports();capture.expected_version=2;
    submit_shared_native(fixture,capture,1,1);submit_shared_native(fixture,capture,6,1);
    check(capture.masks[0]==all_streaming_ports && capture.masks[1]==all_streaming_ports && !capture.available[0] && !capture.available[1] && capture.terminals==4);
}
unsigned corrected_first_event_before_owner(CorrectedFixture& fixture,CorrectedFixture& control,StreamingHistorySnapshot* history_before=nullptr) {
    for(unsigned index=0;index<180;++index){
        if(history_before)*history_before=streaming_history_snapshot(fixture);
        fixture.values.fill(index%30==0?.875f:.0005f);control.values=fixture.values;corrected_step(control,index);
        fixture.capture.reset();check(fixture.submit(index).admission==NumericAdmission::Accepted);
        const auto slot=fixture.dispatch_without_compute();const auto before=StreamingAccess::snapshot(*fixture.context,slot);
        fixture.compute_without_ack(index+1);check(StreamingAccess::snapshot(*fixture.context,slot)==before);
        check(corrected_raw_projection(fixture)==corrected_raw_projection(control));
        if(StreamingAccess::analyzer(*fixture.context).output().event_count && (!history_before || history_before->filled))return index;
        fixture.drain();
    }
    check(false);return 0;
}
void corrected_last_credit_failure_discards_all40_and_preserves_future_raw() {
    CorrectedFixture fixture(41,true,{},true),control(41,true,{},true);StreamingHistorySnapshot history_before;
    const auto index=corrected_first_event_before_owner(fixture,control,&history_before);check(history_before.filled && history_before.ordinal);
    const auto slot=StreamingAccess::streaming_slot(*fixture.context);const auto old_versions=StreamingAccess::versions(*fixture.context);
    const auto raw=corrected_raw_projection(fixture);const auto failed_event=failed_event_frontier(StreamingAccess::analyzer(*fixture.context).output());
    StreamingAccess::last_version(*fixture.context,UINT64_MAX);const auto before=StreamingAccess::snapshot(*fixture.context,slot);
    fixture.capture.before_failure=&before;fixture.drain();const auto after=StreamingAccess::snapshot(*fixture.context,slot);
    check(StreamingAccess::same_storage(before,after) && fixture.capture.failure_targets_checked && StreamingAccess::invalidated(*fixture.context));
    check(!fixture.capture.ports && !fixture.capture.downstream_outputs && fixture.capture.failures==1);
    check(streaming_history_snapshot(fixture)==history_before);
    check(fixture.capture.failure->header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss);
    check(fixture.capture.failure->header.streaming_reason==r::StreamingReason::VersionOverflow && fixture.capture.failure->header.analysis_version==index+1);
    check(corrected_raw_projection(fixture)==raw && StreamingAccess::analyzer(*fixture.context).output().history_frames==index+1);
    StreamingAccess::last_version(*fixture.context,old_versions[StreamingAccess::last_version_port]);
    for(unsigned next=index+1;next<index+61;++next){
        fixture.values.fill(next%30==0?.875f:.0005f);control.values=fixture.values;
        corrected_step(fixture,next);corrected_step(control,next);check(corrected_raw_projection(fixture)==corrected_raw_projection(control));
        check(fixture.capture.receipts[0]->header.analysis_version==next+1 && !fixture.capture.failures && fixture.capture.downstream_outputs);
        const auto& output=StreamingAccess::analyzer(*fixture.context).output();
        for(std::size_t event=0;event<output.event_count;++event)check(output.events[event].sequence>failed_event);
    }
    check(streaming_history_snapshot(fixture).ordinal==history_before.ordinal+60);
}
void corrected_layout_failure_without_observer_is_explicit_incomplete_coverage() {
    CorrectedFixture fixture;check(fixture.submit(0).admission==NumericAdmission::Accepted);
    const auto slot=fixture.compute_without_ack(1);fixture.context->set_numeric_failure_observer(nullptr);
    StreamingAccess::last_layout(*fixture.context);const auto before=StreamingAccess::snapshot(*fixture.context,slot);
    fixture.drain();check(StreamingAccess::same_storage(StreamingAccess::snapshot(*fixture.context,slot),before) && StreamingAccess::invalidated(*fixture.context));
    check(StreamingAccess::public_targets_match(*fixture.context,before,true));
    const auto stats=fixture.context->scheduler_diagnostics();check(!fixture.capture.ports && !fixture.capture.failures);
    check(stats.streaming_no_delivery==1 && stats.streaming_unobserved==1 && StreamingAccess::analyzer(*fixture.context).analysis_version()==1);
}
void corrected_retired_context_reports_only_its_old_failure_scope() {
    CorrectedFixture fixture,other(42);corrected_step(other,0);
    check((other.capture.available&selected_streaming_ports)==selected_streaming_ports);
    const auto replacement=StreamingAccess::public_snapshot(*other.context);fixture.capture.other=other.context.get();
    check(fixture.submit(0).admission==NumericAdmission::Accepted);const auto slot=fixture.compute_without_ack(1);
    const auto old_targets=StreamingAccess::snapshot(*fixture.context,slot);fixture.capture.before_failure=&old_targets;
    StreamingAccess::retire(*fixture.context);fixture.drain();check(!fixture.capture.ports && fixture.capture.failures==1);
    check(fixture.capture.failure_targets_checked && StreamingAccess::public_snapshot(*other.context)==replacement);
    const auto& header=fixture.capture.failure->header;
    check(header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss && header.streaming_reason==r::StreamingReason::RetiredContext && (header.flags&64));
    check(header.prepared_context_generation==41 && header.analysis_version==1);
    check(!fixture.context->streaming_publication_receipt(fixture.capture.token) && !other.context->streaming_publication_receipt(fixture.capture.token));
    const auto revision=fixture.context->mutation_revision();check(fixture.submit(1).admission==NumericAdmission::NotAccepted);
    check(fixture.context->mutation_revision()==revision && StreamingAccess::analyzer(*fixture.context).analysis_version()==1);
}

void shared_streaming_graph(CorrectedFixture& fixture,bool separate_sources) {
    auto second=fixture.definition.nodes[1];second.id=4;fixture.definition.nodes.push_back(std::move(second));
    if(separate_sources){
        auto source=fixture.definition.nodes[0];source.id=6;fixture.definition.nodes.push_back(std::move(source));
        fixture.definition.edges.push_back({6,4,0,0});
    }else fixture.definition.edges.push_back({1,4,0,0});
    fixture.settings.ready_task_workers=2;fixture.prepare();
}
void shared_streaming_submit(CorrectedFixture& fixture,SharedStreamingCapture& capture,NodeId source,unsigned index,
    std::source_location caller=std::source_location::current()) {
    capture.submit_caller=caller;
    const auto stamp=fixture.stamp(index);const auto offer=StreamingClock::sample(fixture.clock.get());
    const NumericView view{&fixture.source,std::as_bytes(std::span(fixture.values)),{&fixture.plane,1},{64,1}};
    const auto submitted=fixture.plan->submit_numeric_ports(source,0,{stamp,view},*fixture.context,{31,37},capture.callbacks());
    check(submitted.admission==NumericAdmission::Accepted);fixture.clock->accept(submitted.ticket,stamp,offer);
}
void shared_streaming_commit(CorrectedFixture& fixture,SharedStreamingCapture& capture) {
    check(fixture.plan->commit_ready_tasks(*fixture.context,{31,37},capture.callbacks())==Status::ok);
}
void shared_streaming_dispatch(CorrectedFixture& fixture,SharedStreamingCapture& capture,NodeId node) {
    for(unsigned turns=0;turns<100;++turns){
        if(StreamingAccess::computing_slot(*fixture.context,node))return;
        fixture.context->ready_task_queue()->run_one();shared_streaming_commit(fixture,capture);
    }
    check(false);
}
void shared_streaming_drain(CorrectedFixture& fixture,SharedStreamingCapture& capture) {
    for(unsigned turns=0;fixture.context->has_pending_tasks();++turns){
        check(turns<2000);while(fixture.context->ready_task_queue()->run_one()){}shared_streaming_commit(fixture,capture);
    }
}

void acknowledge_a_with_an_earlier_second_offer(CorrectedFixture& fixture,SharedStreamingCapture& capture,bool cross_node) {
    constexpr auto base=UINT64_C(100000000000);
    capture.reasons[0]=r::StreamingReason::None;capture.dispositions[0]=StreamingOutcomeDisposition::Issued;
    fixture.clock->now=base+300;shared_streaming_submit(fixture,capture,1,0);shared_streaming_dispatch(fixture,capture,2);
    fixture.clock->now=base+350;check(fixture.context->ready_task_queue()->run_one());
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==1);
    // Retain a genuinely earlier SourceOffer; B's worker has not run.
    shared_streaming_submit(fixture,capture,cross_node?6:1,cross_node?0:1);
    if(cross_node)check(!StreamingAccess::computing_slot(*fixture.context,4));
    fixture.clock->now=base+400;shared_streaming_commit(fixture,capture);
    check(capture.masks[0]==all_streaming_ports && capture.owner_ns[0]==base+400);
    check((capture.available[0]&selected_streaming_ports)==selected_streaming_ports);
    check(!StreamingAccess::computing_slot(*fixture.context,cross_node?4:2));
}
void sample_backwards_after_the_owner_ack(CorrectedFixture& fixture,SharedStreamingCapture& capture,bool cross_node) {
    constexpr auto base=UINT64_C(100000000000);
    capture.clear_ports();capture.expected_version=cross_node?1:2;
    const unsigned target=cross_node?1:0;capture.reasons[target]=r::StreamingReason::CounterOrder;
    capture.dispositions[target]=StreamingOutcomeDisposition::IssuedUnavailable;
    fixture.clock->now=base+350;shared_streaming_dispatch(fixture,capture,cross_node?4:2);
    check(fixture.context->ready_task_queue()->run_one());
    check(StreamingAccess::analyzer(*fixture.context,cross_node?4:2).analysis_version()==capture.expected_version);
    fixture.clock->now=base+450;shared_streaming_drain(fixture,capture);
    check(capture.masks[target]==all_streaming_ports && !capture.available[target] && capture.terminals==2);
}
void owner_ack_precedes_backwards_input(bool cross_node,std::source_location caller=std::source_location::current()) {
    CorrectedFixture fixture;if(cross_node)shared_streaming_graph(fixture,true);
    SharedStreamingCapture capture{fixture.context.get(),fixture.clock.get(),caller};
    acknowledge_a_with_an_earlier_second_offer(fixture,capture,cross_node);
    sample_backwards_after_the_owner_ack(fixture,capture,cross_node);
}
void corrected_serial_owner_fence_rejects_later_backwards_input() {owner_ack_precedes_backwards_input(false);}
void corrected_shared_owner_fence_rejects_new_cross_node_input() {owner_ack_precedes_backwards_input(true);}
void corrected_earlier_independent_input_is_not_compared_to_later_arrival_max() {
    constexpr auto base=UINT64_C(100000000000);
    CorrectedFixture fixture;shared_streaming_graph(fixture,false);
    SharedStreamingCapture capture{fixture.context.get(),fixture.clock.get()};
    capture.reasons={r::StreamingReason::None,r::StreamingReason::None};
    capture.dispositions={StreamingOutcomeDisposition::Issued,StreamingOutcomeDisposition::Issued};
    fixture.clock->now=base+350;shared_streaming_submit(fixture,capture,1,0);shared_streaming_dispatch(fixture,capture,2);
    check(StreamingAccess::computing_slot(*fixture.context,4));
    const auto before=fixture.clock->calls.load();while(fixture.context->ready_task_queue()->run_one()){}
    check(fixture.clock->calls.load()>before);
    check(StreamingAccess::analyzer(*fixture.context,2).analysis_version()==1 && StreamingAccess::analyzer(*fixture.context,4).analysis_version()==1);
    const auto owner_start=fixture.clock->calls.load();const std::array times{base+400,base+450};fixture.clock->schedule(times);
    shared_streaming_drain(fixture,capture);check(fixture.clock->calls.load()==owner_start+2);
    check(capture.masks[0]==all_streaming_ports && capture.masks[1]==all_streaming_ports && capture.terminals==1);
    check((capture.available[0]&selected_streaming_ports)==selected_streaming_ports && (capture.available[1]&selected_streaming_ports)==selected_streaming_ports);
    check(capture.owner_ns[0] && capture.owner_ns[1] && *capture.owner_ns[0]!=*capture.owner_ns[1]);
    check((*capture.owner_ns[0]==base+400 && *capture.owner_ns[1]==base+450) ||
        (*capture.owner_ns[1]==base+400 && *capture.owner_ns[0]==base+450));
}
void corrected_missing_samples_preserve_the_known_owner_fence() {
    constexpr auto base=UINT64_C(100000000000);
    CorrectedFixture fixture;fixture.clock->now=base+400;corrected_step(fixture,0);
    const auto before=StreamingAccess::clock_fence(*fixture.context);check(before.ns==base+400 && (before.flags&3)==3);
    fixture.clock->flags=0;fixture.clock->now=base+350;corrected_step(fixture,1);
    const auto held=StreamingAccess::clock_fence(*fixture.context);check(held.ns==before.ns && (held.flags&3)==3);
    check(fixture.capture.receipts[0]->header.disposition==StreamingOutcomeDisposition::IssuedUnavailable);
    check(fixture.capture.receipts[0]->header.streaming_reason==r::StreamingReason::ClockUnavailable);
    fixture.clock->flags=7;corrected_step(fixture,2);
    check(fixture.capture.receipts[0]->header.streaming_reason==r::StreamingReason::CounterOrder && !fixture.capture.available);
    check(fixture.capture.receipts[0]->header.analysis_version==3 && StreamingAccess::analyzer(*fixture.context).output().history_frames==3);
}
void corrected_zero_counter_has_known_presence_with_a_causal_origin() {
    auto clock=std::make_shared<StreamingClock>();clock->now=0;clock->sample_origin=4096;clock->source_origin=2048./36000;
    CorrectedFixture fixture(41,true,clock);
    const auto content=window_content_time(fixture.stamp(0),36000,{}, {4096,clock->source_origin,0});
    check(content.available() && content.center_s==0 && content.end_s==clock->source_origin);
    corrected_step(fixture,0);const auto fence=StreamingAccess::clock_fence(*fixture.context);
    check(fence.ns==0 && (fence.flags&3)==3 && !fence.reason);
    check(fixture.capture.receipts[0]->header.disposition==StreamingOutcomeDisposition::Issued);
    check((fixture.capture.available&selected_streaming_ports)==selected_streaming_ports && fixture.capture.owner_ns==0);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==1);
}
void corrected_explicit_control_has_no_analysis_key_or_counter_reuse() {
    CorrectedFixture fixture;unsigned last=0;std::optional<std::uint64_t> last_event;
    for(;last<180;++last){
        fixture.values.fill(last%30==0?.875f:.0005f);corrected_step(fixture,last);
        const auto& output=StreamingAccess::analyzer(*fixture.context).output();
        if(output.event_count){last_event=output.events[output.event_count-1].sequence;break;}
    }
    const bool found_event=last_event.has_value() && last<180;
    if(!found_event)std::fprintf(stderr,"control prefix eventPresent=%u lastEvent=%llu frame=%u limit=180\n",
        unsigned(last_event.has_value()),static_cast<unsigned long long>(last_event.value_or(0)),last);
    check(found_event);fixture.capture.reset();fixture.capture.allow_control=true;
    check(fixture.submit(last+1,false,false).admission==NumericAdmission::Accepted);fixture.drain();
    check(fixture.capture.ports==all_streaming_ports && !fixture.capture.available && !fixture.capture.failures);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==last+1 && fixture.context->scheduler_diagnostics().streaming_controls==1);
    fixture.capture.allow_control=false;corrected_step(fixture,last+2);
    check(fixture.capture.receipts[0]->header.analysis_version==last+2 && StreamingAccess::analyzer(*fixture.context).output().history_frames==1);
    bool recovered=false;
    for(unsigned next=last+3;next<last+183;++next){
        fixture.values.fill(next%30==0?.875f:.0005f);corrected_step(fixture,next);
        const auto& output=StreamingAccess::analyzer(*fixture.context).output();
        if(output.event_count){check(output.events[0].sequence>*last_event);recovered=true;break;}
    }
    check(recovered);
    CorrectedFixture disabled(41,false);disabled.capture.allow_control=true;check(disabled.submit(0).admission==NumericAdmission::Accepted);disabled.drain();
    check(disabled.capture.ports==all_streaming_ports && !disabled.capture.available && StreamingAccess::analyzer(*disabled.context).analysis_version()==0);
}
void corrected_allocation_counter_has_real_aligned_and_ordinary_coverage() {
    native_allocations=0;count_native_allocations=true;
    auto* ordinary=::operator new(1);::operator delete(ordinary);
    auto* aligned=::operator new(1,std::align_val_t(64));::operator delete(aligned,std::align_val_t(64));
    count_native_allocations=false;check(native_allocations==2);
}
void corrected_executor_step(GraphExecutor& executor,RuntimeContext& context,CorrectedFixture& fixture,unsigned index) {
    fixture.capture.reset();const auto stamp=fixture.stamp(index);const auto offer=StreamingClock::sample(fixture.clock.get());
    const NumericView view{&fixture.source,std::as_bytes(std::span(fixture.values)),{&fixture.plane,1},{64,1}};
    const auto submitted=executor.submit_numeric_ports(1,0,{stamp,view},fixture.capture.delivery,fixture.capture.callbacks());
    check(submitted.admission==NumericAdmission::Accepted);fixture.clock->accept(submitted.ticket,stamp,offer);
    for(unsigned turns=0;executor.has_pending_tasks();++turns){
        check(turns<2000);while(context.ready_task_queue()->run_one()){}
        check(executor.commit_ready_tasks(fixture.capture.delivery,fixture.capture.callbacks())==Status::ok);
    }
}
void corrected_stale_cold_candidate_refreshes_a_fresh_target_and_new_namespace() {
    CorrectedFixture fixture;GraphExecutor executor(fixture.settings);graph_core::PreparedExecution initial;
    const graph_core::NumericRuntimeLimits requested{fixture.settings.admission,fixture.settings.resources};
    check(executor.prepare_numeric(fixture.definition,requested,initial)==Status::ok);
    auto old_context=std::static_pointer_cast<RuntimeContext>(initial.context);check(StreamingAccess::generation(*old_context)==1);
    fixture.capture.plan=static_cast<const PreparedGraph*>(initial.plan.get());fixture.capture.context=old_context.get();
    old_context->set_numeric_failure_observer(CorrectedCapture::failed,&fixture.capture);
    check(executor.apply(std::move(initial))==Status::ok);corrected_executor_step(executor,*old_context,fixture,0);
    graph_core::PreparedExecution candidate;check(executor.prepare_numeric(fixture.definition,requested,candidate)==Status::ok);
    auto next_context=std::static_pointer_cast<RuntimeContext>(candidate.context);
    check(StreamingAccess::generation(*next_context)==2 && StreamingAccess::analyzer(*next_context).analysis_version()==1);
    check(StreamingAccess::invalidated(*next_context));
    corrected_executor_step(executor,*old_context,fixture,1);
    auto refresh=executor.pin_prepared_refresh(candidate);check(bool(refresh));
    check(executor.refresh_prepared_detached(refresh)==Status::ok && executor.register_prepared_refresh(refresh)==Status::ok);
    check(StreamingAccess::analyzer(*next_context).analysis_version()==2 && StreamingAccess::invalidated(*next_context));
    const auto before=StreamingAccess::analyzer(*old_context).output().history_frames;
    check(!StreamingAccess::analyzer(*old_context).copy_state_from(StreamingAccess::analyzer(*next_context)));
    check(StreamingAccess::analyzer(*old_context).output().history_frames==before);
    fixture.capture.plan=static_cast<const PreparedGraph*>(candidate.plan.get());fixture.capture.context=next_context.get();fixture.capture.other=old_context.get();
    next_context->set_numeric_failure_observer(CorrectedCapture::failed,&fixture.capture);
    check(executor.apply(std::move(candidate))==Status::ok);corrected_executor_step(executor,*next_context,fixture,2);
    check(fixture.capture.ports==all_streaming_ports && fixture.capture.receipts[0]->header.prepared_context_generation==2);
    check(fixture.capture.receipts[0]->header.analysis_version==3 && StreamingAccess::analyzer(*next_context).output().history_frames==3);
}
void corrected_refusal_and_unbound_clone_preserve_preupdate_state() {
    CorrectedFixture fixture;corrected_step(fixture,0);const auto raw=corrected_raw_projection(fixture);
    fixture.capture.reset();fixture.values[0]=std::numeric_limits<float>::quiet_NaN();
    check(fixture.submit(1).admission==NumericAdmission::Accepted);
    for(unsigned turns=0;!StreamingAccess::refused(*fixture.context);++turns){
        check(turns<100);fixture.context->ready_task_queue()->run_one();
        if(!StreamingAccess::refused(*fixture.context))fixture.commit();
    }
    const auto slot=StreamingAccess::streaming_slot(*fixture.context);const auto version=StreamingAccess::analyzer(*fixture.context).analysis_version();
    const auto before=StreamingAccess::snapshot(*fixture.context,slot);fixture.capture.before_failure=&before;fixture.drain();
    check(StreamingAccess::same_storage(before,StreamingAccess::snapshot(*fixture.context,slot)) && corrected_raw_projection(fixture)==raw);
    check(fixture.capture.failure_targets_checked && StreamingAccess::public_targets_match(*fixture.context,before,false));
    check(!StreamingAccess::invalidated(*fixture.context) && !fixture.capture.ports && fixture.capture.failures==1);
    const auto& header=fixture.capture.failure->header;
    check(header.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate && header.key_presence_mask==11 && !header.analysis_version && !(header.flags&1));
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==version && version==1);
    RuntimeContext clone(*fixture.context);check(!StreamingAccess::generation(clone) && StreamingAccess::invalidated(clone));
    const auto revision=clone.mutation_revision();fixture.values.fill(0);
    const NumericView view{&fixture.source,std::as_bytes(std::span(fixture.values)),{&fixture.plane,1},{64,1}};
    const auto refused=fixture.plan->submit_numeric_ports(1,0,{fixture.stamp(2),view},clone,fixture.capture.delivery);
    check(refused.admission==NumericAdmission::NotAccepted && !refused.ticket && clone.mutation_revision()==revision);
    check(StreamingAccess::analyzer(clone).analysis_version()==1 && !clone.has_pending_tasks());
}
void corrected_public_mutators_wait_for_the_whole_accepted_invocation() {
    CorrectedFixture fixture;corrected_step(fixture,0);
    fixture.capture.reset();check(fixture.submit(1).admission==NumericAdmission::Accepted);
    const auto slot=fixture.compute_without_ack(2);const auto revision=fixture.context->mutation_revision();
    const auto before=StreamingAccess::snapshot(*fixture.context,slot);const auto raw=corrected_raw_projection(fixture);
    std::vector<NodeId> changed;
    check(fixture.plan->clear_ingress(1,*fixture.context,changed)==Status::would_block && changed.empty());
    check(fixture.plan->rebase_local_producers(*fixture.context,13,99,17)==Status::would_block);
    check(!fixture.plan->marker_current(2,fixture.stamp(1),*fixture.context));
    ProjectionStorage inspected;fixture.plan->inspect_numeric_buffers(*fixture.context,ProjectionStorage::receive,&inspected);
    check(std::ranges::all_of(inspected.identities,[](const auto* identity){return !identity;}));
    check(fixture.context->mutation_revision()==revision && StreamingAccess::snapshot(*fixture.context,slot)==before);
    check(corrected_raw_projection(fixture)==raw && StreamingAccess::analyzer(*fixture.context).analysis_version()==2);
    fixture.drain();fixture.plan->inspect_numeric_buffers(*fixture.context,ProjectionStorage::receive,&inspected);inspected.verify();
    check(fixture.plan->clear_ingress(1,*fixture.context,changed)==Status::ok);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==2);
    corrected_step(fixture,2);
    check(fixture.capture.receipts[0]->header.analysis_version==3);
    check(StreamingAccess::analyzer(*fixture.context).output().history_frames==1);
}
void corrected_workspace_and_provider_reservation_participate_in_admission() {
    CorrectedFixture fixture;auto diagnostic=fixture.settings;diagnostic.streaming_rhythm_timing.reset();
    std::shared_ptr<const PreparedGraph> previous;std::unique_ptr<RuntimeContext> previous_context;
    check(PreparedGraph::prepare_numeric(fixture.definition,diagnostic,previous,previous_context)==Status::ok);
    const auto corrected=fixture.plan->memory_requirements(),legacy=previous->memory_requirements();
    // c=1,g=8 retained metadata payload only, not Engine/process RAM.
    check(corrected.scratch_bytes>=legacy.scratch_bytes+194352);
    check(corrected.state_bytes>=legacy.state_bytes+fixture.settings.streaming_rhythm_timing->reserved_bytes);
    const auto admission=fixture.plan->numeric_admission();check(admission && admission->peak_bytes);
    auto limited=fixture.settings;limited.resources.max_peak_bytes=admission->peak_bytes-1;
    const auto old_plan=previous;const auto* old_context=previous_context.get();
    check(PreparedGraph::prepare_numeric(fixture.definition,limited,previous,previous_context)!=Status::ok);
    check(previous==old_plan && previous_context.get()==old_context);
    std::printf("corrected streaming admitted state=%zu buffers=%zu scratch=%zu peak=%zu; not process peak RAM\n",
        corrected.state_bytes,corrected.buffer_bytes,corrected.scratch_bytes,admission->peak_bytes);
}
void controlled_field(ConfiguredProcessingNode& node,std::string key,ProcessingParameterValue value) {
    auto& fields=std::get<TransformProcessingParameters>(node.parameters).values;
    std::erase_if(fields,[&](const auto& field){return field.key==key;});
    fields.push_back({std::move(key),std::move(value)});
}
void controlled_route(ConfiguredProcessingNode& node,unsigned index,bool same_group) {
    const auto prefix="accent_"+std::to_string(index)+"_";
    controlled_field(node,prefix+"first",NumericLiteral{std::uint64_t(index && !same_group?32:0)});
    controlled_field(node,prefix+"count",NumericLiteral{std::uint64_t{1}});
    controlled_field(node,prefix+"kind",std::string(index && !same_group?"Hat":"Bass"));
    controlled_field(node,prefix+"provenance",NumericLiteral{std::uint64_t(index?102:101)});
    controlled_field(node,prefix+"group",NumericLiteral{std::uint64_t(index && !same_group?2:1)});
}
void controlled_definition(NumericProcessingGraph& definition,bool same_group=true) {
    auto& node=*std::find_if(definition.nodes.begin(),definition.nodes.end(),[](const auto& value){return value.id==2;});
    controlled_field(node,"accent_source_model",std::string("controlled-signatures.v1"));
    controlled_field(node,"accent_channel_count",NumericLiteral{std::uint64_t{2}});
    controlled_route(node,0,same_group);controlled_route(node,1,same_group);
}
void controlled_prepare(CorrectedFixture& fixture) {
    controlled_definition(fixture.definition);fixture.prepare();
    check(StreamingAccess::kernel(*fixture.context).rhythm_accents.get());
}
bool controlled_same_accent(const r::Accent& a,const r::Accent& b) {
    return a.t_obs==b.t_obs && a.strength==b.strength && a.kind==b.kind &&
        a.provenance==b.provenance && a.group==b.group && a.t_support==b.t_support;
}
struct ControlledSnapshot {
    std::array<r::Accent,256> events{};
    std::array<std::uint16_t,256> masks{};
    std::size_t count=0;
    explicit ControlledSnapshot(const detail::OperationKernelState& kernel) {
        const auto output=detail::rhythm_accent_observations(kernel);
        const auto views=detail::rhythm_accent_contributions(kernel);
        check(output.size()==views.size() && output.size()<=events.size());count=output.size();
        std::copy(output.begin(),output.end(),events.begin());std::copy(views.begin(),views.end(),masks.begin());
    }
    bool operator==(const ControlledSnapshot& other) const {
        return count==other.count && std::equal(events.begin(),events.begin()+count,other.events.begin(),controlled_same_accent) &&
            std::equal(masks.begin(),masks.begin()+count,other.masks.begin());
    }
};
r::Frame controlled_frame(std::span<const float> values,unsigned index) {
    r::Frame frame;frame.epoch=1;frame.profile=1;frame.sequence=index;frame.sample_index=std::uint64_t(index)*600;
    frame.sample_rate_hz=36000;frame.t_obs=double(index)/60;frame.t_ready=frame.t_pub=frame.t_obs;
    frame.features=values;return frame;
}
void controlled_materialize(detail::OperationKernelState& kernel,std::span<const float> values,unsigned index) {
    auto frame=controlled_frame(values,index);check(detail::materialize_rhythm_accents(kernel,frame)==Status::ok);
    check(frame.accents.has_value());detail::finish_rhythm_accents(kernel,true);
}
void controlled_cold_validation_is_atomic_and_storage_is_paid() {
    auto definition=verified_graph(false);std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
    check(!StreamingAccess::kernel(*context).rhythm_accents.get());const auto disabled=plan->memory_requirements();
    controlled_definition(definition);check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
    const auto enabled=plan->memory_requirements();
    check(enabled.scratch_bytes>=disabled.scratch_bytes+detail::RhythmAccentSourceSlot::reservation_bytes());
    const auto preserved=plan;const auto* old=context.get();const auto valid=definition;
    const std::array<ProcessingParameter,6> bad{{{"accent_source_model",std::string("future")},
        {"accent_channel_count",NumericLiteral{std::uint64_t{0}}},{"accent_0_count",NumericLiteral{std::uint64_t{65}}},
        {"accent_0_group",NumericLiteral{std::uint64_t{0}}},{"accent_1_kind",std::string("Hat")},
        {"accent_0_first",NumericLiteral{double{.5}}}}};
    for(const auto& item:bad){
        definition=valid;controlled_field(definition.nodes[1],item.key,item.value);
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)!=Status::ok);
        check(plan==preserved && context.get()==old);
    }
    controlled_definition(definition,false);
    controlled_field(definition.nodes[1],"accent_1_first",NumericLiteral{std::uint64_t{0}});
    check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)!=Status::ok);
    check(plan==preserved && context.get()==old);
}
void controlled_direct_prepare_refuses_duplicate_views_in_distinct_groups() {
    dsp_kernels::ControlledAccentConfig config;
    config.model=dsp_kernels::ControlledAccentSourceModel::ControlledSignaturesV1;
    config.feature_count=64;
    config.route_count=2;
    config.routes[0]={{0,1},r::Kind::Bass,101,1};
    config.routes[1]={{32,1},r::Kind::Hat,102,2};
    dsp_kernels::PreparedControlledAccents mapper;
    check(mapper.prepare(config));
    auto invalid=config;
    invalid.routes[1].band=invalid.routes[0].band;
    check(!mapper.prepare(invalid));
    check(mapper.config()==config);
}
void controlled_owned_retry_invalid_and_pending_copy() {
    auto definition=verified_graph(false);controlled_definition(definition);
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
    auto& operation=StreamingAccess::operation(*context);auto& kernel=StreamingAccess::kernel(*context);std::array<float,64> values{};
    controlled_materialize(kernel,values,0);values[0]=1;controlled_materialize(kernel,values,1);
    values[0]=0;controlled_materialize(kernel,values,2);detail::PreparedOperationKernel copied(operation);
    const ControlledSnapshot before(kernel);values[1]=std::numeric_limits<float>::quiet_NaN();
    auto invalid=controlled_frame(values,3);check(detail::materialize_rhythm_accents(kernel,invalid)==Status::invalid_argument);
    check(ControlledSnapshot(kernel)==before);values[1]=0;
    auto retry=controlled_frame(values,2);check(detail::materialize_rhythm_accents(kernel,retry)==Status::ok);
    check(retry.accents && ControlledSnapshot(kernel)==before);detail::finish_rhythm_accents(kernel,true);
    native_allocations=0;count_native_allocations=true;
    controlled_materialize(kernel,values,3);const ControlledSnapshot emitted(kernel);controlled_materialize(kernel,values,4);
    count_native_allocations=false;check(!native_allocations);
    check(emitted.count==1 && emitted.masks[0]==3 && emitted.events[0].provenance==101 && emitted.events[0].group==1);
    check(operation.copy_state_from(copied));controlled_materialize(kernel,values,3);check(ControlledSnapshot(kernel)==emitted);
    controlled_materialize(kernel,values,4);operation.reset();check(ControlledSnapshot(kernel).count==0);
    controlled_materialize(kernel,values,5);check(ControlledSnapshot(kernel).count==0);
}
void controlled_changed_model_copy_is_refused_before_raw_copy() {
    auto definition=verified_graph(false);controlled_definition(definition);
    std::shared_ptr<const PreparedGraph> a,b;std::unique_ptr<RuntimeContext> ac,bc;
    check(PreparedGraph::prepare_numeric(definition,profile(),a,ac)==Status::ok);
    controlled_definition(definition,false);check(PreparedGraph::prepare_numeric(definition,profile(),b,bc)==Status::ok);
    auto& source=StreamingAccess::operation(*ac);auto& target=StreamingAccess::operation(*bc);
    const auto history=StreamingAccess::analyzer(*bc).output().history_frames;
    check(!target.copy_state_from(source));check(StreamingAccess::analyzer(*bc).output().history_frames==history);
    check(!detail::rhythm_accent_copy_compatible(StreamingAccess::kernel(*bc),StreamingAccess::kernel(*ac)));
}
void controlled_source_boundaries_clear_pending_and_keep_explicit_empty() {
    auto definition=verified_graph(false);controlled_definition(definition);
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok);
    auto& kernel=StreamingAccess::kernel(*context);std::array<float,64> values{};
    for(unsigned change=0;change<4;++change){
        StreamingAccess::operation(*context).reset();values.fill(0);
        controlled_materialize(kernel,values,0);values[0]=1;controlled_materialize(kernel,values,1);
        values[0]=0;controlled_materialize(kernel,values,2);
        detail::OperationKernelState unchanged(kernel);controlled_materialize(unchanged,values,3);
        check(ControlledSnapshot(unchanged).count==1); // each boundary has real pending evidence
        auto frame=controlled_frame(values,change==0?4:3);
        if(change==1)frame.epoch=2;
        if(change==2)frame.profile=2;
        if(change==3)frame.saturated=true;
        check(detail::materialize_rhythm_accents(kernel,frame)==Status::ok);
        if(change==0)check(frame.discontinuity);
        check(frame.accents && frame.accents->empty());detail::finish_rhythm_accents(kernel,true);
        ++frame.sequence;frame.sample_index+=600;frame.t_obs+=1./60;frame.t_ready=frame.t_pub=frame.t_obs;
        frame.discontinuity=frame.saturated=false;
        check(detail::materialize_rhythm_accents(kernel,frame)==Status::ok);
        check(frame.accents && frame.accents->empty());detail::finish_rhythm_accents(kernel,true);
    }
}
void controlled_streaming_compatible_apply_copies_pending_source() {
    CorrectedFixture fixture,control;controlled_prepare(fixture);controlled_prepare(control);
    corrected_step(fixture,0);corrected_step(control,0);
    fixture.values[0]=control.values[0]=1;corrected_step(fixture,1);corrected_step(control,1);
    std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(fixture.definition,fixture.settings,next,context,fixture.plan.get(),fixture.context.get())==Status::ok);
    check(StreamingAccess::analyzer(*context).analysis_version()==2 && StreamingAccess::kernel(*context).rhythm_accents.get());
    fixture.plan=std::move(next);fixture.context=std::move(context);fixture.bind_capture();fixture.values[0]=control.values[0]=0;
    std::size_t emitted=0;
    for(unsigned index=2;index<6;++index){
        corrected_step(fixture,index);corrected_step(control,index);
        const ControlledSnapshot output(StreamingAccess::kernel(*fixture.context));emitted+=output.count;
        check(output==ControlledSnapshot(StreamingAccess::kernel(*control.context)));
        const auto& raw=StreamingAccess::analyzer(*fixture.context).output();
        check(raw.event_count==output.count);
        for(std::size_t i=0;i<raw.event_count;++i)check(raw.events[i].t_ready.has_value());
    }
    check(emitted==1);
}
void controlled_streaming_empty_and_unavailable_reset() {
    CorrectedFixture fixture;controlled_prepare(fixture);corrected_step(fixture,0);
    check(StreamingAccess::analyzer(*fixture.context).output().onset_channel_count==0);
    check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context)).count==0);
    fixture.values[0]=1;corrected_step(fixture,1);fixture.values[0]=0;corrected_step(fixture,2);
    fixture.capture.reset();fixture.capture.allow_control=true;
    check(fixture.submit(3,false,false).admission==NumericAdmission::Accepted);fixture.drain();
    check(fixture.capture.ports==all_streaming_ports && !fixture.capture.available && !fixture.capture.failures);
    check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context)).count==0);
    fixture.capture.allow_control=false;corrected_step(fixture,4);corrected_step(fixture,5);
    check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context)).count==0);
    check(StreamingAccess::analyzer(*fixture.context).output().history_frames==2);
}
void controlled_streaming_preflight_refusal_preserves_observer_batch() {
    CorrectedFixture fixture;controlled_prepare(fixture);corrected_step(fixture,0);
    fixture.values[0]=1;corrected_step(fixture,1);fixture.values[0]=0;corrected_step(fixture,2);corrected_step(fixture,3);
    const auto versions=StreamingAccess::versions(*fixture.context);const ControlledSnapshot before(StreamingAccess::kernel(*fixture.context));
    check(before.count==1 && before.masks[0]==3);
    StreamingAccess::last_version(*fixture.context,UINT64_MAX);fixture.capture.reset();
    check(fixture.submit(4).admission==NumericAdmission::Accepted);fixture.drain();
    check(fixture.capture.failure && fixture.capture.failure->header.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==4 && ControlledSnapshot(StreamingAccess::kernel(*fixture.context))==before);
    StreamingAccess::last_version(*fixture.context,versions[StreamingAccess::last_version_port]);
    // The failed source root was accepted; its sequence cannot be submitted a
    // second time. The next new source therefore has the ordinary cadence Gap.
    corrected_step(fixture,5);check(StreamingAccess::analyzer(*fixture.context).output().reset==r::Reset::Gap);
    check(StreamingAccess::analyzer(*fixture.context).output().history_frames==1);
}
void controlled_streaming_no_delivery_retains_accepted_pending_observer() {
    CorrectedFixture fixture,control;controlled_prepare(fixture);controlled_prepare(control);
    corrected_step(fixture,0);corrected_step(control,0);
    fixture.values[0]=control.values[0]=1;corrected_step(fixture,1);corrected_step(control,1);
    fixture.values[0]=control.values[0]=0;fixture.capture.reset();
    check(fixture.submit(2).admission==NumericAdmission::Accepted);fixture.compute_without_ack(3);corrected_step(control,2);
    const auto versions=StreamingAccess::versions(*fixture.context);StreamingAccess::last_version(*fixture.context,UINT64_MAX);fixture.drain();
    check(fixture.capture.failure && fixture.capture.failure->header.disposition==StreamingOutcomeDisposition::NoDeliveryMiss);
    check(StreamingAccess::analyzer(*fixture.context).analysis_version()==3);
    StreamingAccess::last_version(*fixture.context,versions[StreamingAccess::last_version_port]);
    for(unsigned index=3;index<6;++index){
        corrected_step(fixture,index);corrected_step(control,index);
        check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context))==ControlledSnapshot(StreamingAccess::kernel(*control.context)));
    }
    check(StreamingAccess::analyzer(*fixture.context).output().history_frames==6);
    check(StreamingAccess::analyzer(*fixture.context).output().reset==r::Reset::None);
}
void controlled_streaming_post_materialization_refusal_forces_gap() {
    CorrectedFixture fixture;controlled_prepare(fixture);corrected_step(fixture,0);
    fixture.values[0]=1;corrected_step(fixture,1);fixture.values[0]=0;corrected_step(fixture,2);
    r::Analyzer retained(StreamingAccess::analyzer(*fixture.context));
    // Deliberately corrupt only the private prepared Analyzer configuration so
    // the real execute path refuses AFTER controlled observations materialize.
    r::Config wrong;wrong.feature_count=96;wrong.feature_hop_samples=600;wrong.onset_channel_count=0;
    check(StreamingAccess::analyzer(*fixture.context).prepare(wrong,r::TempoRefinementMode::RefineWhenNeeded,fixture.settings.streaming_rhythm_timing->timing));
    fixture.capture.reset();check(fixture.submit(3).admission==NumericAdmission::Accepted);fixture.drain();
    check(fixture.capture.failure && fixture.capture.failure->header.disposition==StreamingOutcomeDisposition::RefusedBeforeUpdate);
    check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context)).count==0);
    StreamingAccess::analyzer(*fixture.context)=std::move(retained);
    // Inspect an owned copy at the contiguous rejected frame: this isolates
    // forced Gap from the ordinary source-sequence gap of the next new root.
    detail::OperationKernelState probe(StreamingAccess::kernel(*fixture.context));
    auto frame=controlled_frame(fixture.values,3);frame.epoch=7;frame.profile=11;frame.sequence+=23;
    frame.t_obs=window_content_time(fixture.stamp(3),36000,fixture.settings.streaming_rhythm_timing->timing.policy.window,{}).center_s;
    frame.t_ready.reset();frame.t_pub.reset();check(detail::materialize_rhythm_accents(probe,frame)==Status::ok);
    check(frame.discontinuity && frame.accents && frame.accents->empty());detail::finish_rhythm_accents(probe,true);
    corrected_step(fixture,4);check(StreamingAccess::analyzer(*fixture.context).output().reset==r::Reset::Gap);
    corrected_step(fixture,5);check(StreamingAccess::analyzer(*fixture.context).output().history_frames==2);
    check(ControlledSnapshot(StreamingAccess::kernel(*fixture.context)).count==0);
}
struct AccentIngressBatch {
    StreamingClock& clock;
    NumericSourceAcceptance accepted;
    std::array<float,64> values{};
    r::StageReceipt materialized;
    bool copied=false;
    static void admit(void* raw,const NumericSourceAcceptance& receipt) noexcept {
        auto& self=*static_cast<AccentIngressBatch*>(raw);
        check(!self.accepted.ingress_ticket);self.accepted=receipt;
    }
    static void output(void* raw,const NumericPortFrameView& event) {
        auto& self=*static_cast<AccentIngressBatch*>(raw);
        check(event.identity==self.accepted.source && event.status==Status::ok && !self.copied);
        const auto& view=std::get<NumericView>(event.frame.payload);
        for(std::size_t i=0;i<self.values.size();++i)check(load_element(view,{0,i,0},self.values[i])==Status::ok);
        self.materialized={StreamingClock::sample(&self.clock).ns,7,0};self.copied=true;
    }
};
struct IndependentAccentInputs {
    static constexpr std::uint64_t origin=UINT64_C(100000000000);
    static constexpr r::AccentSourceBindings bindings{{{6,102,2},{1,101,1}}};
    CorrectedFixture fixture;
    r::Analyzer consumer;
    r::Frame frame;
    explicit IndependentAccentInputs(unsigned index) {
        const auto source=fixture.definition.nodes.front();fixture.definition.nodes={source,source,source};
        fixture.definition.nodes[1].id=6;fixture.definition.nodes[2].id=7;fixture.definition.edges.clear();
        fixture.settings.streaming_rhythm_timing.reset();fixture.settings.ready_task_executor=nullptr;fixture.prepare();
        auto timing=fixture.timing_port(41)->timing;
        timing.policy.mapping.monotonic_origin_ns=origin;timing.policy.leases.fill(2);
        r::Config config;config.feature_hop_samples=600;
        check(consumer.prepare(config,r::TempoRefinementMode::PreliminaryOnly,timing,bindings));
        const auto stamp=fixture.stamp(index);
        frame.sample_rate_hz=36000;frame.epoch=stamp.epoch;frame.profile=11;frame.sequence=stamp.sequence;
        frame.sample_index=std::uint64_t(stamp.sample_begin);frame.t_obs=window_content_time(stamp,36000,{},{}).center_s;
    }
    r::AccentSourceReceipt receive(NodeId node,unsigned index,std::span<const float> payload,std::uint64_t offset,
        AccentIngressBatch& batch,const r::AccentSourceBinding& binding={}) {
        fixture.clock->now=origin+offset;
        const auto offer=StreamingClock::sample(fixture.clock.get());
        const auto stamp=fixture.stamp(index);
        const NumericView view{&fixture.source,std::as_bytes(payload),{&fixture.plane,1},{64,1}};
        fixture.context->set_numeric_source_acceptance_observer(AccentIngressBatch::admit,&batch);
        const auto status=fixture.plan->process_numeric_ports(node,{stamp,view},*fixture.context,{31,37},
            {AccentIngressBatch::output,nullptr,nullptr,&batch});
        fixture.context->set_numeric_source_acceptance_observer(nullptr);
        check(status==Status::ok && batch.copied && batch.accepted.ingress_ticket && batch.accepted.source==PortIdentity{node,0});
        const auto& admitted=batch.accepted.stamp;
        check(admitted.epoch==frame.epoch && admitted.sequence==frame.sequence && admitted.sample_begin==std::int64_t(frame.sample_index));
        const r::AccentSourceBinding actual{std::uint64_t(batch.accepted.source.node),binding.provenance,binding.group};
        check(!binding.source_id || actual==binding);
        return {actual,admitted.epoch,frame.profile,admitted.sequence,std::uint64_t(admitted.sample_begin),frame.t_obs,
            unsigned(batch.values[0]),{41,batch.accepted.ingress_ticket,std::uint64_t(admitted.sample_begin)+admitted.sample_count,
                offer.ns,127,0,1},batch.materialized,{StreamingClock::sample(fixture.clock.get()).ns,7,0}};
    }
    r::StageReceipt materialized(std::uint64_t offset) {
        fixture.clock->now=origin+offset;return {StreamingClock::sample(fixture.clock.get()).ns,7,0};
    }
    r::CompletionPort completions() {
        return {[](void* user,r::StreamingStage,std::uint64_t) noexcept -> r::StageReceipt {
            return {StreamingClock::sample(user).ns,7,0};},fixture.clock.get()};
    }
    r::PublicationPatch publication(std::uint64_t offset) {
        r::PublicationPatch patch;
        check(consumer.publication({41,20,1,11,15,{origin+offset,1,7,0},r::PublicationBoundary::OwnerCohortLinearization},patch));
        return patch;
    }
};
r::Accent independent_accent(const AccentIngressBatch& batch,const r::AccentSourceBinding& binding,r::Kind kind) {
    check(batch.values[0]==1);
    return {batch.values[1],batch.values[2],kind,binding.provenance,binding.group,batch.values[3]};
}
void reject_incomplete_accent_batch(IndependentAccentInputs& input,r::AnalysisTimingInput timing,r::CompletionPort& port,
    std::span<const r::AccentSourceReceipt> receipts) {
    const auto version=input.consumer.analysis_version();const auto calls=input.fixture.clock->calls.load();
    check(!input.consumer.analyze_observation(input.frame,timing,port,receipts).accepted);
    check(input.consumer.analysis_version()==version && input.fixture.clock->calls.load()==calls);
}
void independent_accent_sources_wait_for_both_receipts() {
    IndependentAccentInputs input(12);auto& clock=*input.fixture.clock;const auto& bindings=input.bindings;
    const std::array<float,64> empty{},a{1,.125f,.8f,.1875f},b{1,.1875f,.8f,.21875f};
    AccentIngressBatch primary{clock},strong{clock},hat{clock};
    const auto features=input.receive(7,12,empty,270000000,primary);
    const auto bass=input.receive(1,12,a,280000000,strong,bindings[1]);
    input.frame.features=primary.values;
    std::array<r::Accent,2> events{};
    events[1]=independent_accent(strong,bindings[1],r::Kind::Bass);
    input.frame.accents=std::span{events}.last(1);
    auto port=input.completions();r::AnalysisTimingInput timing{features.dependency,features.complete};
    reject_incomplete_accent_batch(input,timing,port,std::span(&bass,1));
    const auto weak=input.receive(6,12,b,310000000,hat,bindings[0]);
    events[0]=independent_accent(hat,bindings[0],r::Kind::Hat);
    input.frame.accents=events;
    const std::array complete{weak,bass};
    reject_incomplete_accent_batch(input,timing,port,complete);
    timing.input_ready=input.materialized(330000000);
    auto wrong=complete;wrong[0].source.source_id=1;reject_incomplete_accent_batch(input,timing,port,wrong);
    wrong=complete;wrong[0].dependency.ticket=bass.dependency.ticket;reject_incomplete_accent_batch(input,timing,port,wrong);
    wrong=complete;--wrong[0].sequence;reject_incomplete_accent_batch(input,timing,port,wrong);
    input.frame.accents=std::span{events}.last(1);reject_incomplete_accent_batch(input,timing,port,complete);
    input.frame.accents=events;check(input.consumer.analyze_observation(input.frame,timing,port,complete).accepted);
    const auto& output=input.consumer.output();check(output.event_count==2);
    check(controlled_same_accent(output.events[0].observation,events[1]) && controlled_same_accent(output.events[1].observation,events[0]));
    check(output.events[0].t_ready && std::abs(*output.events[0].t_ready-.28)<1e-12);
    check(output.events[1].t_ready && std::abs(*output.events[1].t_ready-.31)<1e-12);
    const auto publication=input.publication(340000000);
    check(std::abs(publication.estimates[5]-.33)<1e-12 && std::abs(publication.estimates[16]-2.1875)<1e-12);
    reject_incomplete_accent_batch(input,timing,port,complete);
}
void independent_accent_sources_attest_explicit_empty() {
    IndependentAccentInputs input(13);auto& clock=*input.fixture.clock;
    const auto& bindings=input.bindings;const std::array<float,64> empty{};
    AccentIngressBatch primary{clock},strong{clock},hat{clock};
    const auto features=input.receive(7,13,empty,330000000,primary);
    const auto bass=input.receive(1,13,empty,340000000,strong,bindings[1]);
    const auto weak=input.receive(6,13,empty,350000000,hat,bindings[0]);
    input.frame.features=primary.values;input.frame.accents=std::span<const r::Accent>{};
    const r::AnalysisTimingInput timing{features.dependency,input.materialized(360000000)};
    auto port=input.completions();reject_incomplete_accent_batch(input,timing,port,std::span(&bass,1));
    const std::array complete{weak,bass};check(input.consumer.analyze_observation(input.frame,timing,port,complete).accepted);
    check(input.consumer.output().event_count==0 && input.consumer.output().accent_events.reason==r::Reason::NoEvents);
    const auto publication=input.publication(370000000);
    check((std::uint32_t(publication.estimates[0])&((1U<<2)|(1U<<13)))==((1U<<2)|(1U<<13)));
    check(publication.estimates[20]==double(r::ExpiryScope::AllRequired));
}
}

int main() {
    controlled_cold_validation_is_atomic_and_storage_is_paid();
    controlled_direct_prepare_refuses_duplicate_views_in_distinct_groups();
    controlled_owned_retry_invalid_and_pending_copy();
    controlled_changed_model_copy_is_refused_before_raw_copy();
    controlled_source_boundaries_clear_pending_and_keep_explicit_empty();
    controlled_streaming_compatible_apply_copies_pending_source();
    controlled_streaming_empty_and_unavailable_reset();
    controlled_streaming_preflight_refusal_preserves_observer_batch();
    controlled_streaming_no_delivery_retains_accepted_pending_observer();
    controlled_streaming_post_materialization_refusal_forces_gap();
    independent_accent_sources_wait_for_both_receipts();
    independent_accent_sources_attest_explicit_empty();
    corrected_allocation_counter_has_real_aligned_and_ordinary_coverage();
    clipping_retains_raw_history();
    clipping_statistics_continuity();
    ring_and_unavailable();
    refuses_wrong_input();
    projection_storage_is_admitted_when_unconnected();
    factory_defaults_require_explicit_cadence();
    direct_features_equal_meaningful_history();
    configured_policy_reaches_prepared_analyzer();
    retired_rhythm_settings_are_rejected();
    core_pcm_energy_requires_exact_owner_clock();
    core_pcm_energy_does_not_activate_on_feature_only_route();
    corrected_adaptive_policy_reaches_prepared_analyzer();
    corrected_adaptive_policy_rejects_malformed_preparation();
    verified_interval_refusal_and_runtime_recovery();
    exact_hop_and_explicit_gap_restart_warmup();
    verified_sample_index_never_roundtrips_through_double();
    verified_cadence_is_explicit_prepare_configuration();
    corrected_cohort_is_one_atomic_owner_transaction();
    corrected_missing_clock_is_unavailable_without_raw_rollback();
    corrected_clock_fault_scope_is_context_and_pinned_binding();
    corrected_clock_fault_covers_all_nodes_on_the_context_binding();
    corrected_last_credit_failure_discards_all40_and_preserves_future_raw();
    corrected_layout_failure_without_observer_is_explicit_incomplete_coverage();
    corrected_retired_context_reports_only_its_old_failure_scope();
    corrected_stale_tokens_fail_inside_both_callback_kinds();
    corrected_explicit_control_has_no_analysis_key_or_counter_reuse();
    corrected_stale_cold_candidate_refreshes_a_fresh_target_and_new_namespace();
    corrected_refusal_and_unbound_clone_preserve_preupdate_state();
    corrected_public_mutators_wait_for_the_whole_accepted_invocation();
    corrected_workspace_and_provider_reservation_participate_in_admission();
    corrected_serial_owner_fence_rejects_later_backwards_input();
    corrected_shared_owner_fence_rejects_new_cross_node_input();
    corrected_earlier_independent_input_is_not_compared_to_later_arrival_max();
    corrected_missing_samples_preserve_the_known_owner_fence();
    corrected_zero_counter_has_known_presence_with_a_causal_origin();
}
