// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_capture.h"
#include "research_profile.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <algorithm>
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
void snapshot_axis(Fixture& fixture,ComparisonCapture& capture,FrameStamp s=stamp(),std::optional<std::size_t> observation={},
                   Status status=Status::ok,bool malformed=false) {
    auto contract=fixture.source;contract.coordinates[0].mode=CoordinateMode::ExplicitFloat64LE;
    contract.coordinates[0].unit=NumericUnit::Seconds;
    constexpr std::array<float,3> values{0,0,0};std::array<std::uint64_t,3> coordinates{};
    for(std::size_t i=0;i<coordinates.size();++i)coordinates[i]=std::bit_cast<std::uint64_t>(double(i)/60.);
    const PlaneLayout plane{0,{sizeof(float),0}};
    NumericView view{&contract,std::as_bytes(std::span(values)),{&plane,1},{values.size(),1}};
    if(!malformed)view.coordinates.axes[0]=std::as_bytes(std::span(coordinates));
    s.available=status==Status::ok;
    NumericPortFrameView event;event.identity.node=777;event.frame={s,view};event.status=status;capture.observe(event,observation);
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
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,false,1);capture.set_frontier(.2);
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
    capture.begin_frame(stamp(6),1,2);capture.finish_frame(stamp(6),1);
    capture.observe_failure({1,1,1,stamp(),Status::invalid_argument},*fixture.context);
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
void asynchronous_snapshot_contexts_and_sibling_ports() {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    full_comparison::Output confidence;confidence.key="confidence";confidence.semantic="confidence";confidence.port={2,0};
    fixture.composition.methods[0].outputs.push_back(confidence);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);capture.set_frontier(.2);
    for(const auto sequence:{1u,2u}){capture.begin_frame(stamp(sequence));capture.finish_frame(stamp(sequence),0);}
    snapshot_axis(fixture,capture,stamp(1),0);snapshot_axis(fixture,capture,stamp(2),1);
    constexpr std::array<float,2> events{1,2};constexpr std::array<float,1> score{.75f};
    fixture.event(capture,1,events,stamp(1),Status::ok,0);fixture.event(capture,2,score,stamp(1),Status::ok,0);
    fixture.event(capture,1,events,stamp(2),Status::ok,1);
    const auto first=fixture.row(capture);const auto second=fixture.row(capture,1);
    check(first.value("onsets").toArray().size()==2 && first.value("confidence").toObject().value("value").toDouble()==.75,"same-window sibling output preserves previously committed events");
    check(first.value("status")=="available" && second.value("status")=="available","future snapshot cannot overwrite earlier invocation metadata");
    capture.add_kernel_time(stamp(1),1000);capture.add_kernel_time(stamp(2),2000);
    const auto costs=capture.frame_timings();
    check(costs[0].toObject().value("cost_us").toDouble()==1 && costs[1].toObject().value("cost_us").toDouble()==2,"owner aggregates causal per-window elapsed kernel intervals");
}
void snapshot_result(Fixture& fixture,ComparisonCapture& capture,std::size_t row,Status status=Status::ok) {
    // The callback owns its scratch only until it returns.
    const std::array<float,2> values{1,2};
    auto result=stamp(row+1);
    result.available=status==Status::ok;
    fixture.event(capture,1,row==0?std::span<const float>(values):std::span<const float>{},result,status,row);
}
void snapshot_half(Fixture& fixture,ComparisonCapture& capture,std::size_t row,bool result,Status status=Status::ok) {
    if(result)snapshot_result(fixture,capture,row,status);
    else snapshot_axis(fixture,capture,stamp(row+1),row);
}
void peak_snapshot_half(Fixture& fixture,ComparisonCapture& capture,std::span<float> peaks,bool result) {
    if(!result){snapshot_axis(fixture,capture,stamp(),0);return;}
    fixture.event(capture,1,peaks,stamp(),Status::ok,0);
    std::ranges::fill(peaks,99.f);
}
void verify_snapshot_statuses(Fixture& fixture,ComparisonCapture& capture,bool result_first) {
    for(const auto status:{Status::unavailable,Status::invalid_argument}){
        const auto row=status==Status::unavailable?2u:3u;
        snapshot_half(fixture,capture,row,result_first,status);
        snapshot_half(fixture,capture,row,!result_first,status);
        const auto exported=fixture.row(capture,row);
        check(exported.value("status")== (status==Status::unavailable?"unavailable":"error") &&
            !exported.value("published_this_frame").toBool() && !exported.contains("onsets"),
            "unavailable or failed result has its own status and cannot publish an empty result");
    }
}
QJsonArray interleaved_snapshot_pairs(bool result_first) {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);capture.set_frontier(.2);
    for(const auto sequence:{1u,2u,3u,4u}){capture.begin_frame(stamp(sequence));capture.finish_frame(stamp(sequence),0);}
    std::array<float,2> peaks{1,2};
    peak_snapshot_half(fixture,capture,peaks,result_first);
    snapshot_half(fixture,capture,1,!result_first);
    check(!fixture.row(capture,0).contains("onsets") && !fixture.row(capture,1).contains("onsets"),
        "opposite halves from adjacent causal observations cannot pair");
    capture.set_frontier(.3);peak_snapshot_half(fixture,capture,peaks,!result_first);
    capture.set_frontier(.4);snapshot_half(fixture,capture,1,result_first);
    verify_snapshot_statuses(fixture,capture,result_first);
    capture.set_frontier(.5);snapshot_result(fixture,capture,0);
    const auto first=fixture.row(capture,0),empty=fixture.row(capture,1);
    const auto events=first.value("onsets").toArray();
    check(events.size()==2 && events[0].toObject().value("t_event_s").toDouble()==1./60 &&
        events[1].toObject().value("t_event_s").toDouble()==2./60,"owned peak coordinates match the exact snapshot grid");
    check(first.value("t_publication_available_s").toDouble()==.3 && first.value("t_available_s").toDouble()==.3 &&
        capture.telemetry().value("event_values").toInt()==2,"publication uses the second arrival and ignores a duplicate result");
    check(empty.value("status")=="available" && empty.value("onsets").isArray() && empty.value("onsets").toArray().isEmpty() &&
        empty.value("t_publication_available_s").toDouble()==.4,"a published zero-peak result remains an actual empty array");
    check(capture.complete(),"all paired capture storage stays in the admitted bound");
    QJsonArray records;
    for(const auto row:{0u,1u,2u,3u}){
        auto exported=fixture.row(capture,row);exported.remove("commit_observed_monotonic_nanoseconds");records.append(exported);
    }
    return records;
}
void asynchronous_snapshot_pairs_in_either_order() {
    check(interleaved_snapshot_pairs(true)==interleaved_snapshot_pairs(false),
        "each causal row, status, lineage, extent, peak and mapped frontier matches in either callback order");
}
QJsonObject scalar_snapshot_result_stamp(bool result_first) {
    Fixture fixture;fixture.method("bpm","latest_snapshot","bpm");fixture.composition.methods.front().tempo_supported=true;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    for(const auto sequence:{1u,2u,3u}){capture.begin_frame(stamp(sequence));capture.finish_frame(stamp(sequence),0);}
    const auto geometry_stamp=stamp(2);
    auto result_stamp=geometry_stamp;
    result_stamp.timestamp_ticks=0;result_stamp.has_sample_interval=false;result_stamp.sample_begin=0;result_stamp.sample_count=0;
    constexpr std::array<float,1> bpm{120};
    const auto geometry=[&]{snapshot_axis(fixture,capture,geometry_stamp,1);};
    const auto result=[&]{fixture.event(capture,1,bpm,result_stamp,Status::ok,1);};
    if(result_first)result();else geometry();
    check(!fixture.row(capture,1).value("published_this_frame").toBool(),"the scalar is held until both exact parts arrive");
    capture.set_frontier(.3);
    if(result_first)geometry();else result();
    auto published=fixture.row(capture,1);
    const auto lineage=published.value("publication_lineage").toObject();
    check(published.value("status")=="available" && published.value("bpm").toDouble()==120 && published.value("published_this_frame").toBool(),
        "the matched scalar is available in its actual observation");
    check(lineage.value("timestamp_ticks").toInteger(-1)==0 &&
        published.value("observation_lineage").toObject().value("timestamp_ticks").toInteger()==geometry_stamp.timestamp_ticks,
        "the publication keeps the Batch result stamp and the observation keeps its own time");
    check(published.value("snapshot_geometry").toObject().value("frames").toInteger()==3 &&
        published.value("t_publication_available_s").toDouble()==.3,"the geometry and second-arrival frontier remain separate from the result stamp");
    const auto held=fixture.row(capture,2);
    check(held.value("publication_lineage")==lineage && !held.value("published_this_frame").toBool() && capture.complete(),
        "the following observation holds the exact real scalar lineage without republishing");
    published.remove("commit_observed_monotonic_nanoseconds");
    return published;
}
void asynchronous_scalar_uses_result_stamp() {
    check(scalar_snapshot_result_stamp(true)==scalar_snapshot_result_stamp(false),
        "scalar publication, extent and observed frontier are invariant to callback order");
}
QJsonObject held_scalar_after_no_result(bool delayed) {
    Fixture fixture;fixture.method("bpm","latest_snapshot","bpm");fixture.composition.methods.front().tempo_supported=true;
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    constexpr std::array<float,1> positive{120},no_estimate{0};
    snapshot_axis(fixture,capture,stamp(),0);fixture.event(capture,1,positive,stamp(),Status::ok,0);
    check(fixture.row(capture).value("bpm").toDouble()==120,"positive scalar publication establishes the previous value");
    capture.set_frontier(.3);capture.begin_frame(stamp(2));capture.finish_frame(stamp(2),0);
    const auto publish=[&]{snapshot_axis(fixture,capture,stamp(2),1);fixture.event(capture,1,no_estimate,stamp(2),Status::ok,1);};
    if(!delayed)publish();
    capture.begin_frame(stamp(3));capture.finish_frame(stamp(3),0);
    if(delayed){
        const auto provisional=fixture.row(capture,2);
        check(provisional.value("status")=="available" && provisional.value("bpm").toDouble()==120,
            "the following observation was initially available from the previous positive publication");
        publish();
    }
    const auto fresh=fixture.row(capture,1);
    auto held=fixture.row(capture,2);
    check(fresh.value("status")=="no_result" && fresh.value("bpm").isNull() && fresh.value("published_this_frame").toBool(),
        "the zero scalar is an actual no-result publication");
    check(held.value("status")=="no_result" && held.value("bpm").isNull() && !held.value("published_this_frame").toBool() &&
        held.value("publication_lineage")==fresh.value("publication_lineage") && held.value("snapshot_geometry")==fresh.value("snapshot_geometry"),
        "a held observation inherits the exact no-result status together with lineage and geometry");
    held.remove("commit_observed_monotonic_nanoseconds");
    return held;
}
void asynchronous_held_status_follows_the_publication() {
    check(held_scalar_after_no_result(false)==held_scalar_after_no_result(true),
        "the same held no-result publication is exported before and after a delayed callback");
}
void asynchronous_snapshot_ignores_other_publication(bool result_first) {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    snapshot_half(fixture,capture,0,result_first);
    auto unrelated=stamp();++unrelated.source_sequence;
    if(result_first)snapshot_axis(fixture,capture,unrelated,0);
    else fixture.event(capture,1,{},unrelated,Status::invalid_argument,0);
    check(!fixture.row(capture).value("published_this_frame").toBool(),"a different publication cannot match at the same observation");
    snapshot_half(fixture,capture,0,!result_first);
    const auto exported=fixture.row(capture);
    check(exported.value("status")=="available" && exported.value("published_this_frame").toBool() &&
        exported.value("onsets").toArray().size()==2 && capture.complete(),
        "a later exact half completes the retained pair despite unrelated geometry or error");
}
void asynchronous_status_without_snapshot_geometry(Status status,const char* expected) {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    capture.set_frontier(.3);snapshot_result(fixture,capture,0,status);
    const auto absent=fixture.row(capture);
    check(absent.value("status")==expected && !absent.contains("onsets") && absent.value("t_available_s").toDouble()==.3,
        "the real endpoint status is visible at arrival without geometry");
    capture.set_frontier(.4);snapshot_axis(fixture,capture,stamp(),0,Status::ok,true);
    check(fixture.row(capture)==absent,"invalid geometry does not override an authoritative result status or change its time");
}
void asynchronous_snapshot_geometry_failure(bool result_first,Status status,bool malformed,const char* expected) {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    const auto geometry=[&]{snapshot_axis(fixture,capture,stamp(),0,status,malformed);};
    const auto payload=[&]{snapshot_result(fixture,capture,0);};
    if(result_first)payload();else geometry();
    capture.set_frontier(.3);
    if(result_first)geometry();else payload();
    const auto row=fixture.row(capture);
    check(row.value("status")==expected && !row.value("published_this_frame").toBool() && !row.contains("onsets") &&
        row.value("t_available_s").toDouble()==.3,"matching failed geometry terminates at the second arrival without publishing peaks");
}
void asynchronous_snapshot_orphan_at_drain() {
    Fixture fixture;fixture.method("onsets","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},4,true);capture.set_frontier(.2);
    for(const auto sequence:{1u,2u,3u}){capture.begin_frame(stamp(sequence));capture.finish_frame(stamp(sequence),0);}
    snapshot_result(fixture,capture,0);snapshot_result(fixture,capture,1);
    snapshot_axis(fixture,capture,stamp(3),2);
    const auto report=capture.streams().first().toObject();
    const auto coverage=report.value("diagnostics").toArray().first().toObject().value("snapshot_coverage").toObject();
    check(!capture.complete() && fixture.row(capture).value("status")=="unavailable" &&
        fixture.row(capture).value("reason")=="snapshot result has no matching geometry",
        "an orphan nonempty result makes capture incomplete and records its causal missing counterpart");
    check(coverage.value("unresolved_nonempty_results").toInt()==1 && coverage.value("unpaired_empty_or_zero_results").toInt()==1 &&
        coverage.value("unpaired_geometry").toInt()==1,"unpaired empty results and geometry-only receipts are counted without fabricating events");
}
void asynchronous_snapshot_terminal_coverage() {
    asynchronous_status_without_snapshot_geometry(Status::unavailable,"unavailable");
    asynchronous_status_without_snapshot_geometry(Status::invalid_argument,"error");
    for(const bool result_first:{false,true}){
        asynchronous_snapshot_ignores_other_publication(result_first);
        asynchronous_snapshot_geometry_failure(result_first,Status::unavailable,false,"unavailable");
        asynchronous_snapshot_geometry_failure(result_first,Status::invalid_argument,false,"error");
        asynchronous_snapshot_geometry_failure(result_first,Status::ok,true,"error");
    }
    asynchronous_snapshot_orphan_at_drain();
}
void asynchronous_packet_error_stays_coarse_and_local() {
    Fixture fixture;fixture.method("diagnostic","unsupported","diagnostic");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true,4);capture.set_frontier(.2);
    capture.observe_failure({1,1,1,stamp(),Status::invalid_argument},*fixture.context);
    for(const auto sequence:{1u,2u}){capture.begin_frame(stamp(sequence),1,sequence+1);capture.finish_frame(stamp(sequence),0);}
    constexpr std::array<float,1> value{.5f};fixture.event(capture,1,value,stamp(1),Status::ok,0);
    check(!fixture.row(capture).value("publication_lineage").isNull(),"valid delayed publication overrides coarse packet coverage uncertainty");
    check(fixture.row(capture,1).value("status")=="unavailable" && fixture.row(capture,1).value("publication_lineage").isNull(),"unobserved sibling remains unavailable without fabricated frame error or publication");
}
void delayed_sibling_preserves_ordered_and_actual_availability() {
    Fixture fixture;fixture.method("onsets","incremental","diagnostic");
    full_comparison::Output confidence;confidence.key="confidence";confidence.semantic="confidence";confidence.port={2,0};
    fixture.composition.methods.front().outputs.push_back(confidence);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);capture.set_frontier(.2);
    for(const auto sequence:{1u,2u}){capture.begin_frame(stamp(sequence));capture.finish_frame(stamp(sequence),0);}
    constexpr std::array<float,1> onset{.1f},score{.75f};
    capture.set_frontier(.3);fixture.event(capture,1,onset,stamp(2),Status::ok,1);
    capture.set_frontier(.4);fixture.event(capture,2,score,stamp(1),Status::ok,0);
    const auto first=fixture.row(capture),second=fixture.row(capture,1);
    check(first.value("t_available_s").toDouble()==.4 && second.value("t_available_s").toDouble()==.4,
        "ordered method observations cannot regress when independent sibling ports finish in a different order");
    check(second.value("t_observation_ready_s").toDouble()==.3 && second.value("t_publication_available_s").toDouble()==.3 &&
        second.value("onsets").toArray().first().toObject().value("t_available_s").toDouble()==.3,
        "the original endpoint publication and event keep their actual earlier PCM frontier");
}
void snapshot_receipt_does_not_leak_to_off_cadence_marker(bool delayed) {
    Fixture fixture;fixture.method("beats","latest_snapshot","snapshot_frames");
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    const auto publish=[&]{snapshot_axis(fixture,capture,stamp(),0);fixture.event(capture,1,{},stamp(),Status::ok,0);};
    if(!delayed)publish();
    capture.begin_frame(stamp(2));capture.finish_frame(stamp(2),0);
    if(delayed)publish();
    const auto actual=fixture.row(capture),held=fixture.row(capture,1);
    check(actual.value("beats").isArray() && actual.value("beats").toArray().isEmpty() && actual.value("published_this_frame").toBool(),
        "the actual snapshot publishes one defined empty result");
    check(!held.contains("beats") && !held.value("published_this_frame").toBool() && held.value("status")=="available" &&
        held.value("publication_lineage")==actual.value("publication_lineage"),"an off-cadence marker holds lineage without republishing that result");
}
void delayed_readiness_gates_public_tempo() {
    Fixture fixture;fixture.method("bpm","unsupported","diagnostic");
    auto& method=fixture.composition.methods.front();method.tempo_supported=true;
    full_comparison::Output readiness;readiness.key="readiness";readiness.semantic="readiness";readiness.port={2,0};
    method.outputs.push_back(readiness);
    ComparisonCapture capture(fixture.composition,*fixture.plan,{},8,true);capture.set_frontier(.2);
    capture.begin_frame(stamp());capture.finish_frame(stamp(),0);
    constexpr std::array<float,1> tempo{120},waiting_value{0},ready{1};
    fixture.event(capture,2,waiting_value,stamp(),Status::ok,0);
    fixture.event(capture,1,tempo,stamp(),Status::ok,0);
    const auto waiting=fixture.row(capture);
    check(waiting.value("status")=="no_result" && waiting.value("bpm").isNull() &&
        waiting.value("published_this_frame").toBool(),"raw tempo before readiness retains publication identity without public BPM");
    fixture.event(capture,2,ready,stamp(),Status::ok,0);
    const auto available=fixture.row(capture);
    check(available.value("status")=="available" && available.value("bpm").toDouble()==120,
        "paired delayed readiness exposes the original positive tempo");
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);snapshot_revision_and_availability();gate_order_empty_and_errors();raw_confidence_and_no_result();explicit_newest_tempo_row();
    source_generation_origin_and_single_reset();compatible_revision_and_nullable_publication();
    outside_frame_attribution();repeated_backtracks_keep_distinct_event_ids();
    delayed_tempogram_uses_source_frame_and_commit_frontier();
    asynchronous_snapshot_contexts_and_sibling_ports();asynchronous_packet_error_stays_coarse_and_local();
    asynchronous_snapshot_pairs_in_either_order();
    asynchronous_scalar_uses_result_stamp();
    asynchronous_held_status_follows_the_publication();
    asynchronous_snapshot_terminal_coverage();
    delayed_sibling_preserves_ordered_and_actual_availability();
    snapshot_receipt_does_not_leak_to_off_cadence_marker(false);
    snapshot_receipt_does_not_leak_to_off_cadence_marker(true);
    delayed_readiness_gates_public_tempo();
    std::puts("comparison capture boundary tests passed");return 0;
}
