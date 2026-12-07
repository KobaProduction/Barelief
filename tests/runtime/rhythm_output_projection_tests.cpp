#include "../support/rhythm_output_projection_fixture.h"
#include "../support/rhythm_timing_fixture.h"
#include "../support/numeric_test_builders.h"
#include "../support/test_aligned_allocation.h"
#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <libs/dataflow_runtime/src/rhythm_output_projection.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <source_location>
#include <type_traits>

namespace {std::size_t allocations=0;}
void* operator new(std::size_t size) {
    ++allocations;
    if(auto* pointer=std::malloc(size?size:1))return pointer;
    std::abort();
}
void operator delete(void* pointer) noexcept {std::free(pointer);}
void operator delete(void* pointer,std::size_t) noexcept {std::free(pointer);}
void* operator new(std::size_t size,std::align_val_t alignment) {
    ++allocations;
    if(auto* pointer=test_allocation::allocate_aligned(size,std::size_t(alignment)))return pointer;
    std::abort();
}
void operator delete(void* pointer,std::align_val_t) noexcept {
    test_allocation::deallocate_aligned(pointer);
}
void operator delete(void* pointer,std::size_t,std::align_val_t alignment) noexcept {
    ::operator delete(pointer,alignment);
}
namespace {
using namespace domain;
using namespace signal_contracts;
using namespace dataflow_runtime;
namespace fixture=rhythm_projection_test;
constexpr FrameLimits frames{1,65536,1048576,65536,1024,65536};
constexpr ProcessingAdmissionLimits limits{64,128,20,32,1048576,4194304,frames};
constexpr std::array<std::array<std::size_t,2>,8> maximum_shapes{{
    {6,21},{42,9},{256,8},{256,1},{26,1},{2,9},{95,1},{6,1}
}};
void check(bool condition,const char* message,
           const std::source_location where=std::source_location::current()) {
    if(condition)return;
    std::fprintf(stderr,"rhythm projection line %u: %s\n",where.line(),message);
    std::exit(1);
}
void builder_check(bool condition,const char* message) {check(condition,message);}
NumericRuntimeProfile profile() {
    NumericRuntimeProfile value{limits,{{4194304,4194304,4194304,131072},0,16777216},
        {65536,8,1048576,1048576,1048576},{true,true,true}};
    value.music_enabled=true;
    return value;
}
ConfiguredProcessingNode analyzer_node(bool enabled=true) {
    ConfiguredProcessingNode node;
    check(bool(make_processing_node("RhythmAnalyzer",2,limits,node,
        NodeFactorySettings{32768,4096,256,512})),"factory provides the existing Analyzer");
    node.enabled=enabled;
    return node;
}
struct CodecFixture {
    std::array<OwnedProcessingContract,8> owners;
    std::array<NumericContract,8> contracts;
    std::array<PlaneLayout,8> planes;
    alignas(double) std::array<std::byte,23624> storage;
    std::array<MutableNumericView,8> targets;
    dataflow_runtime::detail::RhythmProjectionValidation validation;
    CodecFixture() {
        const auto node=analyzer_node();
        check(node.outputs.size()==20,"factory exposes the complete revision2 projection before codec setup");
        std::size_t offset=0;
        storage.fill(std::byte{0x5a});
        for(std::size_t index=0;index<8;++index) {
            owners[index]=node.outputs[index+12].contract;
            contracts[index]=std::get<NumericContract>(owners[index].view());
            const auto shape=maximum_shapes[index];
            const auto matrix=contracts[index].shape.rank==Rank::Matrix;
            planes[index]={0,{matrix?shape[1]*8:8,matrix?8u:0u}};
            const auto bytes=shape[0]*shape[1]*8;
            targets[index]={&contracts[index],std::span{storage}.subspan(offset,bytes),
                {&planes[index],1},shape};
            offset+=bytes;
        }
        check(offset==storage.size(),"test arena equals revision2 numeric capacity sum");
    }
    Status project(const fixture::r::Output& output,const fixture::r::PublicationPatch* patch=nullptr) {
        const auto before=allocations;
        const auto status=dataflow_runtime::detail::project_rhythm_output(output,targets,patch,&validation);
        check(allocations==before,"projection performs no ordinary/array/aligned C++ allocations");
        return status;
    }
    template<class T> T value(std::size_t index,std::size_t row,std::size_t column=0) const {
        T result{};
        check(load_element(targets[index].view(),{0,row,column},result)==Status::ok,
            "read a projected field with its authoritative dtype");
        return result;
    }
    auto actuals() const {
        std::array<std::array<std::size_t,2>,8> result;
        for(std::size_t index=0;index<8;++index)result[index]=targets[index].actual;
        return result;
    }
};
template<class T,std::size_t Count> void exact_values(const CodecFixture& codec,std::size_t index,
                                                     const std::array<T,Count>& expected) {
    const auto& view=codec.targets[index];
    const auto columns=view.contract->shape.rank==Rank::Matrix?view.actual[1]:1;
    check(view.actual[0]*columns==Count,"literal oracle covers every actual projected field");
    for(std::size_t at=0;at<Count;++at) {
        const auto actual=codec.value<T>(index,at/columns,at%columns);
        if(actual==expected[at])continue;
        if constexpr(std::is_integral_v<T>)std::fprintf(stderr,
            "port %zu element %zu: expected %llu, received %llu\n",index+12,at,
            static_cast<unsigned long long>(expected[at]),static_cast<unsigned long long>(actual));
        else std::fprintf(stderr,"port %zu element %zu: expected %.17g, received %.17g\n",
            index+12,at,expected[at],actual);
        check(false,"projection differs from literal RFC oracle");
    }
}
void rich_native_output_matches_literal_oracle() {
    CodecFixture codec;
    check(codec.project(fixture::rich_output())==Status::ok,"project one accepted rich native snapshot");
    exact_values(codec,0,fixture::expected_estimates);
    exact_values(codec,1,fixture::expected_alternatives);
    exact_values(codec,2,fixture::expected_events);
    exact_values(codec,3,fixture::expected_sequences);
    exact_values(codec,4,fixture::expected_state);
    exact_values(codec,5,fixture::expected_changes);
    exact_values(codec,6,fixture::expected_diagnostics);
    exact_values(codec,7,fixture::expected_octave);
}
void categorical_ids_are_explicit() {
    CodecFixture codec;
    auto output=fixture::rich_output();
    for(const auto item:fixture::status_codes) {
        output.tempo.status=item.native;output.octave.status=item.native;
        check(codec.project(output)==Status::ok,"project every native status");
        check(codec.value<double>(0,1,1)==double(item.expected) &&
            codec.value<double>(7,1)==double(item.expected),"stable status IDs for estimate and octave");
    }
    for(const auto item:fixture::reason_codes) {
        output.tempo.reason=item.native;output.octave.reason=item.native;
        check(codec.project(output)==Status::ok,"project every native reason");
        check(codec.value<double>(0,1,2)==double(item.expected) &&
            codec.value<double>(7,2)==double(item.expected),"stable reason IDs for estimate and octave");
    }
    for(const auto item:fixture::kind_codes) {
        output.events[0].observation.kind=item.native;
        check(codec.project(output)==Status::ok,"project every native event kind");
        check(codec.value<double>(2,0,2)==double(item.expected),"stable event kind IDs");
    }
    for(const auto item:fixture::schedule_codes) {
        output.schedule=item.native;
        check(codec.project(output)==Status::ok,"project every native schedule");
        check(codec.value<std::uint64_t>(6,7)==item.expected,"stable schedule IDs");
    }
    for(const auto item:fixture::reset_codes) {
        output.reset=item.native;
        check(codec.project(output)==Status::ok,"project every native reset");
        check(codec.value<std::uint64_t>(6,8)==item.expected,"stable reset IDs");
    }
}
void zero_max_shrink_and_grow_preserve_exact_counts() {
    CodecFixture codec;
    fixture::r::Output output;
    check(codec.project(output)==Status::ok,"zero rows accepted before any nonempty snapshot");
    check(codec.targets[1].actual==std::array<std::size_t,2>{0,9} &&
        codec.targets[2].actual==std::array<std::size_t,2>{0,8} &&
        codec.targets[3].actual==std::array<std::size_t,2>{0,1},"empty table geometry preserves columns");
    output.candidate_count=42;output.event_count=256;
    for(std::size_t index=0;index<256;++index) {
        output.events[index].sequence=UINT64_MAX-index;
        output.events[index].t_ready=0.;
    }
    check(codec.project(output)==Status::ok,"grow previously empty targets to contract maxima");
    check(codec.targets[1].actual==std::array<std::size_t,2>{42,9} &&
        codec.targets[2].actual==std::array<std::size_t,2>{256,8} &&
        codec.targets[3].actual==std::array<std::size_t,2>{256,1},"maximum actual row counts");
    check(codec.value<std::uint64_t>(3,255)==UINT64_MAX-255,"last bounded sequence stays exact");
    output.candidate_count=1;output.event_count=1;
    check(codec.project(output)==Status::ok,"shrink both tables in the same prepared storage");
    check(codec.targets[1].actual[0]==1 && codec.targets[2].actual[0]==1 &&
        codec.targets[3].actual[0]==1,"shrinking output hides retired rows");
    std::uint64_t hidden=0;
    check(load_element(codec.targets[3].view(),{0,1,0},hidden)!=Status::ok,"retired sequence row is inaccessible");
    output.candidate_count=0;output.event_count=0;
    check(codec.project(output)==Status::ok,"return to available empty geometry");
    output.candidate_count=42;output.event_count=256;
    check(codec.project(output)==Status::ok,"grow after shrink using contract capacity rather than previous actual");
    check(codec.targets[2].actual[0]==256 && codec.targets[3].actual[0]==256,"paired tables grow together");
    check(codec.value<std::uint64_t>(3,255)==UINT64_MAX-255,"growth restores the accepted snapshot order");
}
void absence_and_present_zero_have_distinct_masks() {
    CodecFixture codec;
    auto output=fixture::rich_output();
    check(codec.project(output)==Status::ok,"initial populated snapshot");
    output=fixture::r::Output{};
    check(codec.project(output)==Status::ok,"clear all earlier optional fields");
    exact_values(codec,4,std::array<double,26>{});
    exact_values(codec,5,std::array<double,18>{});
    exact_values(codec,7,std::array<double,6>{});
    for(std::size_t row=0;row<6;++row) {
        for(std::size_t column=0;column<18;++column)
            check(codec.value<double>(0,row,column)==0,"absent estimate optionals are canonical zero");
        check(codec.value<double>(0,row,18)==0 && codec.value<double>(0,row,19)==12 &&
            codec.value<double>(0,row,20)==0,"kind1 has unavailable diagnostic-only physical timing and unknown expiry scope");
    }
    output.tempo.score=0;output.tempo.t_obs=0;output.tempo.t_ready=0;output.tempo.age_s=0;
    output.tempo.t_pub=0.;
    output.bpm=0;output.period_s=0;output.grid_period_s=0;output.grid_phase_s=0;output.next_beat_s=0;
    output.bpm_per_s=0;output.raw_support=0;output.periodicity=0;output.last_acf_t_obs=0;
    output.octave.chosen_bpm=0;output.octave.gap=0;
    check(codec.project(output)==Status::ok,"legitimate present zeros remain present");
    check(codec.value<double>(0,1,0)==31,"raw estimate presence bits including publication survive present zero");
    check(codec.value<double>(4,0)==511,"all state presence bits survive present zero");
    check(codec.value<double>(7,0)==3,"both octave presence bits survive present zero");
    output.tempo.t_pub.reset();
    check(codec.project(output)==Status::ok,"missing publication does not invalidate diagnostic kind1");
    check(codec.value<double>(0,1,0)==15 && codec.value<double>(0,1,7)==0,
        "absent publication clears bit4 while preserving the other real zero optionals");
}
void atomic_refusal(const fixture::r::Output& invalid) {
    CodecFixture codec;
    check(codec.project(fixture::rich_output())==Status::ok,"seed output before a refused projection");
    const auto before=codec.storage;
    const auto actual=codec.actuals();
    auto rejected=invalid;
    rejected.accent_events.t_pub=fixture::published+16;
    check(codec.project(rejected)!=Status::ok,"malformed native output is refused");
    check(codec.storage==before,"refusal leaves every output payload unchanged");
    check(codec.actuals()==actual,"refusal leaves every actual shape unchanged");
}
void invalid_counts_and_enums_are_refused_atomically() {
    auto output=fixture::rich_output();
    output.candidate_count=43;atomic_refusal(output);
    output=fixture::rich_output();output.event_count=257;atomic_refusal(output);
    output=fixture::rich_output();output.onset_channel_count=9;atomic_refusal(output);
    output=fixture::rich_output();output.tempo.status=static_cast<fixture::r::Status>(99);atomic_refusal(output);
    output=fixture::rich_output();output.tempo.reason=static_cast<fixture::r::Reason>(99);atomic_refusal(output);
    output=fixture::rich_output();output.events[1].observation.kind=static_cast<fixture::r::Kind>(99);atomic_refusal(output);
    output=fixture::rich_output();output.schedule=static_cast<fixture::r::Schedule>(99);atomic_refusal(output);
    output=fixture::rich_output();output.reset=static_cast<fixture::r::Reset>(99);atomic_refusal(output);
    output=fixture::rich_output();output.octave.status=static_cast<fixture::r::Status>(99);atomic_refusal(output);
    output=fixture::rich_output();output.octave.reason=static_cast<fixture::r::Reason>(99);atomic_refusal(output);
}
void nonfinite_estimates_are_refused_atomically() {
    for(const auto bad:std::array{NAN,INFINITY,-INFINITY}) {
        auto output=fixture::rich_output();
        output.tempo.score=bad;atomic_refusal(output);
        output=fixture::rich_output();output.tempo.t_pub=bad;atomic_refusal(output);
        for(const auto field:std::array{&fixture::r::Estimate::t_obs,&fixture::r::Estimate::t_ready,
                                       &fixture::r::Estimate::age_s}) {
            output=fixture::rich_output();
            output.tempo.*field=double(bad);atomic_refusal(output);
        }
    }
}
void nonfinite_alternatives_and_events_are_refused_atomically() {
    for(const auto bad:std::array{NAN,INFINITY,-INFINITY}) {
        auto output=fixture::rich_output();
        for(const auto field:std::array{&fixture::r::Candidate::bpm,&fixture::r::Candidate::score,
            &fixture::r::Candidate::ioi,&fixture::r::Candidate::acf,
            &fixture::r::Candidate::phase_support,&fixture::r::Candidate::phase_penalty}) {
            output=fixture::rich_output();output.candidates[1].*field=bad;atomic_refusal(output);
        }
        output=fixture::rich_output();output.candidates[1].period_s=bad;atomic_refusal(output);
        output=fixture::rich_output();output.candidates[1].t_obs=double(bad);atomic_refusal(output);
        output=fixture::rich_output();output.events[1].observation.t_obs=bad;atomic_refusal(output);
        output=fixture::rich_output();output.events[1].observation.strength=bad;atomic_refusal(output);
        output=fixture::rich_output();output.events[1].t_ready=bad;atomic_refusal(output);
    }
}
void missing_event_ready_is_unavailable_without_partial_writes() {
    CodecFixture codec;
    auto output=fixture::rich_output();
    check(codec.project(output)==Status::ok,"seed before missing mandatory event readiness");
    const auto before=codec.storage;
    const auto actual=codec.actuals();
    output.tempo.score=.125f;output.candidate_count=1;output.event_count=1;
    output.events[0].t_ready.reset();
    check(codec.project(output)==Status::unavailable,"missing event readiness is unavailable, never encoded as zero");
    check(codec.storage==before && codec.actuals()==actual,"missing readiness cannot partially update any payload or shape");
    output.event_count=0;
    check(codec.project(output)==Status::ok,"retired unavailable event storage is ignored for available-empty output");
    check(codec.targets[2].actual[0]==0 && codec.targets[3].actual[0]==0,"empty events and sequences remain paired");
    output.event_count=1;output.events[0].observation.t_obs=0;output.events[0].t_ready=0.;
    check(codec.project(output)==Status::ok,"a causally valid known zero event readiness is available");
    check(codec.value<double>(2,0,0)==0 && codec.value<double>(2,0,6)==0 &&
        codec.value<std::uint64_t>(3,0)==UINT64_C(9007199254740993),"known zero timing preserves exact UInt64 event identity");
}
void nonfinite_state_changes_and_octave_are_refused_atomically() {
    for(const auto bad:std::array{NAN,INFINITY,-INFINITY}) {
        auto output=fixture::rich_output();
        for(const auto field:std::array{&fixture::r::Output::bpm,&fixture::r::Output::bpm_per_s,
            &fixture::r::Output::raw_support,&fixture::r::Output::periodicity}) {
            output=fixture::rich_output();output.*field=bad;atomic_refusal(output);
        }
        for(const auto field:std::array{&fixture::r::Output::period_s,&fixture::r::Output::grid_period_s,
            &fixture::r::Output::grid_phase_s,&fixture::r::Output::next_beat_s,&fixture::r::Output::last_acf_t_obs}) {
            output=fixture::rich_output();output.*field=double(bad);atomic_refusal(output);
        }
        output=fixture::rich_output();output.activity=bad;atomic_refusal(output);
        output=fixture::rich_output();output.onset_contrast=bad;atomic_refusal(output);
        for(const auto field:std::array{&fixture::r::Change::from_bpm,&fixture::r::Change::to_bpm,
                                       &fixture::r::Change::spread}) {
            output=fixture::rich_output();output.change.*field=bad;atomic_refusal(output);
        }
        output=fixture::rich_output();output.change.point_s=bad;atomic_refusal(output);
        output=fixture::rich_output();output.change.confirm_s=bad;atomic_refusal(output);
        output=fixture::rich_output();output.octave.chosen_bpm=bad;atomic_refusal(output);
        output=fixture::rich_output();output.octave.gap=bad;atomic_refusal(output);
    }
}
void invalid_last_target_prevents_all_output_writes() {
    CodecFixture codec;
    auto output=fixture::rich_output();
    check(codec.project(output)==Status::ok,"seed before target refusal");
    const auto before=codec.storage;
    const auto actual=codec.actuals();
    output.tempo.score=.125f;output.candidate_count=1;output.event_count=1;
    const auto complete=codec.targets[7].storage;
    codec.targets[7].storage=complete.first(complete.size()-1);
    check(codec.project(output)!=Status::ok,"short final target refuses the whole projection");
    check(codec.storage==before && codec.actuals()==actual,"short final target cannot partially publish preceding tables");
    codec.targets[7].storage=complete;
    codec.contracts[7].dtype=DType::Float32;
    check(codec.project(output)!=Status::ok,"wrong final target dtype refuses the whole projection");
    check(codec.storage==before && codec.actuals()==actual,"dtype refusal cannot modify preceding tables");
    codec.contracts[7].dtype=DType::Float64;
    codec.planes[7].stride_bytes[0]=16;
    check(codec.project(output)!=Status::ok,"invalid final layout refuses the whole projection");
    check(codec.storage==before && codec.actuals()==actual,"layout refusal leaves payload and actuals unchanged");
}
void wrong_target_count_is_refused_atomically() {
    CodecFixture codec;
    const auto before=codec.storage;
    const auto actual=codec.actuals();
    const auto output=fixture::rich_output();
    check(dataflow_runtime::detail::project_rhythm_output(output,std::span{codec.targets}.first(7))!=Status::ok,
        "seven targets cannot publish a partial schema");
    check(codec.storage==before && codec.actuals()==actual,"short target list leaves all output storage unchanged");
    std::array<MutableNumericView,9> excess;
    std::copy(codec.targets.begin(),codec.targets.end(),excess.begin());
    check(dataflow_runtime::detail::project_rhythm_output(output,excess)!=Status::ok,"projection requires exactly eight targets");
    check(codec.storage==before && codec.actuals()==actual,"excess target list leaves all output storage unchanged");
}
void inactive_and_kernel_local_fields_do_not_change_projection() {
    CodecFixture codec;
    auto output=fixture::rich_output();
    output.previous_episode.present=false;
    check(codec.project(output)==Status::ok,"seed the accepted projection");
    const auto before=codec.storage;
    output.candidates[2].bpm=NAN;
    output.events[2].observation.strength=NAN;
    output.previous_episode.from_bpm=NAN;
    output.candidates[0].phase=NAN;
    output.tracking_start_s=NAN;
    check(codec.project(output)==Status::ok,"inactive rows and unexported debug fields are outside this codec");
    check(codec.storage==before,"projection depends only on active required-J fields");
}
ConfiguredProcessingNode feature_source(const ConfiguredProcessingNode& analyzer) {
    auto input=std::get<NumericContract>(analyzer.inputs[0].contract.view());
    input.shape={Rank::Vector,{Axis::Band,Axis::None},{ExtentBounds{64,64},ExtentBounds{}}};
    input.semantic=Semantic::Numeric;
    const auto port=numeric_test_builders::port(0,PortDirection::Output,input,
        frames,65536,builder_check,"own Float32 feature source");
    return numeric_test_builders::node(1,"NetworkInput",EndpointProcessingParameters{},{},{port});
}
NumericProcessingGraph projection_graph(bool enabled=true) {
    auto analyzer=analyzer_node(enabled);
    auto source=feature_source(analyzer);
    const auto input=std::get<NumericContract>(source.outputs[0].contract.view());
    ConfiguredProcessingNode history;
    check(bool(make_processing_node("Spectrogram",3,limits,history,
        NodeFactorySettings{32768,4096,256,512})),"factory provides real History");
    check(bool(configure_processing_input(history,input,limits)),"configure real History input");
    check(bool(configure_processing_input(analyzer,history.outputs[0].contract.view(),limits)),
        "configure Analyzer from real History output");
    check(analyzer.outputs.size()==20,"configured Analyzer exposes every projection port");
    auto graph=numeric_test_builders::graph("rhythm-projection",{1,60},
        {source,history,analyzer},{{1,3,0,0},{3,2,0,0}});
    for(PortId port=12;port<20;++port) {
        const auto sink=numeric_test_builders::node(100+port,"NetworkOutput",EndpointProcessingParameters{},
            {{0,PortDirection::Input,analyzer.outputs[port].contract}},{});
        graph.nodes.push_back(sink);
        graph.edges.push_back({2,100+port,port,0});
    }
    return graph;
}
void schema_preserves_legacy_and_admits_zero_rows() {
    const auto graph=projection_graph();
    const auto& outputs=graph.nodes[2].outputs;
    check(outputs.size()==20,"append eight ports after the twelve existing diagnostics");
    for(std::size_t port=0;port<12;++port) {
        const auto contract=std::get<NumericContract>(outputs[port].contract.view());
        check(outputs[port].id==port && contract.dtype==DType::Float32 &&
            contract.shape.rank==Rank::Scalar,"legacy port order and Float32 scalar contract");
    }
    for(std::size_t index=0;index<8;++index) {
        const auto contract=std::get<NumericContract>(outputs[index+12].contract.view());
        const auto integral=index==3 || index==6;
        const auto matrix=index==0 || index==1 || index==2 || index==5;
        const auto variable=index==1 || index==2 || index==3;
        check(contract.dtype==(integral?DType::UInt64:DType::Float64),"authoritative projection dtype");
        check(contract.shape.rank==(matrix?Rank::Matrix:Rank::Vector),"projection matrix/vector rank");
        check(contract.shape.extents[0]==ExtentBounds{variable?0:maximum_shapes[index][0],
            maximum_shapes[index][0]},"zero minima only on variable row tables");
        check(contract.shape.extents[1]==ExtentBounds{maximum_shapes[index][1],
            maximum_shapes[index][1]},"fixed projection columns");
        check(contract.unit==NumericUnit::Values,"mixed-column container uses Values");
        if(matrix)check(contract.shape.axes==std::array{Axis::Declared,Axis::Declared},
            "mixed-column matrices use declared axes");
    }
}
struct Captured {
    FrameStamp stamp;
    Status status=Status::unavailable;
    DType dtype=DType::Float64;
    std::array<std::size_t,2> actual{};
    std::array<double,2048> floating{};
    std::array<std::uint64_t,256> integers{};
    std::size_t calls=0;
    void receive(const NumericPortFrameView& event) {
        ++calls;stamp=event.frame.stamp;status=event.status;
        const auto& view=std::get<NumericView>(event.frame.payload);
        check(validate_view(event.frame,frames)==event.status,"real edge delivers a valid numeric frame");
        dtype=view.contract->dtype;actual=view.actual;
        if(!stamp.available)return;
        const auto columns=view.contract->shape.rank==Rank::Matrix?actual[1]:1;
        for(std::size_t row=0;row<actual[0];++row)for(std::size_t column=0;column<columns;++column) {
            const auto offset=row*columns+column;
            if(dtype==DType::UInt64) {
                check(offset<integers.size(),"bounded integer observation storage");
                check(load_element(view,{0,row,column},integers[offset])==Status::ok,"read exact UInt64 edge");
            } else {
                check(offset<floating.size(),"bounded Float64 observation storage");
                check(load_element(view,{0,row,column},floating[offset])==Status::ok,"read authoritative Float64 edge");
            }
        }
    }
};
struct GraphObservation {
    std::array<Captured,8> ports;
    static void receive(void* user,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Input || event.identity.node<112 || event.identity.node>119)return;
        auto& self=*static_cast<GraphObservation*>(user);
        self.ports[std::size_t(event.identity.node-112)].receive(event);
    }
    void reset_calls() {for(auto& port:ports)port.calls=0;}
};
bool same_stamp(const FrameStamp& left,const FrameStamp& right) {
    return left.sequence==right.sequence && left.generation==right.generation &&
        left.epoch==right.epoch && left.graph_revision==right.graph_revision &&
        left.source_sequence==right.source_sequence && left.producer_epoch==right.producer_epoch &&
        left.timestamp_ticks==right.timestamp_ticks && left.stream_id==right.stream_id &&
        left.available==right.available && left.discontinuity==right.discontinuity &&
        left.sample_begin==right.sample_begin && left.sample_count==right.sample_count &&
        left.latency_samples==right.latency_samples && left.has_sample_interval==right.has_sample_interval &&
        left.latency_seconds==right.latency_seconds &&
        left.frequency_dependent_latency==right.frequency_dependent_latency;
}
struct GraphFixture {
    NumericProcessingGraph definition;
    NumericContract contract;
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    std::array<float,64> storage{};
    PlaneLayout plane{0,{sizeof(float),0}};
    GraphObservation observation;
    explicit GraphFixture(bool enabled=true):definition(projection_graph(enabled)),
        contract(std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view())) {
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,context)==Status::ok,
            "prepare bounded graph with all eight outputs connected");
    }
    void reprepare(bool enabled) {
        const auto previous_plan=plan;
        auto previous_context=std::move(context);
        definition.nodes[2].enabled=enabled;
        check(PreparedGraph::prepare_numeric(definition,profile(),plan,context,
            previous_plan.get(),previous_context.get())==Status::ok,
            "prepare the next graph generation");
    }
    void step(unsigned sequence,bool available=true,bool discontinuity=false) {
        observation.reset_calls();
        NumericView view{&contract,std::as_bytes(std::span{storage}),{&plane,1},{64,1}};
        if(!available)view.storage={};
        FrameStamp stamp;
        stamp.sequence=sequence;stamp.epoch=1;stamp.producer_epoch=1;
        stamp.stream_id="rhythm-projection-source";
        stamp.available=available;stamp.discontinuity=discontinuity;
        stamp.timestamp_ticks=std::int64_t(std::llround(double(sequence)*32768/60));
        const auto before=allocations;
        const auto status=plan->process_numeric_ports(1,{stamp,view},*context,{},
            {nullptr,GraphObservation::receive,nullptr,&observation});
        check(allocations==before,"processing through all eight sinks performs no C++ allocations");
        check(status==Status::ok || (!available && status==Status::unavailable),"process real feature frame");
        for(const auto& port:observation.ports)check(port.calls==1,"one actual frame per connected sink");
    }
};
void check_event_pair(const GraphObservation& observed) {
    const auto& events=observed.ports[2];
    const auto& sequences=observed.ports[3];
    check(events.actual[0]==sequences.actual[0],"event and sequence row counts are coherent");
    check(same_stamp(events.stamp,sequences.stamp),"event and sequence frames share every stamp field");
    check(events.actual[0]<=256,"event pair stays bounded");
    if(!events.stamp.available)return;
    check(observed.ports[6].integers[12]==events.actual[0],
        "diagnostic event_count describes this same accepted snapshot");
    check(observed.ports[6].integers[11]==observed.ports[1].actual[0],
        "diagnostic candidate_count describes this same accepted snapshot");
    check(observed.ports[6].integers[13]==1,"time identity is explicitly SourceStampProjection");
    check(observed.ports[6].integers[14]==2,"diagnostic kind1 still uses the explicit schema2 geometry");
}
void available_empty_travels_through_real_edges() {
    GraphFixture graph;
    graph.step(0);
    for(const auto& port:graph.observation.ports)
        check(port.status==Status::ok && port.stamp.available,"Unknown estimates still have available projection frames");
    check(graph.observation.ports[1].actual==std::array<std::size_t,2>{0,9},"zero alternatives remain an available empty matrix");
    check(graph.observation.ports[2].actual==std::array<std::size_t,2>{0,8},"zero events remain an available empty matrix");
    check(graph.observation.ports[3].actual==std::array<std::size_t,2>{0,1},"zero sequences remain an available empty vector");
    check_event_pair(graph.observation);
    graph.step(1,false);
    for(const auto& port:graph.observation.ports)
        check(port.status==Status::unavailable && !port.stamp.available,"unavailable input differs from available-empty output");
    check_event_pair(graph.observation);
    graph.step(2);
    check(graph.observation.ports[2].stamp.available && graph.observation.ports[2].actual[0]==0,
        "fresh valid input restores an available empty table");
}
unsigned publish_current_native_events(GraphFixture& graph,unsigned first_frame=0) {
    for(unsigned offset=0;offset<180;++offset) {
        const auto frame=first_frame+offset;
        graph.storage.fill(offset%30==0?.875f:0.f);
        graph.step(frame);
        check_event_pair(graph.observation);
        const auto& events=graph.observation.ports[2];
        if(!events.actual[0])continue;
        check(events.stamp.available && events.status==Status::ok,
            "boundary starts with an available native event table from the current invocation");
        check(events.stamp.timestamp_ticks==std::int64_t(std::llround(double(frame)*32768/60)),
            "nonempty event snapshot belongs to the last submitted source time");
        return frame;
    }
    check(false,"bounded spectral feature pulses must publish current native events");
    return 0;
}
void reset_and_disabled_never_publish_stale_events() {
    GraphFixture graph;
    const auto event_frame=publish_current_native_events(graph);
    check(graph.observation.ports[2].actual[0]>0,"reset starts immediately after a nonempty current native event snapshot");
    graph.storage.fill(0);
    graph.step(event_frame+1,true,true);
    check(graph.observation.ports[2].actual[0]==0 && graph.observation.ports[3].actual[0]==0,
        "source discontinuity clears both members of the earlier event table");
    check_event_pair(graph.observation);
    GraphFixture disabled(false);
    disabled.step(0);
    for(const auto& port:disabled.observation.ports)
        check(!port.stamp.available && port.status==Status::unavailable,"disabled Analyzer cannot expose projection rows");
}
void graph_replacement_clears_disabled_and_unavailable_state() {
    GraphFixture graph;
    const auto event_frame=publish_current_native_events(graph);
    check(graph.observation.ports[2].actual[0]>0,"replacement starts immediately after a nonempty current native event snapshot");
    graph.reprepare(false);
    graph.storage.fill(0);
    graph.step(event_frame+1);
    for(const auto& port:graph.observation.ports)
        check(!port.stamp.available && port.status==Status::unavailable,"replacement with disabled Analyzer hides prior rows");
    check_event_pair(graph.observation);
    graph.reprepare(true);
    graph.step(event_frame+2);
    check(graph.observation.ports[2].stamp.available && graph.observation.ports[2].actual[0]==0 &&
        graph.observation.ports[3].actual[0]==0,"re-enabled generation starts without retired native events");
    const auto recovery_event_frame=publish_current_native_events(graph,event_frame+3);
    check(graph.observation.ports[2].actual[0]>0,
        "unavailable marker follows a fresh nonempty current native event snapshot");
    graph.step(recovery_event_frame+1,false);
    check(!graph.observation.ports[2].stamp.available,"unavailable marker clears the working generation");
    graph.storage.fill(0);
    graph.step(recovery_event_frame+2);
    check(graph.observation.ports[2].stamp.available && graph.observation.ports[2].actual[0]==0 &&
        graph.observation.ports[3].actual[0]==0,"valid recovery cannot expose pre-marker events");
}
fixture::r::Output corrected_literal_raw() {
    fixture::r::Output raw;
    raw.accent_events.reason=fixture::r::Reason::NoEvents;
    raw.tempo.status=fixture::r::Status::Determined;raw.rhythm_grid.status=fixture::r::Status::Determined;
    raw.tempo_dynamics.status=fixture::r::Status::Ambiguous;raw.tempo_dynamics.reason=fixture::r::Reason::Weak;
    raw.evidence.status=fixture::r::Status::Determined;raw.diagnostics.status=fixture::r::Status::Determined;
    raw.bpm=120;raw.period_s=.5;raw.grid_period_s=.5;raw.grid_phase_s=0;raw.bpm_per_s=2;
    return raw;
}
void corrected_literal_role(fixture::r::PublicationPatch& patch,unsigned role) {
    constexpr std::array statuses{0.,2.,2.,1.,2.,2.},reasons{1.,0.,0.,5.,0.,0.};
    const bool diagnostic=role>=4;
    const std::array<double,21> row{diagnostic?8190.:32766.,statuses[role],reasons[role],0,0,0,.60,.60,
        0,0,0,0,0,0,.59,.61,diagnostic?0.:1.,diagnostic?0.:1.,diagnostic?4.:1.,0,diagnostic?3.:1.};
    std::copy(row.begin(),row.end(),patch.estimates.begin()+role*21);
    const std::array<std::uint64_t,10> receipt{UINT64_C(9007199254740995),0,0,0,0,0,0,
        diagnostic?15999U:8191U,diagnostic?0:UINT64_C(9007199254740996),diagnostic?0:UINT64_C(9007199254740995)};
    std::copy(receipt.begin(),receipt.end(),patch.diagnostics.begin()+35+role*10);
}
fixture::r::PublicationPatch corrected_literal_patch() {
    fixture::r::PublicationPatch patch;
    patch.available=true;
    const std::array<std::uint64_t,35> common{0,0,0,0,0,0,0,3,0,0,0,0,0,2,2,
        UINT64_C(9007199254740993),UINT64_C(9007199254740994),UINT64_C(9007199254740995),17,1023,
        100,0,200,0,600000000,0,1,1,1,1,1,1,0,1,1};
    std::copy(common.begin(),common.end(),patch.diagnostics.begin());
    for(unsigned role=0;role<6;++role)corrected_literal_role(patch,role);
    // Independent conservative literals; neither G nor its interval helper is
    // used to manufacture this codec oracle.
    patch.state={8388159,120,.5,.5,0,1,2,0,0,0,0,0,1,.5,.59,.61,.99,1.01,.49,.51,.10,
        .3799999999999999,.4200000000000001,.40,0,.01};
    patch.legacy={0,120,0,2,0,1,2,0,0,0,0,2};patch.legacy_present=2794;
    return patch;
}
fixture::r::PublicationPatch visibility_unproved_literal() {
    auto patch=corrected_literal_patch();
    patch.diagnostics[27]=0;patch.diagnostics[31]=3;patch.diagnostics[32]=7;patch.diagnostics[34]=0;
    patch.state[0]=double(std::uint32_t(patch.state[0])&~16U);patch.state[5]=0;
    patch.legacy_present&=~std::uint16_t(1U<<5);patch.legacy[5]=0;
    // Known numeric zero is not a justification of an UNKNOWN consumer boundary.
    return patch;
}
fixture::r::PublicationPatch partial_receipts_literal() {
    auto patch=visibility_unproved_literal();auto row=std::span(patch.estimates).first(21);
    row[0]=8190;row[16]=0;row[17]=0;row[18]=3;row[19]=5;row[20]=0;
    patch.diagnostics[42]=639;patch.diagnostics[43]=0;patch.diagnostics[44]=0;
    return patch;
}
const char* projection_failure_name(dataflow_runtime::detail::RhythmProjectionFailure failure) {
    constexpr std::array names{"None","PatchUnavailable","RawOutput","PatchFinite","EstimateMask","EstimateCategories",
        "ReceiptPresence","ExpiryPresence","TemporalCombination","RoleClockLinks","GlobalPresence","StatePresence",
        "StateGating","LegacyGating","Changes","Octave","CommonPublication","TimelyPrerequisites","RawPatchCoherence",
        "EventReadiness","Targets"};
    const auto index=std::size_t(failure);return index<names.size()?names[index]:"UnknownFailure";
}
template<class T,std::size_t N> void report_projection_array(const char* name,const std::array<T,N>& values) {
    std::fprintf(stderr,"%s:",name);
    for(const auto value:values){
        if constexpr(std::is_integral_v<T>)std::fprintf(stderr," %llu",static_cast<unsigned long long>(value));
        else std::fprintf(stderr," %.17g",double(value));
    }
    std::fputc('\n',stderr);
}
void report_corrected_projection(const CodecFixture& codec,const fixture::r::Output& raw,
    const fixture::r::PublicationPatch& patch,Status status,std::source_location caller) {
    std::fprintf(stderr,"corrected projection status=%u available=%u failure=%s(%u) role=%u caller=%s:%u %s\n",
        unsigned(status),unsigned(patch.available),projection_failure_name(codec.validation.failure),unsigned(codec.validation.failure),
        codec.validation.role,caller.file_name(),caller.line(),caller.function_name());
    std::fprintf(stderr,"raw history=%u changes=%u cost=%u possible=%u candidates=%zu events=%zu scheduleEnum=%u resetEnum=%u\n",
        raw.history_frames,raw.positive_changes,raw.cost_units,raw.possible_cost_units,raw.candidate_count,raw.event_count,
        unsigned(raw.schedule),unsigned(raw.reset));
    report_projection_array("estimates",patch.estimates);report_projection_array("diagnostics",patch.diagnostics);
    report_projection_array("state",patch.state);report_projection_array("legacy",patch.legacy);
    report_projection_array("changes",patch.changes);report_projection_array("octave",patch.octave);
    std::fprintf(stderr,"legacy_present=%u\n",unsigned(patch.legacy_present));
}
void check_corrected_projection(const CodecFixture& codec,const fixture::r::Output& raw,
    const fixture::r::PublicationPatch& patch,Status status,const char* message,
    std::source_location caller=std::source_location::current()) {
    if(status!=Status::ok)report_corrected_projection(codec,raw,patch,status,caller);
    check(status==Status::ok,message,caller);
}

