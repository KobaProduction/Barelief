// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_capture.h"
#include "research_profile.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace signal_contracts;
using namespace dataflow_runtime;
void check(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL comparison capture: %s\n",message);std::exit(1);}
}
FrameStamp stamp(std::uint64_t sequence=1) {
    FrameStamp result;result.epoch=result.producer_epoch=result.generation=7;result.graph_revision=3;
    result.sequence=sequence;result.source_sequence=9;result.timestamp_ticks=result.sample_begin=std::int64_t(sequence-1)*600;
    result.has_sample_interval=true;result.sample_count=4096;return result;
}
bool diagnostic(const char* stage,const domain::ProcessingDiagnostic& result) {
    std::fprintf(stderr,"comparison cold %s error=%u node=%d port=%u reason=%u parameter=%.*s\n",stage,unsigned(result.error),
        int(result.node),unsigned(result.port),unsigned(result.reason),int(result.parameter.size()),result.parameter.data());
    return bool(result);
}
void inspect_nodes(const domain::NumericProcessingGraph& graph,const NumericRuntimeProfile& profile) {
    const auto capabilities=PreparedGraph::numeric_capabilities(profile);
    std::vector<std::size_t> order(graph.nodes.size()*2);domain::ProcessingGraphAdmission admission;
    diagnostic("admit",domain::admit_processing_graph(graph,profile.admission,capabilities,order,admission));
    for(const auto& node:graph.nodes){
        domain::ResolvedProcessingNode resolved;const auto result=domain::resolve_processing_node(node,profile.admission,resolved);
        if(!result || !capabilities.query(capabilities.context,resolved,profile.resources).supported)
            std::fprintf(stderr,"comparison unsupported node=%d kind=%s resolve=%u\n",int(node.id),node.kind.c_str(),unsigned(result.error));
    }
}
void inspect_preparation(const domain::NumericProcessingGraph& graph,const NumericRuntimeProfile& profile,Status status) {
    std::fprintf(stderr,"comparison actual prepare status=%u\n",unsigned(status));
    domain::NumericProcessingGraph evaluated,values,metadata,converted,lowered;std::vector<domain::RoutingAlias> aliases;
    if(!diagnostic("bindings",domain::resolve_numeric_parameter_bindings(graph,profile.admission,evaluated,values,-1,&profile.preparation_values)))return;
    if(!diagnostic("metadata",domain::lower_numeric_metadata_outputs(values,profile.admission,metadata,aliases,&profile.preparation_values)))return;
    if(!diagnostic("dtype",domain::lower_dtype_edges(metadata,profile.admission,converted)))return;
    if(!diagnostic("routing",domain::lower_routing_points(converted,profile.admission,lowered,aliases)))return;
    inspect_nodes(lowered,profile);
}
struct Fixture {
    full_comparison::Composition composition{rhythm_frontend::make({},36000,97)};
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    NumericContract source;
    Fixture() {
        composition.frontend=rhythm_frontend::endpoints();
        const auto graph=composition.graph.finish();const auto profile=offline_research_profile({});
        const auto prepared=PreparedGraph::prepare_numeric(graph,profile,plan,context);
        if(prepared!=Status::ok)inspect_preparation(graph,profile,prepared);
        check(prepared==Status::ok,"prepare existing frontend executor");
        source=std::get<NumericContract>(*plan->port_contract(1,domain::PortDirection::Output,0));
    }
    void event(ComparisonCapture& capture,domain::NodeId node,std::span<const float> values,FrameStamp s=stamp(),
        Status status=Status::ok,std::optional<std::size_t> delayed_observation={}) {
        const PlaneLayout plane{0,{sizeof(float),0}};
        NumericView view{&source,std::as_bytes(values),{&plane,1},{values.size(),1}};
        NumericPortFrameView event;event.identity.node=node;event.identity.port=0;event.frame={s,view};event.status=status;
        capture.observe(event,delayed_observation);
    }
    void method(std::string semantic,std::string policy,std::string basis,bool gate=false) {
        full_comparison::Method method;method.family="boundary";method.variant=semantic;
        full_comparison::Output output;output.key=semantic;output.semantic=semantic;output.port={1,0};
        output.policy=policy;output.time_basis=basis;if(policy=="latest_snapshot")output.snapshot={777,0};if(gate)output.gate={888,0};
        method.outputs.push_back(output);composition.methods={method};
    }
    QJsonObject row(const ComparisonCapture& capture,std::size_t index=0) {
        return capture.streams().first().toObject().value("frames").toArray().at(qsizetype(index)).toObject();
    }
};
void snapshot_axis(Fixture& fixture,ComparisonCapture& capture,FrameStamp s=stamp()) {
    auto contract=fixture.source;contract.coordinates[0].mode=CoordinateMode::ExplicitFloat64LE;
    contract.coordinates[0].unit=NumericUnit::Seconds;
    constexpr std::array<float,3> values{0,0,0};std::array<std::uint64_t,3> coordinates{};
    for(std::size_t i=0;i<coordinates.size();++i)coordinates[i]=std::bit_cast<std::uint64_t>(double(i)/60.);
    const PlaneLayout plane{0,{sizeof(float),0}};
    NumericView view{&contract,std::as_bytes(std::span(values)),{&plane,1},{values.size(),1}};
    view.coordinates.axes[0]=std::as_bytes(std::span(coordinates));
    NumericPortFrameView event;event.identity.node=777;event.frame={s,view};capture.observe(event);
}
void snapshot_revision_and_availability() {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8);capture.set_frontier(.2);
    capture.begin_frame(stamp());
    snapshot_axis(fixture,capture);constexpr std::array<float,2> events{1,2};fixture.event(capture,1,events);
    capture.finish_frame(stamp(),15000000);
    const auto first=fixture.row(capture);check(first.value("status")=="available","snapshot is available");
    check(first.value("t_available_s").toDouble()==.2,"external frontier differs from snapshot geometry");
    const auto onsets=first.value("onsets").toArray();check(onsets.size()==2,"entire latest snapshot retained");
    check(std::abs(onsets.first().toObject().value("t_event_s").toDouble()-1./60)<1e-12,"local frame index uses matching history origin");
    capture.begin_frame(stamp(2));fixture.event(capture,1,{},stamp(2));capture.finish_frame(stamp(2),15000001);
    check(!fixture.row(capture,1).contains("onsets"),"old snapshot is not repeated as a new publication");
    capture.begin_frame(stamp(3));snapshot_axis(fixture,capture,stamp(3));fixture.event(capture,1,{},stamp(3));capture.finish_frame(stamp(3),1);
    check(fixture.row(capture,2).value("onsets").isArray() && fixture.row(capture,2).value("onsets").toArray().isEmpty(),"actual refreshed empty snapshot replaces previous detections");
    const auto costs=capture.telemetry().value("frame_cpu_us").toObject();
    check(costs.value("strict_over_15000_us").toInteger()==1,"15 ms comparison is strictly greater");
}
QJsonArray publish_backtracked_snapshot(Fixture& fixture,ComparisonCapture& capture,FrameStamp marker,std::span<const float> indices) {
    capture.begin_frame(marker);
    snapshot_axis(fixture,capture,marker);
    fixture.event(capture,1,indices,marker);
    capture.finish_frame(marker,1);
    return fixture.row(capture,marker.sequence-1).value("onsets").toArray();
}
void repeated_backtracks_keep_distinct_event_ids() {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4);capture.set_frontier(.2);
    constexpr std::array<float,3> first_indices{1,2,1},revised_indices{2,1,1};
    const auto first=publish_backtracked_snapshot(fixture,capture,stamp(),first_indices);
    auto revision=stamp(2);revision.graph_revision=4;
    const auto revised=publish_backtracked_snapshot(fixture,capture,revision,revised_indices);
    check(first.size()==3 && revised.size()==3,"equal backtracks retain both detections in each published snapshot");
    const auto event_time=[](const QJsonValue& item){return item.toObject().value("t_event_s").toDouble();};
    const auto event_id=[](const QJsonValue& item){return item.toObject().value("event_id").toString();};
    check(event_time(first[0])==event_time(first[2]) && event_time(first[0])!=event_time(first[1]),"preserve coordinate, multiplicity and raw order");
    check(event_id(first[0])!=event_id(first[2]) && event_id(first[1])!=event_id(first[2]),"coincident detections require distinct event IDs");
    check(event_id(first[0]).endsWith("/0.016666667") && event_id(first[1]).endsWith("/0.033333333"),"first/unique occurrences retain prior coordinate identity");
    check(event_id(first[0])==event_id(revised[1]) && event_id(first[1])==event_id(revised[0]) &&
          event_id(first[2])==event_id(revised[2]),"coincident occurrence ranks survive reordered neighboring event and a compatible revision");
}
void gate_order_empty_and_errors() {
    Fixture fixture;fixture.method("beats","incremental","absolute_samples",true);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8);capture.set_frontier(.2);
    constexpr std::array<float,1> event{1800},yes{1},no{0};
    capture.begin_frame(stamp());
    fixture.event(capture,1,event);fixture.event(capture,888,yes);capture.finish_frame(stamp(),1);
    check(fixture.row(capture).value("beats").toArray().size()==1,"late gate publication authorizes matching event");
    capture.begin_frame(stamp(2));fixture.event(capture,1,event,stamp(2));fixture.event(capture,888,no,stamp(2));capture.finish_frame(stamp(2),1);
    check(fixture.row(capture,1).value("status")=="available" && fixture.row(capture,1).value("beats").toArray().isEmpty(),"available empty event frame is preserved");
    capture.begin_frame(stamp(3));auto unavailable=stamp(3);unavailable.available=false;fixture.event(capture,1,event,unavailable,Status::unavailable);capture.finish_frame(stamp(3),1);
    check(fixture.row(capture,2).value("status")=="unavailable" && !fixture.row(capture,2).contains("beats"),"unavailable publishes no event list");
    capture.begin_frame(stamp(4));fixture.event(capture,1,event,stamp(4),Status::invalid_argument);capture.finish_frame(stamp(4),1);
    check(fixture.row(capture,3).value("status")=="error" && fixture.row(capture,3).contains("reason"),"processing error contributes coverage");
    check(capture.streams().first().toObject().value("diagnostics").toArray().first().toObject().value("errors").toInteger()==1,"one actual failed output publication increments its endpoint error counter");
}
void raw_confidence_and_no_result() {
    Fixture fixture;fixture.method("confidence","unsupported","diagnostic");
    fixture.composition.methods.front().confidence_meaning="raw source score, not probability";
    fixture.composition.methods.front().tempo_supported=true;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),1);
    check(fixture.row(capture).value("last_publication_s").isNull() && fixture.row(capture).value("publication_age_s").isNull(),"no publication has null freshness rather than a fabricated timestamp zero");
    capture.begin_frame(stamp(2));constexpr std::array<float,1> zero{0};fixture.event(capture,1,zero,stamp(2));capture.finish_frame(stamp(2),1);
    const auto row=fixture.row(capture,1);
    check(row.value("status")=="no_result","missing positive tempo is explicit no_result");
    check(row.value("confidence").toObject().value("value").toDouble(-1)==0,"zero raw confidence is retained");
    check(row.value("lineage").toObject().value("producer_epoch").toInteger()==7,"producer epoch preserved");
    capture.begin_frame(stamp(3));fixture.event(capture,1,zero,stamp(3),Status::invalid_argument);capture.finish_frame(stamp(3),1);
    check(fixture.row(capture,2).value("status")=="error" && !fixture.row(capture,2).contains("confidence"),"failed publication cannot carry previous zero confidence");
    capture.begin_frame(stamp(4));constexpr std::array<float,1> score{.75};fixture.event(capture,1,score,stamp(4));capture.finish_frame(stamp(4),1);
    check(fixture.row(capture,3).value("confidence").toObject().value("value").toDouble()==.75,"later raw nonzero confidence is retained");
    capture.begin_frame(stamp(5));auto missing=stamp(5);missing.available=false;fixture.event(capture,1,score,missing,Status::unavailable);capture.finish_frame(stamp(5),1);
    check(fixture.row(capture,4).value("status")=="unavailable" && !fixture.row(capture,4).contains("confidence"),"unavailable publication cannot carry previous nonzero confidence");
    capture.begin_frame(stamp(6));capture.finish_frame(stamp(6),1);capture.mark_packet_error(5);
    check(fixture.row(capture,5).value("status")=="unavailable" && !fixture.row(capture,5).contains("confidence"),"post-frame packet error masks unobserved carried confidence");
}
void explicit_newest_tempo_row() {
    Fixture fixture;fixture.method("bpm","unsupported","diagnostic");
    fixture.composition.methods.front().tempo_supported=true;fixture.composition.methods.front().outputs.front().scalar_index=-2;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4);capture.set_frontier(.2);
    capture.begin_frame(stamp());constexpr std::array<float,3> values{90,120,150};fixture.event(capture,1,values);capture.finish_frame(stamp(),1);
    check(fixture.row(capture).value("bpm").toDouble()==150,"explicit newest-row tempo semantics selects final history frame rather than oldest");
}
void outside_frame_attribution() {
    Fixture fixture;fixture.method("confidence","unsupported","diagnostic");
    fixture.composition.methods.front().tempo_supported=true;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8);capture.set_frontier(.2);
    constexpr std::array<float,1> score{.75};
    fixture.event(capture,1,score);fixture.event(capture,1,score,stamp(),Status::invalid_argument);
    check(capture.frames()==0,"pre-frame callbacks never manufacture an analysis frame");
    capture.begin_frame(stamp());capture.finish_frame(stamp(),1);
    check(fixture.row(capture).value("status")=="no_result" && fixture.row(capture).value("publication_lineage").isNull(),"pre-frame values/errors cannot become actual frame state");
    fixture.event(capture,1,score,stamp(2),Status::invalid_argument);
    capture.begin_frame(stamp(2));fixture.event(capture,1,score,stamp(2));capture.finish_frame(stamp(2),1);
    check(fixture.row(capture,1).value("status")=="no_result" && fixture.row(capture,1).value("confidence").toObject().value("value").toDouble()==.75,"between-frame error cannot contaminate a valid later publication");
    capture.begin_frame(stamp(3));fixture.event(capture,1,score,stamp(3),Status::invalid_argument);capture.finish_frame(stamp(3),1);
    check(fixture.row(capture,2).value("status")=="error","error inside actual complete-frame fan-out remains frame-attributed");
    const auto telemetry=capture.telemetry();
    check(capture.frames()==3 && telemetry.value("outside_frame_method_deliveries").toInteger()==3 && telemetry.value("outside_frame_method_errors").toInteger()==2,"outside callbacks remain explicit logical endpoint diagnostics without dummy frames");
}
FrameStamp at(double time,std::uint64_t sequence=1,std::uint64_t generation=7) {
    auto result=stamp(sequence);result.timestamp_ticks=result.sample_begin=std::int64_t(std::llround(time*36000));
    result.producer_epoch=result.generation=generation;return result;
}
void sampled_event(Fixture& fixture,ComparisonCapture& capture,FrameStamp marker,float sample=1800,bool child_discontinuity=false) {
    capture.set_frontier(double(marker.timestamp_ticks)/36000+.2);capture.begin_frame(marker);
    auto publication=marker;publication.discontinuity=child_discontinuity;
    const std::array<float,1> values{sample},gate{1};fixture.event(capture,1,values,publication);fixture.event(capture,888,gate,publication);
    capture.finish_frame(marker,1000);
}
QJsonObject first_beat(Fixture& fixture,const ComparisonCapture& capture,std::size_t row) {
    return fixture.row(capture,row).value("beats").toArray().first().toObject();
}
void source_generation_origin_and_single_reset() {
    Fixture fixture;fixture.method("beats","incremental","absolute_samples",true);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},12);
    sampled_event(fixture,capture,at(10),1800,true);
    const auto first=first_beat(fixture,capture,0);check(std::abs(first.value("t_event_s").toDouble()-10.05)<1e-9,"local sample counters use actual new source origin");
    sampled_event(fixture,capture,at(10+1./60,2),1800,true);
    check(fixture.row(capture,1).value("beats").toArray().isEmpty(),"descendant discontinuities do not repeatedly clear dedup");
    sampled_event(fixture,capture,at(20,3,8));const auto second=first_beat(fixture,capture,2);
    check(std::abs(second.value("t_event_s").toDouble()-20.05)<1e-9 && second.value("event_id")!=first.value("event_id"),"producer generation resets origin and event identity");
    auto cleared=at(20+1./60,4,8);cleared.discontinuity=true;sampled_event(fixture,capture,cleared);
    sampled_event(fixture,capture,at(20+2./60,5,8),1800,true);
    check(fixture.row(capture,4).value("beats").toArray().isEmpty(),"same-key clear resets once, not once per descendant");
    sampled_event(fixture,capture,at(20.5,6,8));
    check(std::abs(first_beat(fixture,capture,5).value("t_event_s").toDouble()-20.55)<1e-9,"physical hop gap anchors a new source segment");
    check(capture.telemetry().value("source_resets").toInteger()==4,"exactly four actual source/reset transitions");
}
void compatible_revision_and_nullable_publication() {
    Fixture fixture;fixture.method("beats","incremental","absolute_samples",true);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8);sampled_event(fixture,capture,at(10));
    const auto first=first_beat(fixture,capture,0).value("event_id").toString();
    auto revision=at(10+1./60,2);revision.graph_revision=4;capture.set_frontier(10.3);capture.begin_frame(revision);capture.finish_frame(revision,1000);
    const auto held=fixture.row(capture,1);
    check(held.value("observation_lineage").toObject().value("graph_revision").toInteger()==4 &&
        held.value("publication_lineage").toObject().value("graph_revision").toInteger()==3,"observation revision and held publication revision remain distinct");
    revision=at(10+2./60,3);revision.graph_revision=4;sampled_event(fixture,capture,revision);
    check(fixture.row(capture,2).value("beats").toArray().isEmpty(),"compatible Apply does not duplicate old local sample events");
    revision=at(10+3./60,4);revision.graph_revision=4;sampled_event(fixture,capture,revision,2400);
    const auto next=first_beat(fixture,capture,3).value("event_id").toString();
    check(first.left(first.lastIndexOf('/'))==next.left(next.lastIndexOf('/')),"compatible Apply preserves source event namespace");
    check(capture.telemetry().value("source_resets").toInteger()==1,"revision change does not reset source counters");
    auto generation=at(30,5,9);capture.set_frontier(30.2);capture.begin_frame(generation);capture.finish_frame(generation,1000);
    check(fixture.row(capture,4).value("publication_lineage").isNull(),"new producer cannot expose stale old publication lineage");
}
void delayed_tempogram_uses_source_frame_and_commit_frontier() {
    Fixture fixture;
    fixture.method("diagnostic","unsupported","diagnostic");
    fixture.composition.ready_tempogram=1;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);
    capture.set_frontier(.2);
    auto startup=stamp();startup.available=false;
    fixture.event(capture,1,{},startup,Status::unavailable);
    for(const auto sequence:{1u,2u,3u}){
        capture.begin_frame(stamp(sequence));
        capture.finish_frame(stamp(sequence),1);
    }
    constexpr std::array<float,1> value{.5f};
    capture.set_frontier(.4);
    fixture.event(capture,1,value,stamp(1),Status::ok,0);
    auto batch=stamp(3);
    batch.sequence=20;
    batch.timestamp_ticks=batch.sample_begin=0;
    fixture.event(capture,1,value,batch,Status::ok,2);
    const auto first=fixture.row(capture);
    const auto held=fixture.row(capture,1);
    const auto third=fixture.row(capture,2);
    check(first.value("published_this_frame").toBool() && first.value("t_available_s").toDouble()==.4,
        "late publication belongs to original observation and actual later PCM frontier");
    check(held.value("status")=="available" && !held.value("published_this_frame").toBool() &&
        held.value("publication_lineage")==first.value("publication_lineage") && held.value("t_available_s").toDouble()==.4,
        "off-cadence frames retain previous source publication and cannot become available before it");
    check(third.value("published_this_frame").toBool() && third.value("publication_lineage")!=first.value("publication_lineage"),
        "later batch retains its own source identity");
    const auto publication=third.value("publication_lineage").toObject();
    check(publication.value("timestamp_ticks").toInteger()==0 && publication.value("publication_sequence").toInteger()==20 &&
        third.value("observation_lineage").toObject().value("timestamp_ticks").toInteger()==1200,
        "lagged history time and sequence remain distinct from the triggering analysis frame");
    check(capture.complete() && capture.telemetry().value("outside_frame_method_deliveries").toInteger()==0,
        "declared delayed branch does not manufacture frames or lose good results");
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);snapshot_revision_and_availability();gate_order_empty_and_errors();raw_confidence_and_no_result();explicit_newest_tempo_row();
    source_generation_origin_and_single_reset();compatible_revision_and_nullable_publication();
    outside_frame_attribution();repeated_backtracks_keep_distinct_event_ids();
    delayed_tempogram_uses_source_frame_and_commit_frontier();
    std::puts("comparison capture boundary tests passed");return 0;
}
