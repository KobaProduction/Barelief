#include <application/editor_contracts.h>
#include <core/telemetry.h>
#include "core_app/scheme_editor/numeric_editor_model.h"
#include "core_app/scheme_editor/audio_node_model.h"
#include "numeric_graph_draft.h"
#include "barelief/ui_text.h"
#include <desktop/editor_project_access.h>
#include <QHash>
#include <QJsonDocument>
#include <QtNodes/internal/ConnectionIdUtils.hpp>
#include <QJsonArray>
#include <QSignalBlocker>
#include <algorithm>
#include <limits>
#include <numeric>
#include <cmath>
#include <set>
#include <tuple>
#include <type_traits>
#include <QTreeWidget>
#include <QScopedValueRollback>

namespace {
auto edge_key(QtNodes::ConnectionId e){return std::make_tuple(e.outNodeId,e.outPortIndex,e.inNodeId,e.inPortIndex);}
bool unique_sample_clock_bindings(const application::editor_graph::NumericProcessingGraph& graph) {
    for(const auto& binding:graph.configuration_bindings)
        if(!application::editor_graph::presentation_configuration_binding(graph,binding) &&
           binding.input==application::editor_graph::ConfigurationRole::SampleClock &&
           std::count_if(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),[&](const auto& other){
               return other.to==binding.to && other.input==binding.input;
           })!=1)return false;
    return true;
}
QJsonObject without_view_configuration_edges(QJsonObject visual,const application::editor_graph::NumericProcessingGraph& graph) {
    QJsonArray retained;
    const auto connections=visual.value("connections").toArray();
    for(const auto& item:connections) {
        const auto wire=item.toObject();
        const auto role=wire.value("configuration").toInt(-1);
        const application::editor_graph::ConfigurationBinding binding{wire.value("outNodeId").toInt(-1),
            wire.value("inNodeId").toInt(-1),application::editor_graph::ConfigurationRole(role),
            application::editor_graph::ConfigurationRole(role)};
        if(role<0 || !application::editor_graph::presentation_configuration_binding(graph,binding))retained.append(item);
    }
    visual["connections"]=retained;
    return visual;
}
}
void NumericEditorGraphModel::load_validated_document(const QJsonObject& json,
    const application::editor_graph::NumericProcessingGraph& decoded) {
    _execution_interval=decoded.execution_interval;
    _graph_id=json.value("graph_id").toString("main").toStdString();_edge_policies.clear();
    load_document_policies(json);
    QScopedValueRollback<bool> strict(_allow_connection_clock_adaptation,false);
    DataFlowGraphModel::load(without_view_configuration_edges(json,decoded));
    retain_view_configuration(decoded);
    restore_document_nodes(decoded);
    refresh_bound_parameters();
}
void NumericEditorGraphModel::load(const QJsonObject& json) {
    if(json.value("version").toInt()!=5 || json.value("processing_version").toInt()!=4)return;
    application::editor_graph::NumericProcessingGraph decoded;
    if(!desktop::decode_numeric_editor_graph(QJsonDocument(json).toJson(QJsonDocument::Compact),decoded))return;
    if(!unique_sample_clock_bindings(decoded))return;
    const auto registry=dataModelRegistry();
    if(std::any_of(decoded.nodes.begin(),decoded.nodes.end(),[&](const auto& node){
        return !numeric_editor::registered_model(*registry,QString::fromStdString(node.kind));
    }))return;
    load_validated_document(json,decoded);
}
void NumericEditorGraphModel::load_document_policies(const QJsonObject& json) {
    const auto saved_connections=json.value("connections").toArray();
    for(const auto value:saved_connections){auto object=value.toObject();_edge_policies[edge_key(QtNodes::fromJson(object))]=std::uint8_t(object.value("conversion").toInt());}
}
void NumericEditorGraphModel::restore_document_nodes(const application::editor_graph::NumericProcessingGraph& graph) {
    for(const auto& resolved:graph.nodes)if(auto* model=delegateModel<AudioNodeModel>(QtNodes::NodeId(resolved.id));model && model->numeric_node()){
        auto node=*model->numeric_node();node.clock_node=resolved.clock_node;
        const auto binding=std::find_if(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),[&](const auto& value){return value.to==resolved.id && value.input==application::editor_graph::ConfigurationRole::SampleClock;});
        if(binding!=graph.configuration_bindings.end() &&
            !application::editor_graph::presentation_configuration_binding(graph,*binding))node.clock_node=binding->from;
        model->set_numeric_node(node);
    }
}
QJsonObject NumericEditorGraphModel::save() const {
    auto result=DataFlowGraphModel::save();
    // QtNodes stores connectivity in an unordered set. Reconnecting changed
    // contracts must not change the document solely through iteration order.
    std::vector<QJsonObject> nodes;
    const auto saved_nodes=result.value("nodes").toArray();
    for(const auto value:saved_nodes)nodes.push_back(value.toObject());
    std::sort(nodes.begin(),nodes.end(),[](const auto& a,const auto& b){return a.value("id").toInteger()<b.value("id").toInteger();});
    QJsonArray nodeArray;for(const auto& node:nodes)nodeArray.append(node);result["nodes"]=nodeArray;
    save_document_connections(result);
    save_document_metadata(result);
    return result;
}
QJsonObject NumericEditorGraphModel::document_connection(QJsonObject edge) const {
    const auto id=QtNodes::fromJson(edge);
    if(auto binding=configuration_binding(id))edge["configuration"]=int(binding->input);
    else edge["conversion"]=int(connection_policy(id));
    return edge;
}
void NumericEditorGraphModel::save_document_connections(QJsonObject& result) const {
    std::vector<QJsonObject> connections;
    const auto saved_connections=result.value("connections").toArray();
    for(const auto value:saved_connections){
        connections.push_back(document_connection(value.toObject()));
    }
    const auto key=[](const QJsonObject& value){const auto e=QtNodes::fromJson(value);return std::tuple{e.outNodeId,e.outPortIndex,e.inNodeId,e.inPortIndex};};
    std::sort(connections.begin(),connections.end(),[&](const auto& a,const auto& b){return key(a)<key(b);});
    QJsonArray edges;for(const auto& edge:connections)edges.append(edge);result["connections"]=edges;
}
void NumericEditorGraphModel::save_document_metadata(QJsonObject& result) const {
    if(has_numeric_nodes()){result["version"]=5;result["processing_version"]=4;result["graph_id"]=QString::fromStdString(_graph_id);result["execution_interval"]=QJsonObject{
    {"numerator",QJsonObject{{"dtype","int64"},{"decimal",QString::number(_execution_interval.numerator)}}},
    {"denominator",QJsonObject{{"dtype","uint64"},{"decimal",QString::number(_execution_interval.denominator)}}}};}
    std::vector<application::editor_graph::ConfigurationBinding> links;
    for(const auto& binding:_view_configuration_links)
        if(nodeExists(QtNodes::NodeId(binding.to)))
            links.push_back(binding);
    if(!links.empty())result["configuration_bindings"]=desktop::encode_view_configuration(links);
}
application::editor_graph::Edge NumericEditorGraphModel::canonical_edge(QtNodes::ConnectionId edge) const {
    auto* self=const_cast<NumericEditorGraphModel*>(this);
    auto* a=self->delegateModel<AudioNodeModel>(edge.outNodeId);auto* b=self->delegateModel<AudioNodeModel>(edge.inNodeId);
    return {application::editor_graph::NodeId(edge.outNodeId),application::editor_graph::NodeId(edge.inNodeId),a->port_id(QtNodes::PortType::Out,edge.outPortIndex),b->port_id(QtNodes::PortType::In,edge.inPortIndex),connection_policy(edge)};
}
QtNodes::ConnectionId NumericEditorGraphModel::connection_id(const application::editor_graph::Edge& edge) const {
    auto* self=const_cast<NumericEditorGraphModel*>(this);
    auto* a=self->delegateModel<AudioNodeModel>(QtNodes::NodeId(edge.from));auto* b=self->delegateModel<AudioNodeModel>(QtNodes::NodeId(edge.to));
    return {QtNodes::NodeId(edge.from),a?a->port_index(QtNodes::PortType::Out,edge.output_port):QtNodes::InvalidPortIndex,QtNodes::NodeId(edge.to),b?b->port_index(QtNodes::PortType::In,edge.input_port):QtNodes::InvalidPortIndex};
}
void NumericEditorGraphModel::append_numeric_graph_nodes(application::editor_graph::NumericProcessingGraph& graph,
    const std::vector<QtNodes::NodeId>& sorted) const {
    auto* self=const_cast<NumericEditorGraphModel*>(this);
    for(auto id:sorted)if(auto* node=self->delegateModel<AudioNodeModel>(id);node && node->numeric_node())
        graph.nodes.push_back(*node->numeric_node());
}
application::editor_graph::NumericProcessingGraph NumericEditorGraphModel::numeric_graph() const {
    application::editor_graph::NumericProcessingGraph graph;
    graph.graph_id=_graph_id;graph.versions=_versions;graph.execution_interval=_execution_interval;
    auto ids=allNodeIds();std::vector<QtNodes::NodeId> sorted(ids.begin(),ids.end());std::sort(sorted.begin(),sorted.end());
    append_numeric_graph_nodes(graph,sorted);
    append_numeric_graph_edges(graph,sorted);
    for(const auto& binding:_view_configuration_links)
        if(nodeExists(QtNodes::NodeId(binding.to)))graph.configuration_bindings.push_back(binding);
    return graph;
}
void NumericEditorGraphModel::retain_view_configuration(const application::editor_graph::NumericProcessingGraph& graph) {
    _view_configuration_links.clear();
    for(const auto& binding:graph.configuration_bindings)
        if(application::editor_graph::presentation_configuration_binding(graph,binding))_view_configuration_links.push_back(binding);
}
void NumericEditorGraphModel::append_numeric_graph_edges(application::editor_graph::NumericProcessingGraph& graph,
    const std::vector<QtNodes::NodeId>& sorted) const {
    for(auto id:sorted)for(auto edge:allConnectionIds(id))if(edge.outNodeId==id){
        if(auto binding=configuration_binding(edge))graph.configuration_bindings.push_back(*binding);
        else graph.edges.push_back(canonical_edge(edge));
    }
}
bool NumericEditorGraphModel::synchronize_native_sources(QString* error) {
    auto graph=numeric_graph();
    if(!resolve_native_sources(graph,error))return false;
    replace_clock_graph(graph);return true;
}
namespace {
QJsonObject selected_capture_device(const QJsonArray& choices,const QString& wanted) {
    for(const auto& value:choices) {
        const auto device=value.toObject();
        if(wanted.isEmpty()?device.value("is_default").toBool():device.value("id").toString()==wanted)return device;
    }
    return {};
}
QString native_source_failure(const desktop::NumericSourceFormatDiagnostic& diagnostic) {
    using E=desktop::NumericSourceFormatError;
    switch(diagnostic.error) {
    case E::None:return {};
    case E::UnsupportedBounds:return ui::text("Node %1: unsupported native source format").arg(diagnostic.node);
    case E::AdmissionLimit:return ui::text("Node %1: native source format exceeds the execution profile").arg(diagnostic.node);
    case E::MissingSource:return ui::text("Node %1: source is missing").arg(diagnostic.node);
    case E::InvalidContract:return ui::text("Node %1: invalid native source contract").arg(diagnostic.node);
    case E::ConnectedOutputUnavailable:return ui::text("Node %1: connected output %2 is unavailable in the native format").arg(diagnostic.node).arg(diagnostic.port.value_or(0));
    case E::IncompatibleRoute:
        if(diagnostic.route && diagnostic.route->node>=0)
            return ui::text("Source %1: native format is incompatible with input %2 on node %3")
                .arg(diagnostic.node).arg(diagnostic.route->port).arg(diagnostic.route->node);
        return ui::text("Node %1: native source format is incompatible with the route").arg(diagnostic.node);
    }
    return ui::text("Unsupported node settings");
}
bool apply_native_device_format(application::editor_graph::NumericProcessingGraph& graph,application::editor_graph::NodeId id,
    std::uint32_t rate,std::uint32_t channels,const application::editor_graph::ProcessingAdmissionLimits* limits,QString* error) {
    if(!channels || !rate)return true; // Unavailable devices retain their known zero-continuity contract.
    if(!limits){if(error)*error=ui::text("Native source execution profile is unavailable");return false;}
    desktop::NumericSourceFormatDiagnostic diagnostic;
    if(desktop::resolve_numeric_source_format(graph,id,rate,channels,*limits,nullptr,&diagnostic))return true;
    if(error)*error=native_source_failure(diagnostic);
    return false;
}
std::uint32_t capture_format_field(const QJsonObject& device,const char* key) {
    return std::uint32_t(std::max(0,device.value(QLatin1String(key)).toInt()));
}
}
QJsonObject NumericEditorGraphModel::lookup_capture_device(int kind,const QString& id,QString* error,
    const DefaultCaptureFormats* formats) const {
    if(formats && id.isEmpty()) {
        const auto& selected=formats->devices.at(std::size_t(kind));
        if(!selected)return {};
        return {{"native_sample_rate",int(selected->native_sample_rate)},{"native_channels",int(selected->native_channels)}};
    }
    if(_capture_device_lookup)return _capture_device_lookup(kind,id,error);
    if(!_capture_device_provider)return {};
    return selected_capture_device(_capture_device_provider(kind,error),id);
}
bool NumericEditorGraphModel::resolve_native_source(application::editor_graph::NumericProcessingGraph& graph,
    application::editor_graph::NodeId id,const QJsonObject& adapter,QString* error,const DefaultCaptureFormats* formats) const {
    BARELIEF_PROFILE_FUNCTION();
    const auto source=std::find_if(graph.nodes.begin(),graph.nodes.end(),[id](const auto& node){return node.id==id;});
    if(source==graph.nodes.end())return false;
    const auto kind=numeric_editor::capture_source_kind(*source);
    if(kind<0){if(error)*error=ui::text("Unsupported node settings");return false;}
    const auto* limits=_admission_limits?&*_admission_limits:nullptr;
    QString discovery_error;
    const auto selected=lookup_capture_device(kind,adapter.value("device_identity").toString(),&discovery_error,formats);
    return apply_native_device_format(graph,id,capture_format_field(selected,"native_sample_rate"),
        capture_format_field(selected,"native_channels"),limits,error);
}
namespace {
bool collect_native_sources(const application::editor_graph::NumericProcessingGraph& graph,
    std::vector<application::editor_graph::NodeId>& ids,QString* error) {
    for(const auto& node:graph.nodes)if(node.kind=="AudioSource") {
        if(numeric_editor::capture_source_kind(node)<0) {
            if(error)*error=ui::text("Unsupported node settings");
            return false;
        }
        ids.push_back(node.id);
    }
    return true;
}
}
QJsonObject NumericEditorGraphModel::native_source_adapter(application::editor_graph::NodeId id,
    const QJsonObject* imported_adapters) const {
    auto* self=const_cast<NumericEditorGraphModel*>(this);
    auto* model=self->delegateModel<AudioNodeModel>(QtNodes::NodeId(id));
    if(imported_adapters)return imported_adapters->value(QString::number(id)).toObject();
    return model?model->adapter():QJsonObject{};
}
bool NumericEditorGraphModel::resolve_native_sources(application::editor_graph::NumericProcessingGraph& graph,
    QString* error,const QJsonObject* imported_adapters,const DefaultCaptureFormats* formats) const {
    if(!_capture_device_provider && !formats)return true;
    std::vector<application::editor_graph::NodeId> ids;
    if(!collect_native_sources(graph,ids,error))return false;
    for(const auto id:ids)
        if(!resolve_native_source(graph,id,native_source_adapter(id,imported_adapters),error,formats))return false;
    return true;
}