template<class Mutate> dataflow_runtime::detail::RhythmProjectionValidation corrected_patch_refusal(
    const fixture::r::PublicationPatch& base,Mutate mutate,
    std::source_location caller=std::source_location::current()) {
    CodecFixture codec;const auto raw=corrected_literal_raw();
    const auto status=codec.project(raw,&base);
    check_corrected_projection(codec,raw,base,status,"the independent literal base is valid before one mutation",caller);
    const auto bytes=codec.storage;const auto shapes=codec.actuals();auto bad=base;mutate(bad);
    check(codec.project(raw,&bad)==Status::invalid_argument,"one malformed supplied Patch is refused");
    check(codec.storage==bytes && codec.actuals()==shapes,"refusal changes no payload or actual shape on any port");
    return codec.validation;
}
void clear_literal_receipt_pair(fixture::r::PublicationPatch& patch,unsigned pair) {
    const auto bits=(1ULL<<(pair+1))|(1ULL<<(pair+4))|(1ULL<<(pair+10));
    patch.diagnostics[42]&=~bits;patch.diagnostics[36+pair]=0;patch.diagnostics[39+pair]=0;
    auto mask=std::uint32_t(patch.estimates[0]);
    if(pair<2){
        patch.estimates[0]=double(mask&~(1U<<(pair+7)));patch.estimates[10+pair]=0;return;
    }
    mask&=~((1U<<2)|(1U<<9)|(1U<<10));patch.estimates[0]=double(mask);
    patch.estimates[5]=patch.estimates[12]=patch.estimates[13]=0;
}
void check_receipt_presence_failure(dataflow_runtime::detail::RhythmProjectionValidation validation) {
    check(validation.failure==dataflow_runtime::detail::RhythmProjectionFailure::ReceiptPresence && validation.role==0,
        "receipt truth-table mutation fails its own original predicate, not a downstream rule");
}
void corrected_receipt_pair_presence_truth_table() {
    const auto known=partial_receipts_literal();const auto raw=corrected_literal_raw();
    for(unsigned pair=0;pair<3;++pair){
        const auto ns=1ULL<<(pair+1),mapping=1ULL<<(pair+4);
        CodecFixture codec;const auto known_status=codec.project(raw,&known);
        check_corrected_projection(codec,raw,known,known_status,"both known-zero receipt halves are present");
        check((codec.value<std::uint64_t>(6,42)&(ns|mapping))==(ns|mapping) &&
            codec.value<std::uint64_t>(6,36+pair)==0 && codec.value<std::uint64_t>(6,39+pair)==0,
            "zero ns and mapping identities retain their independent presence bits");
        auto absent=known;clear_literal_receipt_pair(absent,pair);
        const auto absent_status=codec.project(raw,&absent);
        check_corrected_projection(codec,raw,absent,absent_status,"both absent halves remain a valid uncertified role");
        check(!(codec.value<std::uint64_t>(6,42)&(ns|mapping)) &&
            codec.value<std::uint64_t>(6,36+pair)==0 && codec.value<std::uint64_t>(6,39+pair)==0,
            "canonical absent receipts differ from known-zero presence");
        check_receipt_presence_failure(corrected_patch_refusal(known,[mapping](auto& p){p.diagnostics[42]&=~mapping;}));
        check_receipt_presence_failure(corrected_patch_refusal(known,[ns](auto& p){p.diagnostics[42]&=~ns;}));
        check_receipt_presence_failure(corrected_patch_refusal(absent,[pair](auto& p){p.diagnostics[36+pair]=1;}));
        check_receipt_presence_failure(corrected_patch_refusal(absent,[pair](auto& p){p.diagnostics[39+pair]=1;}));
    }
}

