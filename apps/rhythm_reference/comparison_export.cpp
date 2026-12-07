// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_export.h"
#include <desktop/compute_workers.h>
#include "comparison_config.h"
#include "comparison_input.h"
#include <desktop/numeric_project_document.h>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSysInfo>
#include <map>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace {
QString text(const std::string& value) {return QString::fromStdString(value);}
const char* aubio_acf_name(full_comparison::AubioAcfArm arm) noexcept {
    using Arm=full_comparison::AubioAcfArm;
    switch(arm){
    case Arm::EveryWindow:return "every-window";
    case Arm::DueOnly:return "due-only";
    case Arm::Progressive:return "progressive";
    case Arm::Automatic:return "automatic";
    }
    return "unknown";
}
QJsonObject output_json(const full_comparison::Output& output) {
    return {{"key",text(output.key)},{"semantic",text(output.semantic)},
        {"node",output.port.node},{"port",output.port.port},{"policy",text(output.policy)},
        {"time_basis",text(output.time_basis)},{"snapshot_node",output.snapshot.node},{"snapshot_port",output.snapshot.port},
        {"gate_node",output.gate.node},{"gate_port",output.gate.port},
        {"scalar_index",output.scalar_index},{"event_offset_seconds",output.event_offset_seconds},{"unit",text(output.unit)}};
}
void write(const QDir& directory,const QString& name,const QByteArray& bytes) {
    QFile file(directory.filePath(name));
    if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly) || file.write(bytes)!=bytes.size() || !file.flush())
        throw std::runtime_error("Cannot create fresh comparison artifact");
}
void save_synthetic_reference(const ComparisonArguments& args,const QDir& directory,const QJsonObject& measurements) {
    if(!args.synthetic || args.capacity || !measurements.value("complete").toBool())return;
    const auto extent=measurements.value("processed_extents").toArray().first().toObject();
    const auto reference=comparison_synthetic_reference(args.track_id,extent.value("end_s").toDouble(),measurements.value("input_sha256").toString().toLatin1());
    write(directory,"synthetic-reference.json",QJsonDocument(reference).toJson(QJsonDocument::Indented));
}
struct BufferLedger {
    std::map<const void*,qsizetype,std::less<const void*>> physical;
    QJsonArray rows;
    static void observe(void* user,const dataflow_runtime::NumericBufferAllocation& allocation) {
        static_cast<BufferLedger*>(user)->add(allocation);
    }
    void add(const dataflow_runtime::NumericBufferAllocation& allocation) {
        if(!allocation.storage_identity || !allocation.bytes)return;
        const auto [found,inserted]=physical.emplace(allocation.storage_identity,rows.size());
        const auto role=QString::fromUtf8(allocation.role.data(),qsizetype(allocation.role.size()));
        const QJsonObject alias{{"node",allocation.node},{"port",allocation.port},{"role",role}};
        if(inserted){rows.append(QJsonObject{{"buffer_id",QString("runtime/%1/%2/%3/%4").arg(allocation.node).arg(allocation.port).arg(role).arg(rows.size())},
            {"bytes",qint64(allocation.bytes)},{"owned",allocation.owned},{"scope","graph"},{"aliases",QJsonArray{alias}}});return;}
        auto row=rows[found->second].toObject();auto aliases=row.value("aliases").toArray();aliases.append(alias);
        row.insert("aliases",aliases);row.insert("bytes",std::max(row.value("bytes").toInteger(),qint64(allocation.bytes)));
        row.insert("owned",row.value("owned").toBool() || allocation.owned);rows[found->second]=row;
    }
};
using Parents=std::map<domain::NodeId,std::set<domain::NodeId>>;
using Consumers=std::map<domain::NodeId,std::set<QString>>;
Parents parents(const domain::NumericProcessingGraph& graph) {
    Parents result;
    for(const auto& edge:graph.edges)result[edge.to].insert(edge.from);
    for(const auto& binding:graph.configuration_bindings)result[binding.to].insert(binding.from);
    for(const auto& node:graph.nodes)if(node.clock_node>=0)result[node.id].insert(node.clock_node);
    return result;
}
void consume(Consumers& consumers,const Parents& dependencies,std::set<domain::NodeId> pending,const QString& consumer) {
    std::set<domain::NodeId> visited;
    while(!pending.empty()){
        const auto node=*pending.begin();pending.erase(pending.begin());
        if(node<0 || !visited.insert(node).second)continue;
        consumers[node].insert(consumer);const auto found=dependencies.find(node);
        if(found!=dependencies.end())pending.insert(found->second.begin(),found->second.end());
    }
}
std::set<domain::NodeId> method_roots(const full_comparison::Method& method) {
    std::set<domain::NodeId> result;
    for(const auto& output:method.outputs){result.insert(output.port.node);result.insert(output.snapshot.node);result.insert(output.gate.node);}
    return result;
}
const char* ownership(const std::set<QString>& consumers) {
    if(consumers.empty())return "unclaimed";
    if(consumers.size()>1)return "shared";
    return *consumers.begin()=="observer"?"observer":"method";
}
const domain::ConfiguredProcessingNode* node(const domain::NumericProcessingGraph& graph,domain::NodeId id) {
    const auto found=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate){return candidate.id==id;});
    return found==graph.nodes.end()?nullptr:&*found;
}
QString parameter_text(const domain::ConfiguredProcessingNode& configured,std::string_view key) {
    const domain::ResolvedProcessingNode resolved{configured.id,configured.kind,domain::NodeRole::Processor,
        configured.kind=="RealFourier" || configured.kind=="Fourier"?domain::ProcessingOperation::Fourier:domain::ProcessingOperation::Transform,
        configured.inputs,configured.outputs,&configured.parameters,configured.enabled};
    domain::ProcessingParameterView value;
    if(domain::resolve_processing_parameter(resolved,key,value)!=signal_contracts::Status::ok)return {};
    const auto* text=std::get_if<std::string_view>(&value);return text?QString::fromUtf8(text->data(),qsizetype(text->size())):QString{};
}
QJsonValue parameter_number(const domain::ConfiguredProcessingNode& configured,std::string_view key) {
    const domain::ResolvedProcessingNode resolved{configured.id,configured.kind,domain::NodeRole::Processor,
        configured.kind=="RealFourier" || configured.kind=="Fourier"?domain::ProcessingOperation::Fourier:domain::ProcessingOperation::Transform,
        configured.inputs,configured.outputs,&configured.parameters,configured.enabled};
    domain::ProcessingParameterView value;
    if(domain::resolve_processing_parameter(resolved,key,value)!=signal_contracts::Status::ok)return QJsonValue::Null;
    const auto* number=std::get_if<signal_contracts::NumericLiteral>(&value);
    return number?QJsonValue(std::visit([](auto n){return double(n);},*number)):QJsonValue::Null;
}
signal_contracts::NumericContract data_contract(std::span<const domain::ProcessingPort> ports) {
    const auto found=std::find_if(ports.begin(),ports.end(),[](const auto& port){return port.id==0;});
    if(found==ports.end())return {};
    const auto contract=found->contract.view();const auto* numeric=std::get_if<signal_contracts::NumericContract>(&contract);
    return numeric?*numeric:signal_contracts::NumericContract{};
}
QJsonObject fft_backend(const domain::ConfiguredProcessingNode& configured) {
    const auto input=data_contract(configured.inputs),output=data_contract(configured.outputs);
    const auto id=parameter_text(configured,"backend_id"),radix=parameter_text(configured,"radix");
    const auto precise=input.dtype==signal_contracts::DType::Float64;
    return {{"node",configured.id},{"kind",text(configured.kind)},{"backend_id",id},{"radix",radix},
        {"input_dtype",precise?"Float64":"Float32"},{"output_dtype",output.dtype==signal_contracts::DType::Float64?"Float64":"Float32"},
        {"implementation",precise?"dsp_kernels::detail::PreparedReferenceFourier":id.isEmpty()?"dsp_kernels::PreparedRfft":"dsp_kernels::PreparedFourierBackend"}};
}
const domain::ConfiguredProcessingNode* pcm_resampler(const domain::NumericProcessingGraph& graph,domain::NodeId frame) {
    const auto found=std::find_if(graph.edges.begin(),graph.edges.end(),[&](const auto& edge){return edge.to==frame && edge.input_port==0;});
    return found==graph.edges.end()?nullptr:node(graph,found->from);
}
}
QJsonObject comparison_consumers(const domain::NumericProcessingGraph& graph,const full_comparison::Composition& composition) {
    const auto dependencies=parents(graph);Consumers consumers;
    for(const auto& method:composition.methods)consume(consumers,dependencies,method_roots(method),text(method.family)+"/"+text(method.variant));
    consume(consumers,dependencies,{composition.observer.amplitude.node,composition.observer.features.node,composition.observer.history.node},"observer");
    QJsonObject result;
    for(const auto& configured:graph.nodes){const auto& claimed=consumers[configured.id];QJsonArray names;
        for(const auto& name:claimed)names.append(name);
        result.insert(QString::number(configured.id),QJsonObject{{"logical_consumers",names},{"ownership",ownership(claimed)}});}
    return result;
}
QJsonObject comparison_backends(const domain::NumericProcessingGraph& graph,const full_comparison::Composition& composition) {
    QJsonObject result;const auto* fft=node(graph,composition.frontend.real.node);
    if(fft && fft->kind=="RealFourier")result.insert("pcm_rfft",fft_backend(*fft));
    const auto* source=pcm_resampler(graph,composition.analysis_frame.node);
    if(source && source->kind=="PcmResampler")result.insert("pcm_resampler",QJsonObject{{"node",source->id},
        {"mode",parameter_text(*source,"mode")},{"quality",parameter_number(*source,"quality")},
        {"source_rate_hz",int(data_contract(source->inputs).clock.sample_rate)},{"target_rate_hz",int(data_contract(source->outputs).clock.sample_rate)},
        {"implementation","explicit desktop_resampling SpeexQ15 profile provider; algorithm-local ODF sinc is separate"}});
    return result;
}
QJsonArray comparison_prepared_buffers(const dataflow_runtime::PreparedGraph& plan,const dataflow_runtime::RuntimeContext& context) {
    BufferLedger result;plan.inspect_numeric_buffers(context,BufferLedger::observe,&result);return result.rows;
}
QJsonObject comparison_catalog(const full_comparison::Composition& composition) {
    QJsonArray methods;
    for(const auto& method:composition.methods){
        QJsonArray outputs;for(const auto& output:method.outputs)outputs.append(output_json(output));
        methods.append(QJsonObject{{"family",text(method.family)},{"variant",text(method.variant)},
            {"label",text(method.label)},{"confidence_meaning",text(method.confidence_meaning)},
            {"configuration",method.family=="librosa"?comparison_librosa_configuration(composition.configuration.librosa):QJsonDocument::fromJson(QByteArray::fromStdString(method.configuration)).object()},
            {"tempo_supported",method.tempo_supported},{"outputs",outputs}});
    }
    return {{"schema","rhythm-comparison-catalog.v1"},{"methods",methods},{"analysis_policy","all catalog members execute; selections affect observation metadata only"}};
}
QJsonObject comparison_configuration(const ComparisonArguments& args) {
    const auto& p=args.configuration.frontend;
    QJsonObject result{{"sample_rate_hz",int(p.sample_rate)},{"fft_size",int(p.fft_size)},{"hop_samples",int(p.hop_samples)},
        {"window",text(p.window_function)},{"periodic",p.periodic},{"grid_refresh_seconds",p.grid_refresh_seconds},
        {"source_rate_hz",int(args.configuration.source_rate)},{"packet_samples",int(args.configuration.packet_samples)},
        {"channel_policy",args.synthetic?"generated_mono":"mean"},
        {"observer",args.configuration.observer},{"selected_family",args.family},{"selected_variant",args.variant},
        {"measurement_mode",args.capacity?"capacity":"instrumented"}};
    if(args.configuration.aubio_btrack_pair){
        result.insert("execution_scope","aubio-btrack-pair");
        result.insert("aubio_acf_arm",aubio_acf_name(args.configuration.aubio_acf));
    }
    else result.insert("librosa",comparison_librosa_configuration(args.configuration.librosa));
    return result;
}
QJsonValue binary_hash() {
    static const auto result=[]()->QJsonValue{
        QFile file(QCoreApplication::applicationFilePath());
        if(!file.open(QIODevice::ReadOnly))return QJsonValue::Null;
        QCryptographicHash hash(QCryptographicHash::Sha256);if(!hash.addData(&file))return QJsonValue::Null;
        return QString::fromLatin1(hash.result().toHex());
    }();
    return result;
}
namespace {
void insert_execution_profile(QJsonObject& result,const ComparisonArguments& args) {
    result.insert("compute_workers",qint64(args.serial_oracle?0:args.tempogram_workers));
    result.insert("coordinator_computes",args.serial_oracle);
    result.insert("numeric_environment",QString::fromLatin1(desktop::ComputeWorkers::environment_description()));
    result.insert("ready_task_workers",qint64(args.serial_oracle?0:args.tempogram_workers));
    result.insert("execution_schedule",args.serial_oracle?"serial oracle":"Core DAG scheduler; per-node strands and ordered output frontiers");
    result.insert("resampler","SpeexQ15 quality5; explicit graph source/target rates; ODF sinc is separate");
}
}
QJsonObject comparison_profile(const ComparisonArguments& args,const QJsonObject& runtime_backends) {
    auto result=comparison_configuration(args);
    insert_execution_profile(result,args);
    result.insert("hardware",QJsonObject{{"architecture",QSysInfo::currentCpuArchitecture()},{"build_architecture",QSysInfo::buildCpuArchitecture()},
        {"kernel",QSysInfo::kernelType()},{"kernel_version",QSysInfo::kernelVersion()},{"product",QSysInfo::prettyProductName()}});
#ifdef _MSC_VER
    const auto compiler=QString("MSVC %1").arg(_MSC_VER);
#else
    const auto compiler=QString::fromLatin1(__VERSION__);
#endif
    result.insert("build",QJsonObject{{"qt",qVersion()},{"compiler",compiler},{"compiled",QString::fromLatin1(__DATE__ " " __TIME__)}});
    result.insert("instrumented",!args.capacity);result.insert("binary_sha256",binary_hash());
    result.insert("measurement_clock","std::chrono::steady_clock kernel elapsed wall intervals on compute workers; owner observes commits separately; intervals include preemption and are not thread/process CPU counters or hardware cycles");
#ifdef BARELIEF_RHYTHM_ADAPTER_VARIANT
    result.insert("adapter_variant",QString::fromLatin1(BARELIEF_RHYTHM_ADAPTER_VARIANT));
#else
    result.insert("adapter_variant","integrated");
#endif
#ifdef BARELIEF_RHYTHM_ADAPTER_OVERLAY_SHA256
    result.insert("adapter_overlay_sha256",QString::fromLatin1(BARELIEF_RHYTHM_ADAPTER_OVERLAY_SHA256));
#else
    result.insert("adapter_overlay_sha256",QJsonValue::Null);
#endif
#ifdef BARELIEF_RHYTHM_SOURCE_ID
    result.insert("source_tree",QString::fromLatin1(BARELIEF_RHYTHM_SOURCE_ID));
#else
    result.insert("source_tree",QJsonValue::Null);result.insert("source_tree_reason","not supplied by final frozen-source CMake configuration");
#endif
    result.insert("backend",runtime_backends);
    const auto identity=QCryptographicHash::hash(QJsonDocument(result).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
    result.insert("id","full-comparison-v1/"+QString::fromLatin1(identity));return result;
}
void save_comparison_artifacts(const ComparisonArguments& args,const domain::NumericProcessingGraph& graph,const QJsonObject& measurements) {
    if(args.output.isEmpty() || QDir(args.output).exists())throw std::invalid_argument("Comparison output must be a fresh directory");
    if(!QDir().mkpath(args.output))throw std::runtime_error("Cannot create comparison output directory");
    const QDir directory(args.output);desktop::NumericProjectDocument document;
    if(!desktop::create_numeric_project(graph,{},document) || !desktop::save_numeric_project(document,directory.filePath("graph.json")))
        throw std::runtime_error("Cannot save loadable common graph project");
    const auto data_name=args.capacity?QString("capacity.json"):QString("measurements.json");
    write(directory,data_name,QJsonDocument(measurements).toJson(QJsonDocument::Compact));
    save_synthetic_reference(args,directory,measurements);
    QFile graph_file(directory.filePath("graph.json"));
    if(!graph_file.open(QIODevice::ReadOnly))throw std::runtime_error("Cannot hash saved graph project");
    const auto graph_hash=QCryptographicHash::hash(graph_file.readAll(),QCryptographicHash::Sha256).toHex();
    write(directory,"manifest.json",QJsonDocument(QJsonObject{{"schema","rhythm-comparison-artifacts.v1"},
        {args.capacity?QString("capacity"):QString("measurement"),data_name},{"graph","graph.json"},{"graph_sha256",QString::fromLatin1(graph_hash)},
        {"configuration",comparison_configuration(args)},{"profile",measurements.value("profile")}}).toJson(QJsonDocument::Indented));
}