namespace {
bool resolve_export_configuration(application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::ProcessingAdmissionLimits& limits,QString* error) {
    application::editor_graph::NumericProcessingGraph resolved;
    if(!application::editor_graph::resolve_configuration_bindings(graph,limits,resolved)){
        if(error)*error=ui::text("Invalid configuration connection");return false;
    }
    graph=std::move(resolved);return true;
}
bool resolve_export_parameters(application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::ProcessingAdmissionLimits& limits,QString* error) {
    application::editor_graph::NumericProcessingGraph resolved,executable;
    if(!application::editor_graph::resolve_numeric_parameter_bindings(graph,limits,resolved,executable)){
        if(error)*error=ui::text("Unsupported node settings");return false;
    }
    graph=std::move(resolved);return true;
}
bool export_clock_valid(const application::editor_graph::ConfiguredProcessingNode& node,const application::editor_graph::NumericProcessingGraph& graph,QString* error) {
    if(node.kind=="SignalGenerator" && node.clock_node<0)return true;
    if(node.kind!="SignalGenerator" && (node.kind!="Mixer" || std::get<application::editor_graph::MixerProcessingParameters>(node.parameters).consumption!=application::editor_graph::MixerConsumption::ClockedFifo))return true;
    const auto clock=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& n){return n.id==node.clock_node && (n.kind=="SampleClock" || (n.kind=="SignalGenerator" && n.clock_node<0));});
    if(clock!=graph.nodes.end())return true;
    if(error)*error=ui::text("Node %1 (%2): select a synchronization source in block settings").arg(node.id).arg(QString::fromStdString(node.kind));
    return false;
}
bool import_adapter_key_valid(const application::editor_graph::NumericProcessingGraph& graph,const QString& key) {
    bool valid=false;const auto id=key.toLongLong(&valid);
    return valid && id>=0 && QString::number(id)==key && std::any_of(graph.nodes.begin(),graph.nodes.end(),[id](const auto& node){return node.id==id;});
}
bool decode_import_adapters(const application::editor_graph::NumericProcessingGraph& graph,const QJsonObject& input,QJsonObject& out,QString* error) {
    for(auto it=input.begin();it!=input.end();++it){
        if(!import_adapter_key_valid(graph,it.key()) || !it.value().isObject()){
            if(error)*error=ui::text("Invalid network source settings");return false;
        }
        QJsonObject adapter;
        const auto result=desktop::decode_numeric_node_adapter(QJsonDocument(it.value().toObject()).toJson(QJsonDocument::Compact),adapter);
        if(!result){if(error)*error=result.error;return false;}
        out[it.key()]=adapter;
    }
    return true;
}
using ExportNodes=QHash<application::editor_graph::NodeId,const application::editor_graph::ConfiguredProcessingNode*>;
bool supported_view_connection(const ExportNodes& nodes,const application::editor_graph::Edge& edge) {
    const auto* target=nodes.value(edge.to);
    const auto* source=nodes.value(edge.from);
    if(!target || !source || !numeric_editor::draft_view(target->kind))return true;
    const auto output=std::find_if(source->outputs.begin(),source->outputs.end(),
        [&edge](const auto& port){return port.id==edge.output_port;});
    return output==source->outputs.end() ||
        numeric_editor::view_connection_accepts(target->kind,edge.input_port,output->contract.view());
}
bool validate_export_view_connections(const application::editor_graph::NumericProcessingGraph& graph,QString* error) {
    ExportNodes nodes;
    nodes.reserve(qsizetype(graph.nodes.size()));
    for(const auto& node:graph.nodes)nodes.insert(node.id,&node);
    for(const auto& edge:graph.edges)if(!supported_view_connection(nodes,edge)){
        if(error)*error=ui::text("Incompatible connection: check dtype, shape, layout, clock and coordinates");
        return false;
    }
    return true;
}
}
bool NumericEditorGraphModel::validate_export_nodes(const application::editor_graph::NumericProcessingGraph& graph,QString* error) const {
    if(!application::editor_graph::valid_execution_interval(graph.execution_interval)){if(error)*error=ui::text("Invalid execution interval");return false;}
    for(const auto& node:graph.nodes)if(!export_clock_valid(node,graph,error))return false;
    return validate_export_node_diagnostics(graph,error);
}
bool NumericEditorGraphModel::validate_export_node_diagnostics(const application::editor_graph::NumericProcessingGraph& graph,QString* error) const {
    for(const auto& node:graph.nodes){
        const auto diagnostic=node_error(node);
        if(!diagnostic.isEmpty()){if(error)*error=QString::fromStdString(node.kind)+": "+diagnostic;return false;}
    }
    return true;
}
bool NumericEditorGraphModel::resolve_export_graph(application::editor_graph::NumericProcessingGraph& graph,
    QString* error,bool refresh_capture) const {
    const auto limits=processing_limits();
    return resolve_export_configuration(graph,limits,error) && (!refresh_capture || resolve_native_sources(graph,error)) &&
        resolve_export_parameters(graph,limits,error) && resolve_export_configuration(graph,limits,error) &&
        validate_export_nodes(graph,error) && validate_export_view_connections(graph,error);
}
bool NumericEditorGraphModel::export_numeric_graph(application::editor_graph::NumericProcessingGraph& out,QString* error,bool resolve_native) const {
    auto* self=const_cast<NumericEditorGraphModel*>(this);
    for(auto id:allNodeIds())if(auto* node=self->delegateModel<AudioNodeModel>(id);!node || !node->numeric_node()){
        if(error)*error=ui::text("Unsupported numeric draft version");return false;
    }
    auto graph=numeric_graph();
    if(resolve_native && !resolve_export_graph(graph,error,true))return false;
    if(!application::editor_graph::valid_execution_interval(graph.execution_interval))return false;
    out=std::move(graph);return true;
}
bool NumericEditorGraphModel::export_numeric_view_graph(application::editor_graph::NumericProcessingGraph& out) const {
    application::editor_graph::NumericProcessingGraph graph;
    if(!export_numeric_graph(graph,nullptr,false) || !resolve_export_graph(graph,nullptr,false))return false;
    out=std::move(graph);return true;
}
bool NumericEditorGraphModel::prepare_numeric_import(const application::editor_graph::NumericProcessingGraph& requested,
    const QJsonObject& node_adapters,application::editor_graph::NumericProcessingGraph& out,QString* error,
    const DefaultCaptureFormats* formats) const {
    BARELIEF_PROFILE_FUNCTION();
    QJsonObject checked;
    if(!decode_import_adapters(requested,node_adapters,checked,error))return false;
    auto graph=requested;
    for(auto& node:graph.nodes)if(application::editor_graph::attach_numeric_parameter_ports(node,processing_limits())!=application::editor_numeric::Status::ok)return false;
    // The imported document owns adapter selection. Even an empty map means
    // OS default, never a prior document's node with the same numeric ID.
    if(!resolve_native_sources(graph,error,&checked,formats))return false;
    out=std::move(graph);return true;
}
namespace {
bool draft_failure(QString* error,const char* key){if(error)*error=ui::text(key);return false;}
QJsonObject draft_node_identity(const application::editor_graph::ConfiguredProcessingNode& node) {
    return {{"id",node.id},{"internal-data",QJsonObject{{"model-name",QString::fromStdString(node.kind)}}}};
}
bool draft_header_valid(const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::ProcessingAdmissionLimits& limits,QString* error){
    if(application::editor_graph::processing_versions_supported(graph.versions)!=application::editor_numeric::Status::ok)return draft_failure(error,"Unsupported numeric draft version");
    if(!application::editor_graph::valid_execution_interval(graph.execution_interval))return draft_failure(error,"Invalid execution interval");
    if(graph.nodes.size()>limits.max_nodes || graph.edges.size()>limits.max_edges)return draft_failure(error,"Draft exceeds editor limits");
    return true;
}
}
bool NumericEditorGraphModel::load_draft_node(const application::editor_graph::ConfiguredProcessingNode& node,const QJsonObject& adapters,QString* error){
    if(node.id<0 || std::uint64_t(node.id)>=std::numeric_limits<QtNodes::NodeId>::max() || nodeExists(QtNodes::NodeId(node.id)) || !numeric_editor::registered_model(*dataModelRegistry(),QString::fromStdString(node.kind)))return draft_failure(error,"Draft contains unsupported nodes");
    loadNode(draft_node_identity(node));auto* model=delegateModel<AudioNodeModel>(QtNodes::NodeId(node.id));
    if(!model)return draft_failure(error,"Draft contains unsupported nodes");
    model->set_numeric_node(node);
    if(!model->set_adapter(adapters.value(QString::number(node.id)).toObject()))return draft_failure(error,"Invalid network source settings");
    return true;
}
bool NumericEditorGraphModel::load_draft_edges(const application::editor_graph::NumericProcessingGraph& graph,QString* error){
    reveal_connected_dc(graph);
    for(const auto& edge:graph.edges){
        if(edge.conversion>3)return draft_failure(error,"Invalid connection policy");
        const auto id=connection_id(edge);
        if(edge.from<0 || edge.to<0 || !connectionPossible(id)){
            if(error)*error=ui::text("Draft connection has invalid endpoints: %1, output %2 → %3, input %4").arg(edge.from).arg(edge.output_port).arg(edge.to).arg(edge.input_port);
            return false;
        }
        DataFlowGraphModel::addConnection(id);
    }
    return true;
}
bool NumericEditorGraphModel::load_draft_bindings(const application::editor_graph::NumericProcessingGraph& graph,QString* error){
    for(const auto& binding:graph.configuration_bindings){
        if(application::editor_graph::presentation_configuration_binding(graph,binding))continue;
        const auto edge=configuration_connection(binding);
        if(!connectionPossible(edge))return draft_failure(error,"Draft contains a missing endpoint");
        DataFlowGraphModel::addConnection(edge);
    }
    return true;
}
void NumericEditorGraphModel::discard_draft_nodes() {
    BARELIEF_PROFILE_FUNCTION();
    const QScopedValueRollback<bool> discard(_discarding_draft,true);
    for(auto id:allNodeIds())deleteNode(id);
}
void NumericEditorGraphModel::install_draft_graph(const application::editor_graph::NumericProcessingGraph& graph,const QJsonObject& adapters){
    BARELIEF_PROFILE_FUNCTION();
    {
        QScopedValueRollback<bool> structural(_allow_connection_clock_adaptation,false);
        QScopedValueRollback<bool> transaction(_atomic_edit_in_progress,true);
        discard_draft_nodes();
        _graph_id=graph.graph_id;_versions=graph.versions;_execution_interval=graph.execution_interval;
        install_draft_nodes(graph,adapters);
        install_draft_edges(graph);
        retain_view_configuration(graph);
        refresh_bound_parameters();
    }
    if(!_atomic_edit_in_progress)emit atomic_edit_finished();
}
void NumericEditorGraphModel::install_draft_nodes(const application::editor_graph::NumericProcessingGraph& graph,const QJsonObject& adapters) {
    BARELIEF_PROFILE_FUNCTION();
    for(const auto& node:graph.nodes){
        loadNode(draft_node_identity(node));
        auto* model=delegateModel<AudioNodeModel>(QtNodes::NodeId(node.id));
        Q_ASSERT(model);
        model->set_numeric_node(node);
        model->set_adapter(adapters.value(QString::number(node.id)).toObject());
    }
}
void NumericEditorGraphModel::install_draft_edges(const application::editor_graph::NumericProcessingGraph& graph) {
    reveal_connected_dc(graph);_edge_policies.clear();
    // Candidate admission already checked availability, cycles and endpoint indices.
    for(const auto& edge:graph.edges){
        const auto id=connection_id(edge);_edge_policies[edge_key(id)]=edge.conversion;
        DataFlowGraphModel::addConnection(id);
    }
    for(const auto& binding:graph.configuration_bindings)
        if(!application::editor_graph::presentation_configuration_binding(graph,binding))
            DataFlowGraphModel::addConnection(configuration_connection(binding));
}
bool NumericEditorGraphModel::load_draft_candidate(const application::editor_graph::NumericProcessingGraph& graph,
                                                   const QJsonObject& node_adapters,QString* error) {
    BARELIEF_PROFILE_FUNCTION();
    const QSignalBlocker signal_blocker(this);
    if(!draft_header_valid(graph,processing_limits(),error))return false;
    for(const auto& node:graph.nodes)if(!load_draft_node(node,node_adapters,error))return false;
    return load_draft_edges(graph,error) && load_draft_bindings(graph,error);
}

bool NumericEditorGraphModel::set_numeric_graph(const application::editor_graph::NumericProcessingGraph& requested,
    QString* error,const QJsonObject& node_adapters,const DefaultCaptureFormats* formats){
    BARELIEF_PROFILE_FUNCTION();
    application::editor_graph::NumericProcessingGraph graph;
    if(!prepare_numeric_import(requested,node_adapters,graph,error,formats))return false;
    NumericEditorGraphModel candidate(dataModelRegistry());candidate.set_node_validator(_node_validator);candidate.set_admission_limits(_admission_limits);
    if(!candidate.load_draft_candidate(graph,node_adapters,error))return false;
    install_draft_graph(graph,node_adapters);return true;
}