void corrected_patch_clock_presence_and_containment() {
    const auto base=partial_receipts_literal();
    corrected_patch_refusal(base,[](auto& p){p.diagnostics[19]&=~UINT64_C(512);p.diagnostics[25]=0;});
    corrected_patch_refusal(base,[](auto& p){p.estimates[7]=.61;});
    corrected_patch_refusal(base,[](auto& p){for(unsigned row=0;row<6;++row)p.estimates[row*21+7]=.63;});
    corrected_patch_refusal(base,[](auto& p){p.diagnostics[42]&=~UINT64_C(18);p.diagnostics[36]=p.diagnostics[39]=0;});
    corrected_patch_refusal(base,[](auto& p){p.diagnostics[42]&=~UINT64_C(36);p.diagnostics[37]=p.diagnostics[40]=0;});
    corrected_patch_refusal(base,[](auto& p){p.state[12]=.98;});
    corrected_patch_refusal(base,[](auto& p){p.state[13]=.48;});
    corrected_patch_refusal(base,[](auto& p){p.state[23]=.43;});
    for(const unsigned field:std::array{20U,24U,25U})corrected_patch_refusal(base,[field](auto& p){p.state[field]=-.01;});
}
void corrected_patch_public_certificate_guards() {
    const auto base=corrected_literal_patch();
    corrected_patch_refusal(base,[](auto& p){p.estimates[39]=3;p.estimates[40]=8;});
    corrected_patch_refusal(base,[](auto& p){p.estimates[23]=3;});
    corrected_patch_refusal(base,[](auto& p){p.state[0]=double(std::uint32_t(p.state[0])&~(1U<<21));p.state[24]=0;});
    corrected_patch_refusal(base,[](auto& p){p.state[0]=double(std::uint32_t(p.state[0])&~(1U<<17));p.state[20]=0;});
    corrected_patch_refusal(base,[](auto& p){
        p.state[0]=double((std::uint32_t(p.state[0])&511U)|(1U<<9));
        std::fill(p.state.begin()+13,p.state.end(),0.);
    });
}
void corrected_patch_counts_and_float32_consistency() {
    const auto base=corrected_literal_patch();
    corrected_patch_refusal(base,[](auto& p){++p.diagnostics[11];});
    corrected_patch_refusal(base,[](auto& p){++p.diagnostics[12];});
    corrected_patch_refusal(base,[](auto& p){p.legacy[1]=121;});
    corrected_patch_refusal(base,[](auto& p){p.legacy[5]=1.25f;});
    corrected_patch_refusal(base,[](auto& p){p.legacy[6]=3;});
    CodecFixture codec;const auto raw=corrected_literal_raw();auto represented=base;
    represented.state[1]=120.1;represented.legacy[1]=float(represented.state[1]);
    check(codec.project(raw,&represented)==Status::ok,"legacy equality is Float32(State), not an exact Double round trip");
    check(codec.value<std::uint64_t>(6,15)==UINT64_C(9007199254740993) &&
        codec.value<std::uint64_t>(6,35)==UINT64_C(9007199254740995),"kind2 context and role versions stay exact above 2^53");
    check(codec.targets[2].actual[0]==0 && codec.targets[3].actual[0]==0,"corrected available-empty events remain paired");
}
void corrected_patch_float32_range_is_checked_before_cast() {
    const auto base=corrected_literal_patch();
    const auto limit=double(std::numeric_limits<float>::max());
    const auto outside=std::nextafter(limit,std::numeric_limits<double>::infinity());
    for(const auto sign:std::array{1.,-1.}){
        corrected_patch_refusal(base,[sign,outside](auto& p){
            p.state[1]=sign*outside;p.legacy[1]=float(sign)*std::numeric_limits<float>::max();
        });
        auto absent=base;absent.state[1]=sign*outside;
        absent.legacy_present&=~std::uint16_t(1U<<1);absent.legacy[1]=0;
        CodecFixture codec;
        check(codec.project(corrected_literal_raw(),&absent)==Status::ok,
            "unrepresentable State may leave the legacy value absent without casting it");
    }
}
void corrected_patch_known_zero_and_no_expiry() {
    CodecFixture codec;fixture::r::Output raw;auto patch=corrected_literal_patch();
    raw.accent_events.reason=fixture::r::Reason::NoEvents;raw.tempo.reason=fixture::r::Reason::NoEvents;
    raw.rhythm_grid.reason=fixture::r::Reason::NoAnchor;raw.tempo_dynamics.reason=fixture::r::Reason::InsufficientEvidence;
    raw.evidence.status=fixture::r::Status::Determined;raw.diagnostics.status=fixture::r::Status::Determined;
    for(unsigned role=0;role<6;++role){
        auto row=std::span(patch.estimates).subspan(role*21,21);
        row[6]=row[7]=row[14]=row[15]=0;
        if(role==0){row[1]=0;row[2]=1;}
        else if(role<4){
            std::fill(row.begin(),row.end(),0.);row[0]=16;row[2]=role==1?1:role==2?8:2;row[19]=1;
            std::fill_n(patch.diagnostics.begin()+35+role*10,10,UINT64_C(0));
        }
    }
    patch.diagnostics[24]=0;patch.diagnostics[31]=0;patch.diagnostics[32]=1;patch.diagnostics[33]=patch.diagnostics[34]=0;
    patch.state={};patch.state[0]=double((1U<<11)|(1U<<12)|(1U<<17)|(1U<<21)|(1U<<22));
    patch.legacy={};patch.legacy_present=std::uint16_t((1U<<3)|(1U<<7)|(1U<<9)|(1U<<11));
    check(codec.project(raw,&patch)==Status::ok,"causal known-zero clocks are distinct from absent fields");
    check(codec.value<double>(0,0,7)==0 && (std::uint32_t(codec.value<double>(0,0,0))&16) &&
        codec.value<std::uint64_t>(6,24)==0 && (codec.value<std::uint64_t>(6,19)&256),"present zero publication is preserved in both typed projections");
    check(codec.value<double>(0,4,18)==4 && codec.value<double>(0,4,20)==3 &&
        (codec.value<std::uint64_t>(6,82)&8192),"Evidence alone may declare no expiry without inventing an infinite bound");
}
namespace g=rhythm_timing_test;
g::r::PublicationPatch project_g(CodecFixture& codec,const g::Fixture& source,g::r::ClockReading clock,
    std::source_location caller=std::source_location::current()) {
    const auto before=allocations;auto patch=source.at(clock);
    codec.validation={};
    const auto status=patch.available?codec.project(source.engine->out,&patch):Status::unavailable;
    check_corrected_projection(codec,source.engine->out,patch,status,"actual G Patch satisfies the shared typed schema",caller);
    check(allocations==before,"G and shared codec perform no ordinary/array/aligned C++ allocations");return patch;
}
void g_foreign_samples_are_unavailable_without_numeric_writes() {
    CodecFixture codec;g::Fixture source;g::clock_base(source);project_g(codec,source,{1000,1,7,0});
    const auto bytes=codec.storage;const auto shapes=codec.actuals();
    for(const auto ns:std::array<std::uint64_t,2>{0,1000}){
        const auto patch=source.at({ns,2,7,0});check(!patch.available,"both smaller and larger foreign counters have explicit unavailable timing");
        check(!(patch.diagnostics[19]&768) && !patch.diagnostics[24] && !patch.diagnostics[25],"foreign ns cannot borrow pinned provider epoch or map reference");
        check(codec.project(source.engine->out,&patch)==Status::unavailable,"unavailable G does not become an available malformed numeric cohort");
        check(codec.storage==bytes && codec.actuals()==shapes,"unavailable G changes no payload or actual shape");
    }
    project_g(codec,source,{1000,1,7,0});
}
void g_required_expiry_and_cached_lineage_reach_the_same_codec() {
    CodecFixture codec;g::Fixture stale;g::split_expiry(stale);
    const auto patch=project_g(codec,stale,{1000000000,1,7,0});
    check(patch.estimates[43]==0 && patch.estimates[60]==2 && patch.diagnostics[31]==0,"expired required Tempo cannot produce public Grid or Timely");
    check(codec.value<double>(0,2,17)<.81 && codec.value<std::uint64_t>(6,63)==1,"public required expiry retains the actual hard-stale witness");
    g::Fixture cached;g::cached_grid_and_newer_tempo(cached);project_g(codec,cached,{1000000000,1,7,0});
    g::close(codec.value<double>(0,2,4),.2);g::close(codec.value<double>(0,2,5),.3);
    check(codec.value<std::uint64_t>(6,55)==2 && codec.value<std::uint64_t>(6,58)==300000000,"new Tempo never relabels cached Grid identity or own completion");
}
void g_visibility_uses_full_required_freshness_but_conditional_late_survives_unknown() {
    CodecFixture codec;auto timing=g::preparation();timing.policy.visibility_lag_bound_s=.2;g::Fixture crossing(timing);
    crossing.owner.state->sealed()[1]=g::proof(.5,600000000,.3,1);crossing.owner.state->sealed()[2]=g::proof(.5,650000000,2,2);
    const auto uncertain=project_g(codec,crossing,{700000000,1,7,0});
    check(uncertain.estimates[43]==2 && uncertain.diagnostics[31]==3 && uncertain.diagnostics[32]==9,"publication-fresh answer is not promoted across uncertain consumer visibility");
    g::Fixture conditional;conditional.roles(g::proof(.75,800000000,2));
    conditional.owner.state->sealed()[1]=g::d::primitive_proof(g::lineage(.75,780000000,790000000,800000000),std::nullopt);
    const auto late=project_g(codec,conditional,{1840000000,1,7,0});
    check(late.estimates[43]==0 && late.diagnostics[31]==2 && late.diagnostics[32]==10,"unknown freshness does not erase a valid conditional hard lead violation");
    check(!(std::uint32_t(late.state[0])&16) && !(late.legacy_present&32),"conditional Late never enables the public nextbeat");
}
void g_unsupported_age_remains_schema_valid_unknown() {
    CodecFixture codec;const double normal=std::numeric_limits<double>::min();
    auto timing=g::preparation();timing.policy.mapping.source_origin_s=std::nextafter(normal,std::numeric_limits<double>::infinity());
    g::Fixture source(timing);source.roles(g::d::primitive_proof(g::lineage(normal,0,0,0),1));
    const auto patch=project_g(codec,source,{0,1,7,0});
    check(patch.estimates[39]==0 && patch.estimates[40]==11 && patch.estimates[22]==0,"nonzero subnormal age cannot masquerade as Fresh or age0");
    check(!(std::uint32_t(patch.state[0])&1) && !(patch.legacy_present&2),"unsupported age never leaks a qualified BPM");
    g::Fixture zero;zero.roles(g::d::primitive_proof(g::lineage(0,0,0,0),1));
    const auto known=project_g(codec,zero,{0,1,7,0});
    check(known.estimates[39]==1 && (std::uint32_t(known.estimates[21])&16) && known.estimates[28]==0,"causal known-zero publication remains Fresh with explicit presence");
}
}

