// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_run.h"
#include "research_profile.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

namespace {
using namespace signal_contracts;
using namespace dataflow_runtime;
void check(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL comparison execution: %s\n",message);std::exit(1);}
}
class HeldWorker final:public ReadyTaskExecutor {
public:
    void ready(ReadyTaskQueue&) noexcept override {}
    void completed() noexcept override {}
};
struct PreparedInventory {std::set<domain::NodeId> ids;std::optional<domain::PortIdentity> sample_rate;};
PreparedInventory prepared_inventory(const PreparedGraph& plan) {
    PreparedInventory result;
    plan.inspect_numeric_stages([](void* raw,const NumericPreparedStage& stage){
        auto& inventory=*static_cast<PreparedInventory*>(raw);
        inventory.ids.insert(stage.node);
        if(stage.node==4 && stage.kind=="Number" && stage.origin=="metadata_literal")inventory.sample_rate=stage.metadata_output;
    },&result);
    return result;
}
void verify_prepared_inventory(const PreparedGraph& plan) {
    const auto inventory=prepared_inventory(plan);
    check(inventory.ids==std::set<domain::NodeId>{1,3,4},"compiled inventory retains the busy source and its actual Number stage, excluding the routing alias");
    check(inventory.sample_rate==domain::PortIdentity{1,domain::sample_rate_output},
        "generated Number stage identifies the declared sample-rate output it replaced");
}
NumericSubmission submit_inventory_packet(const PreparedGraph& plan,RuntimeContext& context) {
    const auto contract=std::get<NumericContract>(*plan.port_contract(1,domain::PortDirection::Output,0));
    const std::array<float,64> pcm{};
    const PlaneLayout plane{0,{sizeof(float),0}};
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;
    stamp.sample_count=pcm.size();stamp.has_sample_interval=true;stamp.discontinuity=true;
    const NumericView view{&contract,std::as_bytes(std::span(pcm)),{&plane,1},{pcm.size(),1}};
    return plan.submit_numeric_ports(1,0,{stamp,view},context,{1,1});
}
void prepared_inventory_preserves_a_busy_stage() {
    examples::Builder graph({48000,512,64,32});
    graph.add(1,"AudioSource");graph.chain(2,"Reroute",1);
    graph.chain(3,"FrameStride",2,examples::transform({{"every_n",NumericLiteral{std::uint64_t{1}}}}));
    HeldWorker worker;auto profile=offline_research_profile({});profile.ready_task_executor=&worker;
    std::shared_ptr<const PreparedGraph> plan;std::unique_ptr<RuntimeContext> context;
    check(PreparedGraph::prepare_numeric(graph.finish(),profile,plan,context)==Status::ok,"prepare a real source and a physical stage through a routing alias");
    check(plan->node_stats(1,*context).has_value() && !plan->node_stats(2,*context) &&
        plan->port_contract(2,domain::PortDirection::Output,0),"initial counters identify a real idle stage and a logical alias port");
    check(submit_inventory_packet(*plan,*context).admission==NumericAdmission::Accepted,"accept a real packet into the held worker queue");
    check(context->has_pending_tasks() && !plan->node_stats(1,*context),"the prepared source's mutable counters are unavailable under worker ownership");
    verify_prepared_inventory(*plan);
    while(context->has_pending_tasks()){
        check(context->ready_task_queue()->run_one(),"drain actual prepared work held by the fixture");
        check(plan->commit_ready_tasks(*context,{1,1})==Status::ok,"commit the actual graph continuation");
    }
    const auto counters=plan->node_stats(1,*context);
    check(counters && counters->calls==1,"committed source counters advance independently of prepared stage identity");
    verify_prepared_inventory(*plan);
}
void checked_output(examples::Builder& graph,rhythm_frontend::Port source) {
    auto output=std::get<NumericContract>(graph.output(source.node,source.port).view());
    output.dtype=DType::Int8;output.representation.normalization=Normalization::SignedUnit;output.representation.alignment=alignof(std::int8_t);
    auto& node=graph.node(30000);auto& policy=std::get<domain::ConverterProcessingParameters>(node.parameters).policy;
    policy.scaling.mode=ScaleMode::PcmDenormalize;policy.precision_loss=PrecisionLoss::RejectInexact;policy.overflow=Overflow::Reject;
    check(own_processing_contract(output,graph.limits.frame,graph.limits.max_owned_metadata_bytes,node.outputs[0].contract)==Status::ok,"own explicit checked conversion output");
    graph.derive(30000);
}
void fault_branch(full_comparison::Composition& composition,rhythm_frontend::Port source,const char* variant,bool internal=false) {
    auto& graph=composition.graph;
    graph.chain(30000,"Converter",source.node,{},source.port);checked_output(graph,source);
    if(internal)graph.chain(30001,"FrameStride",30000,
        examples::transform({{"every_n",NumericLiteral{std::uint64_t{1}}}}));
    full_comparison::Method method;method.family="fixture";method.variant=variant;
    method.configuration="{\"precision_loss\":\"reject_inexact\",\"target\":\"Int8\"}";
    full_comparison::Output port;port.key="checked";port.semantic="diagnostic";port.port={internal?30001:30000,0};method.outputs.push_back(port);
    composition.methods.push_back(std::move(method));
}
QJsonObject report(const QString& directory) {
    QFile file(QDir(directory).filePath("measurements.json"));check(file.open(QIODevice::ReadOnly),"read actual execution artifact");
    const auto document=QJsonDocument::fromJson(file.readAll());check(document.isObject(),"actual JSON export");return document.object();
}
void downstream_error_keeps_finite_ingress() {
    QTemporaryDir directory;check(directory.isValid(),"isolated regression directory");
    ComparisonArguments args;args.synthetic=true;args.synthetic_seconds=.5;args.output=directory.filePath("actual-error-run");
    auto composition=full_comparison::make(args.configuration);const auto original=composition.methods.size();
    fault_branch(composition,composition.frontend.unwindowed_pcm,"checked-conversion-failure");
    check(run_comparison(args,std::move(composition))==3,"actual arithmetic failure returns nonzero after exporting coverage");
    const auto actual=report(args.output);const auto telemetry=actual.value("telemetry").toObject();
    check(!actual.value("complete").toBool() && actual.value("processing_status").toInt()!=0,"first processing failure remains explicit");
    check(std::abs(actual.value("processed_extents").toArray().first().toObject().value("end_s").toDouble()-.5)<1e-12,"valid later PCM packets continue to complete actual source extent");
    const auto packets=actual.value("packet_timings").toArray();check(packets.size()==6,"all six actual native packets are processed");
    for(const auto packet:packets)check(packet.toObject().value("ingress_accepted").toBool(),"downstream error does not become source rejection");
    const auto streams=actual.value("streams").toArray();check(std::size_t(streams.size())==original+1,"all classical catalog methods remain active beside explicit failure fixture");
    std::set<QString> families;std::size_t errors=0,independent=0,output_errors=0;
    for(const auto stream:streams){const auto method=stream.toObject();families.insert(method.value("family").toString());
        const auto frames=method.value("frames").toArray();check(frames.size()==telemetry.value("analysis_frames").toInt(),"every actual analysis frame remains covered");
        if(method.value("family")=="fixture"){
            for(const auto frame:frames)errors+=frame.toObject().value("status")=="error";
            output_errors=std::size_t(method.value("diagnostics").toArray().first().toObject().value("errors").toInteger());
        }
        if(method.value("family")=="essentia" && method.value("variant")=="shared-features")
            for(const auto frame:frames)independent+=frame.toObject().value("status")=="available";
    }
    check(errors>0 && telemetry.value("node_errors").toInteger()>0,"actual checked arithmetic failure contributes error coverage and node counts");
    check(errors==24 && output_errors==24,"all24 actual in-frame arithmetic failures contribute per-output error diagnostics");
    check(independent==std::size_t(telemetry.value("analysis_frames").toInt()) && families.size()==6,"independent classical family continues every frame");
}
void native_contract(const domain::ConfiguredProcessingNode& node,rhythm_frontend::Port source,std::uint32_t rate) {
    const auto output=std::find_if(node.outputs.begin(),node.outputs.end(),[&](const auto& port){return port.id==source.port;});
    check(output!=node.outputs.end(),"actual native source output exists");
    const auto value=output->contract.view();const auto* contract=std::get_if<NumericContract>(&value);
    check(contract && contract->dtype==DType::Float32 && contract->shape.rank==Rank::Vector && contract->channel_order.size()==1 &&
        contract->representation.normalization==Normalization::FloatUnit && contract->clock.sample_rate==rate && contract->clock.tick_seconds==Ratio{1,rate},
        "packet fault uses actual mono normalized Float32 AudioSource at the native clock");
}
rhythm_frontend::Port native_source(const full_comparison::Composition& composition) {
    const auto& graph=composition.graph.graph;auto source=composition.frontend.pcm;
    for(std::size_t depth=0;depth<graph.nodes.size();++depth){
        const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate){return candidate.id==source.node;});
        check(node!=graph.nodes.end(),"upstream native source node exists");
        if(node->kind=="AudioSource"){native_contract(*node,source,composition.configuration.source_rate);return source;}
        const auto edge=std::find_if(graph.edges.begin(),graph.edges.end(),[&](const auto& candidate){return candidate.to==source.node && candidate.input_port==0;});
        check(edge!=graph.edges.end(),"follow actual upstream PCM input edge");source={edge->from,edge->output_port};
    }
    check(false,"native PCM upstream traversal must reach AudioSource without a cycle");return {};
}
void packet_error_stays_outside_frames() {
    QTemporaryDir directory;check(directory.isValid(),"isolated packet regression directory");
    ComparisonArguments args;args.synthetic=true;args.synthetic_seconds=.5;args.output=directory.filePath("actual-packet-error-run");
    auto composition=full_comparison::make(args.configuration);const auto original=composition.methods.size();
    fault_branch(composition,native_source(composition),"checked-native-packet-failure");
    check(run_comparison(args,std::move(composition))==3,"packet branch arithmetic errors remain actual failed runs");
    const auto actual=report(args.output),telemetry=actual.value("telemetry").toObject();
    check(!actual.value("complete").toBool() && actual.value("processing_status").toInt()!=0 && telemetry.value("node_errors").toInteger()>0,"packet/global status and physical node errors remain explicit");
    check(std::abs(actual.value("processed_extents").toArray().first().toObject().value("end_s").toDouble()-.5)<1e-12 && actual.value("packet_timings").toArray().size()==6,"valid source continues through every packet despite packet branch errors");
    const auto streams=actual.value("streams").toArray();check(std::size_t(streams.size())==original+1,"packet fixture keeps every classical method active");
    std::size_t fixture_rows=0,independent=0;
    for(const auto stream:streams){const auto method=stream.toObject();const auto frames=method.value("frames").toArray();
        check(frames.size()==telemetry.value("analysis_frames").toInt(),"packet errors do not fabricate or omit actual analysis frames");
        if(method.value("family")=="fixture")check(method.value("diagnostics").toArray().first().toObject().value("errors").toInteger()==0,"outside packet errors do not inflate in-frame output error diagnostics");
        for(const auto frame:frames){const auto row=frame.toObject();
            if(method.value("family")=="fixture"){
                check(row.value("status")=="unavailable" && row.value("publication_lineage").isNull() &&
                    !row.value("failed_ingress_ticket").toString().isEmpty() && !row.contains("execution_error"),
                    "outside packet failure cites the ingress ticket without fabricating a frame error or publication");++fixture_rows;
            }
            if(method.value("family")=="essentia" && method.value("variant")=="shared-features")independent+=row.value("status")=="available";
        }
    }
    check(fixture_rows==std::size_t(telemetry.value("analysis_frames").toInt()) && independent==fixture_rows,"unaffected family has valid coverage beside explicitly unavailable packet fixture");
    check(telemetry.value("outside_frame_method_errors").toInteger()==6,"all six actual packet failures remain outside-frame diagnostics");
}
QJsonObject find_stream(const QJsonObject& actual,const char* family,const char* variant) {
    const auto streams=actual.value("streams").toArray();
    for(const auto item:streams){
        const auto stream=item.toObject();
        if(stream.value("family")==family && stream.value("variant")==variant)return stream;
    }
    check(false,"fixture stream exists in actual artifact");return {};
}
std::set<QString> accepted_tickets(const QJsonObject& actual) {
    std::set<QString> result;
    const auto packets=actual.value("packet_timings").toArray();
    for(const auto item:packets){
        const auto packet=item.toObject();const auto ticket=packet.value("ingress_ticket").toString();
        check(packet.value("ingress_accepted").toBool() && !ticket.isEmpty(),"processing failures retain PCM acceptance and its ticket");
        check(result.insert(ticket).second,"each accepted PCM packet has a distinct ingress ticket");
    }
    check(result.size()==6,"all six native PCM packets are accepted");return result;
}
QJsonArray causal_coverage(const QJsonObject& actual) {
    const auto tickets=accepted_tickets(actual);
    const auto fixture=find_stream(actual,"fixture","internal-checked-conversion-failure");
    const auto independent=find_stream(actual,"essentia","shared-features").value("frames").toArray();
    const auto observed=fixture.value("frames").toArray();
    check(observed.size()==independent.size(),"failure adds coverage only to real observations");
    check(fixture.value("diagnostics").toArray().first().toObject().value("errors").toInteger()==0,"an internal failure never invents an endpoint publication error");
    QJsonArray results;std::set<QString> windows;
    for(qsizetype i=0;i<observed.size();++i){
        const auto row=observed[i].toObject();const auto sibling=independent[i].toObject();
        check(sibling.value("status")=="available" && !sibling.contains("execution_error"),"an independent frontend sibling remains available");
        if(!row.contains("execution_error"))continue;
        const auto error=row.value("execution_error").toObject();const auto window=error.value("causal_ticket").toString();
        check(row.value("status")=="error" && row.value("bpm").isNull() && row.value("publication_lineage").isNull(),"causal failure has explicit coverage without a fabricated method publication");
        check(error.value("node").toInt()==30000 && error.value("status").toInt()==actual.value("processing_status").toInt(),"coverage names the internal failing node and original status");
        check(error.value("count").toInt()==1,"each observation records the single concrete failure once");
        check(tickets.contains(error.value("ingress_ticket").toString()) && !window.isEmpty() && windows.insert(window).second,"failure cites its accepted PCM packet and exact unique analysis window");
        results.append(QJsonObject{{"lineage",row.value("observation_lineage")},{"node",error.value("node")},
            {"status",error.value("status")},{"ingress_ticket",error.value("ingress_ticket")}});
    }
    check(results.size()==24 && actual.value("telemetry").toObject().value("analysis_window_execution_failures").toInteger()==24,"each actual failed internal invocation contributes one exact annotation");
    return results;
}
QJsonArray internal_failure_coverage(bool serial) {
    QTemporaryDir directory;check(directory.isValid(),"isolated internal failure regression directory");
    ComparisonArguments args;args.synthetic=true;args.synthetic_seconds=.5;args.serial_oracle=serial;
    args.output=directory.filePath("actual-internal-error-run");
    auto composition=full_comparison::make(args.configuration);
    fault_branch(composition,composition.frontend.unwindowed_pcm,"internal-checked-conversion-failure",true);
    check(run_comparison(args,std::move(composition))==3,"actual accepted internal failure produces an incomplete artifact");
    const auto actual=report(args.output);
    check(!actual.value("complete").toBool() && actual.value("processing_status").toInt()!=0,"whole-run failure remains explicit");
    return causal_coverage(actual);
}
QJsonObject verify_short_packet_failure(const QJsonObject& actual) {
    const auto telemetry=actual.value("telemetry").toObject();
    const auto packets=actual.value("packet_timings").toArray();
    check(packets.size()==1 && !actual.value("complete").toBool(),"the short failed run exports one attempted packet");
    check(actual.value("processing_status").toInt()==int(Status::invalid_argument),"checked PCM conversion reports its original precision-loss status");
    check(telemetry.value("analysis_frames").toInt()==0 && telemetry.value("analysis_window_execution_failures").toInt()==0 &&
        telemetry.value("packet_execution_failures").toInt()==1,"the packet fails before any real analysis marker");
    const auto streams=actual.value("streams").toArray();
    for(const auto item:streams)
        check(item.toObject().value("frames").toArray().isEmpty(),"a packet failure cannot create method frame rows");
    const auto fixture=find_stream(actual,"fixture","checked-native-packet-failure");
    check(fixture.value("diagnostics").toArray().first().toObject().value("errors").toInteger()==0,
        "a packet failure cannot create a frame-scoped endpoint error");
    const auto packet=packets.first().toObject();const auto error=packet.value("execution_error").toObject();
    check(packet.value("ingress_accepted").toBool() && packet.value("accepted_sample_count").toInt()==1200 &&
        packet.value("ingress_ticket")=="1" && error.value("ingress_ticket")==packet.value("ingress_ticket"),
        "the error cites the only accepted packet and retains its full PCM extent");
    check(error.value("node").toInt()==30000 && error.value("count").toInt()==1 && error.value("status")==actual.value("processing_status"),
        "the packet receipt reports the single concrete failed converter and its original status");
    const auto affected=error.value("affected_methods").toArray();
    check(affected.size()==1 && affected.first().toObject().value("family")=="fixture" &&
        affected.first().toObject().value("variant")=="checked-native-packet-failure","only the dependent method has packet error coverage");
    return error;
}
QJsonObject short_packet_failure(bool serial) {
    QTemporaryDir directory;check(directory.isValid(),"isolated short packet regression directory");
    ComparisonArguments args;args.synthetic=true;args.synthetic_seconds=.025;args.serial_oracle=serial;
    args.output=directory.filePath("actual-short-packet-error");
    auto composition=full_comparison::make(args.configuration);
    fault_branch(composition,native_source(composition),"checked-native-packet-failure");
    check(run_comparison(args,std::move(composition))==3,"accepted short PCM exports failure without requiring an analysis marker");
    return verify_short_packet_failure(report(args.output));
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);prepared_inventory_preserves_a_busy_stage();downstream_error_keeps_finite_ingress();packet_error_stays_outside_frames();
    const auto serial=internal_failure_coverage(true);const auto worker=internal_failure_coverage(false);
    check(serial==worker,"inline and worker execution record exactly the same causal failure coverage");
    const auto serial_packet=short_packet_failure(true);const auto worker_packet=short_packet_failure(false);
    check(serial_packet==worker_packet,"inline and worker execution record exactly the same pre-window packet failure");
    std::puts("comparison execution error coverage tests passed");return 0;
}