int main() {
    rich_native_output_matches_literal_oracle();
    categorical_ids_are_explicit();
    zero_max_shrink_and_grow_preserve_exact_counts();
    absence_and_present_zero_have_distinct_masks();
    invalid_counts_and_enums_are_refused_atomically();
    nonfinite_estimates_are_refused_atomically();
    nonfinite_alternatives_and_events_are_refused_atomically();
    missing_event_ready_is_unavailable_without_partial_writes();
    nonfinite_state_changes_and_octave_are_refused_atomically();
    invalid_last_target_prevents_all_output_writes();
    wrong_target_count_is_refused_atomically();
    inactive_and_kernel_local_fields_do_not_change_projection();
    schema_preserves_legacy_and_admits_zero_rows();
    available_empty_travels_through_real_edges();
    reset_and_disabled_never_publish_stale_events();
    graph_replacement_clears_disabled_and_unavailable_state();
    corrected_receipt_pair_presence_truth_table();
    corrected_patch_clock_presence_and_containment();
    corrected_patch_public_certificate_guards();
    corrected_patch_counts_and_float32_consistency();
    corrected_patch_float32_range_is_checked_before_cast();
    corrected_patch_known_zero_and_no_expiry();
    g_foreign_samples_are_unavailable_without_numeric_writes();
    g_required_expiry_and_cached_lineage_reach_the_same_codec();
    g_visibility_uses_full_required_freshness_but_conditional_late_survives_unknown();
    g_unsupported_age_remains_schema_valid_unknown();
    std::puts("Rhythm projection literal codec, atomic guards, graph transport and lifecycle passed");
}
