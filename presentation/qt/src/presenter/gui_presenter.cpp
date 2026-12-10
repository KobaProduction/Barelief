#include <application/editor_contracts.h>
#include <application/editor_session.h>
#include "core_app/gui_presenter.h"
#include "core_app/scheme_editor/numeric_editor_model.h"
#include "core_app/scheme_editor/numeric_node_operations.h"
#include <desktop/editor_project_access.h>
#include <QJsonDocument>
#include <QJsonArray>
#include <QPointer>
#include <barelief/ui_text.h>
#include <algorithm>
#include <utility>
#include "core/performance.h"
#include <core/telemetry.h>

namespace {
void append_unique_endpoints(std::vector<pipeline::EndpointIdentity>& destination,
    const std::vector<pipeline::EndpointIdentity>& source) {
    for(const auto& endpoint:source)
        if(std::find(destination.begin(),destination.end(),endpoint)==destination.end())destination.push_back(endpoint);
}
QString engine_diagnostic_text(const pipeline::EngineDiagnostic& value) {
    return numeric_editor::processing_diagnostic_text(pipeline::editor_diagnostic(value));
}
QString engine_reply_error(const pipeline::EngineReply& reply) {
    return reply.numeric_diagnostic?engine_diagnostic_text(*reply.numeric_diagnostic):reply.error;
}
QMap<int,QJsonObject> node_adapter_map(const QJsonArray& nodes) {
    QMap<int,QJsonObject> adapters;
    for(const auto& value:nodes) {
        const auto node=value.toObject();
        adapters.insert(node.value("id").toInt(),node.value("adapter").toObject());
    }
    return adapters;
}
void add_capture_adapters(QJsonObject& document,const QMap<std::int32_t,QString>& devices) {
    if(devices.isEmpty())return;
    auto nodes=document.value("nodes").toArray();
    for(qsizetype i=0;i<nodes.size();++i){
        auto node=nodes[i].toObject();
        const auto device=devices.constFind(node.value("id").toInt());
        if(device==devices.cend())continue;
        node["adapter"]=QJsonObject{{"device_identity",*device}};nodes[i]=node;
    }
    document["nodes"]=nodes;
}
QJsonObject project_presentation_graph(const std::optional<application::editor_graph::NumericProcessingGraph>& graph,
    const QMap<std::int32_t,QString>& devices) {
    BARELIEF_PROFILE_FUNCTION();
    QByteArray bytes;
    if(!graph || !desktop::encode_numeric_graph(*graph,bytes))return {};
    auto document=QJsonDocument::fromJson(bytes).object();
    add_capture_adapters(document,devices);
    return document;
}
}
GuiPresenter::GuiPresenter(GuiState& state,std::shared_ptr<pipeline::EngineProvider> provider,
    const QString& host,quint16 port,QObject* parent):QObject(parent),_remote(!host.isEmpty()),
    _state(state),_provider(std::move(provider)) {
    _device_id=_remote?host+":"+QString::number(port):_local_device_id;
    if(_remote)_remote_endpoint={{"address",host},{"port",port}};
    _client=_provider->create(host,port);bind_client();
    connect(&ui::Language::instance(),&ui::Language::changed,this,[this] {
        if(!_last_numeric_rejection)return;
        _apply_status=ui::text("Not applied: ")+engine_diagnostic_text(*_last_numeric_rejection);
        emit apply_status_changed(_apply_status);
    });
}
GuiPresenter::~GuiPresenter()=default;
void GuiPresenter::set_numeric_preview_cadence_hz(int hz) {
    _numeric_preview_cadence_hz=std::clamp(hz,1,240);
}
void GuiPresenter::bind_client() {
    _accepted_delivery.reset();
    _published_subscription.reset();
    ++_subscription_request;
    _published_component_statuses.clear();
    const auto selected=_device_id;
    const auto generation=++_binding_generation;
    bind_control_handlers(selected,generation);
    bind_numeric_handlers(selected,generation);
}
void GuiPresenter::bind_control_handlers(const QString& selected,quint64 generation) {
    _client->set_snapshot_handler([this,selected,generation](const auto& snapshot){if(selected==_device_id && generation==_binding_generation)accept_snapshot(snapshot);});
    _client->set_reply_handler([this,selected,generation](const auto& reply) {
        if(selected!=_device_id || generation!=_binding_generation)return;
        accept_graph_reply(reply);
    });
}
void GuiPresenter::accept_graph_reply(const pipeline::EngineReply& reply) {
    const auto error=engine_reply_error(reply);
    if(!_pending_graphs.contains(reply.request_id)) {
        if(!reply.accepted)emit command_rejected(reply.request_id,error);
        return;
    }
    auto pending=_pending_graphs.take(reply.request_id);
    set_apply_status(reply.accepted?ui::text("Applied"):ui::text("Not applied: ")+error);
    if(reply.accepted) {
        accept_applied_graph(reply);
        emit on_config_updated();
    } else record_graph_rejection(reply,pending.graph.definition);
    emit graph_apply_finished(pending.logical_id,reply.accepted,error);
    dispatch_queued_graph();
}
void GuiPresenter::record_graph_rejection(const pipeline::EngineReply& reply,const pipeline::SessionGraph& definition) {
    _last_numeric_rejection=reply.numeric_diagnostic;
    if(!_last_numeric_rejection || !_last_numeric_rejection->edge)return;
    if(const auto edge=definition.edge(*_last_numeric_rejection->edge))
        _rejected_connection=ConnectionDiagnostic{{edge->from,edge->to,edge->output_port,edge->input_port,edge->conversion},*_last_numeric_rejection};
}
void GuiPresenter::dispatch_queued_graph() {
    if(_queued_graph){auto next=std::move(*_queued_graph);_queued_graph.reset();dispatch_graph(std::move(next));}
}
void GuiPresenter::accept_applied_graph(const pipeline::EngineReply& reply) {
    if(reply.snapshot.processing)decode_applied_graph(reply.snapshot.processing);
}
void GuiPresenter::decode_applied_graph(const pipeline::SessionGraph& processing) {
    if(processing==_decoded_processing)return;
    BARELIEF_PROFILE_FUNCTION();
    _applied_numeric=pipeline::read_editor_graph(processing);
    _decoded_processing=processing;
}
QJsonObject GuiPresenter::active_graph_document() const {
    const auto snapshot=_client->snapshot();
    if(snapshot.processing==_decoded_processing)
        return project_presentation_graph(_applied_numeric,snapshot.capture_devices);
    return project_presentation_graph(pipeline::read_editor_graph(snapshot.processing),snapshot.capture_devices);
}
void GuiPresenter::bind_numeric_handlers(const QString& selected,quint64 generation) {
    bind_numeric_frame_handler(selected,generation);
    bind_numeric_history_handler(selected,generation);
    bind_numeric_snapshot_handler(selected,generation);
}
bool GuiPresenter::accepts_numeric_delivery(const QString& selected,quint64 generation,pipeline::DeliveryStamp delivery) {
    if(selected!=_device_id || generation!=_binding_generation)return false;
    const auto snapshot=_client->snapshot();
    if(delivery!=pipeline::DeliveryStamp{snapshot.graph_revision,snapshot.epoch})return false;
    if(!_accepted_delivery || _accepted_delivery->epoch!=snapshot.epoch)accept_snapshot(snapshot);
    return selected==_device_id && generation==_binding_generation && _accepted_delivery==delivery;
}
void GuiPresenter::bind_numeric_frame_handler(const QString& selected,quint64 generation) {
    _client->set_numeric_frame_handler([this,selected,generation](auto frame) {
        if(accepts_numeric_delivery(selected,generation,frame.delivery))
            emit numeric_frame_ready(frame);
    });
}
void GuiPresenter::bind_numeric_history_handler(const QString& selected,quint64 generation) {
    _client->set_numeric_history_handler([this,selected,generation](auto row) {
        if(accepts_numeric_delivery(selected,generation,row.compact.delivery))
            emit numeric_history_ready(row);
    });
}
void GuiPresenter::bind_numeric_snapshot_handler(const QString& selected,quint64 generation) {
    _client->set_numeric_history_snapshot_handler([this,selected,generation](auto frame,std::uint64_t ordinal,std::uint64_t filled_count) {
        if(accepts_numeric_delivery(selected,generation,frame.delivery))
            emit numeric_history_snapshot_ready(frame,ordinal,filled_count);
    });
}
void GuiPresenter::set_apply_status(QString status){_last_numeric_rejection.reset();_rejected_connection.reset();_apply_status=std::move(status);emit apply_status_changed(_apply_status);}
QString GuiPresenter::visible_saved_warning() const{return _file_protection_warning.isEmpty()?_saved_graph_warning:_file_protection_warning;}
void GuiPresenter::clear_file_protection_warning() {
    if(_file_protection_warning.isEmpty())return;
    _file_protection_warning.clear();_saved_graph_warning.clear();
    emit saved_graph_warning_changed({});
}
void GuiPresenter::initialize(){initialize(_state.file_configs.raw_document);}
void GuiPresenter::initialize(QJsonObject config,const QString& error) {
    if(!error.isEmpty()) {_file_protection_warning=error;_saved_graph_warning=error;
        emit saved_graph_warning_changed(error);set_apply_status(ui::text("Not applied: ")+error);return;}
    QString network_error;
    if(!_client->configure_network(config,&network_error)){_saved_graph_warning=network_error;emit saved_graph_warning_changed(network_error);}
    if(_remote)_client->connect_remote();
    set_apply_status(ui::text("Draft"));
    // The composition root starts an admitted project after all document and
    // adapter boundaries have loaded successfully. This snapshot is read-only.
    pipeline::EngineCommand command;command.kind=pipeline::EngineCommand::Snapshot;_client->submit(command);
}
void GuiPresenter::accept_snapshot(const pipeline::EngineSnapshot& snapshot) {
    core::perf::Scope profile(core::perf::Stage::PresenterSnapshot);
    const pipeline::DeliveryStamp delivery{snapshot.graph_revision,snapshot.epoch};
    const bool incarnation_changed=!_accepted_delivery || _accepted_delivery->epoch!=snapshot.epoch;
    const bool delivery_changed=_accepted_delivery!=delivery;
    _accepted_delivery=delivery;
    if(delivery_changed) {
        _published_subscription.reset();
        ++_subscription_request;
        schedule_subscription_update();
    }
    if(incarnation_changed)emit views_cleared();
    if(delivery_changed || snapshot.processing!=_active_processing || snapshot.capture_devices!=_active_capture_devices)
        publish_applied_graph(snapshot);
    // Status is control-plane state, not a notification for each data delivery.
    // Refresh diagnostics below independently; a new service incarnation must
    // still publish its initial state even when its values match the old one.
    publish_component_statuses(snapshot,incarnation_changed);
    emit processing_state_changed();
}
void GuiPresenter::publish_applied_graph(const pipeline::EngineSnapshot& snapshot) {
    _active_processing=snapshot.processing;
    decode_applied_graph(snapshot.processing);
    _active_capture_devices=snapshot.capture_devices;
    if(snapshot.processing) {
        const auto id=snapshot.processing.id();
        _graph_id=QString::fromUtf8(id.data(),qsizetype(id.size()));
    } else _graph_id="main";
    emit active_graph_changed();
}
void GuiPresenter::publish_component_statuses(const pipeline::EngineSnapshot& snapshot,bool incarnation_changed) {
    const auto previous=std::move(_published_component_statuses);
    _published_component_statuses=snapshot.statuses;
    for(auto it=snapshot.statuses.begin();it!=snapshot.statuses.end();++it) {
        const auto prior=previous.constFind(it.key());
        if(incarnation_changed || prior==previous.cend() || prior->state!=it->state || prior->error!=it->error)
            emit component_status_changed(it.key(),int(it->state),it->error);
    }
}
quint64 GuiPresenter::dispatch_graph(PendingGraph request) {
    pipeline::EngineCommand command;command.kind=pipeline::EngineCommand::ApplyGraph;
    command.processing=request.graph;command.expected_revision=_client->snapshot().graph_revision;
    const auto id=_client->submit(command);
    if(!id){const auto error=QStringLiteral("Desktop command queue exhausted");set_apply_status(ui::text("Not applied: ")+error);emit graph_apply_finished(request.logical_id,false,error);return 0;}
    _pending_graphs[id]=std::move(request);set_apply_status(ui::text("Applying"));return id;
}
quint64 GuiPresenter::submit_graph(PendingGraph request) {
    request.logical_id=++_logical_request;
    const auto logical=request.logical_id;
    if(!_pending_graphs.isEmpty()) {
        if(_queued_graph)emit graph_apply_finished(_queued_graph->logical_id,false,QStringLiteral("Superseded draft"));
        _queued_graph=std::move(request);
    } else dispatch_graph(std::move(request));
    return logical;
}
QJsonObject GuiPresenter::graph_document_with_adapters(QJsonObject document) const {
    if(!_graph_adapter_provider)return document;
    const auto metadata=_graph_adapter_provider();
    if(metadata.value("graph_id")!=document.value("graph_id"))return document;
    auto nodes=document.value("nodes").toArray();
    const auto adapters=node_adapter_map(metadata.value("nodes").toArray());
    for(qsizetype i=0;i<nodes.size();++i) {
        auto node=nodes[i].toObject();
        if(adapters.contains(node.value("id").toInt()))node["adapter"]=adapters.value(node.value("id").toInt());
        nodes[i]=node;
    }
    document["nodes"]=nodes;
    return document;
}
void GuiPresenter::report_graph_rejection(const QString& error) {
    const auto reason=error.isEmpty()?ui::text("Unsupported node settings"):error;
    set_apply_status(ui::text("Not applied: ")+reason);
    emit graph_apply_finished(++_logical_request,false,reason);
}
quint64 GuiPresenter::apply_pipeline_graph(const QJsonObject&) {
    application::editor_graph::NumericProcessingGraph graph;QString error;
    auto* model=dynamic_cast<NumericEditorGraphModel*>(_state.data_flow_graph.get());
    if(!model || !model->export_numeric_graph(graph,&error,false)){report_graph_rejection(error);return 0;}
    QJsonArray nodes;
    for(const auto& node:graph.nodes)nodes.append(QJsonObject{{"id",node.id},{"kind",QString::fromStdString(node.kind)}});
    PendingGraph pending;
    pending.graph.node_adapters=graph_document_with_adapters({{"graph_id",QString::fromStdString(graph.graph_id)},{"nodes",nodes}});
    pending.graph.definition=pipeline::make_graph_submission(graph).definition;
    return submit_graph(std::move(pending));
}
quint64 GuiPresenter::set_node_parameters(int,const QJsonObject&) {
    // Processing edits belong to registered typed fields in the graph editor.
    set_apply_status(ui::text("Draft"));return 0;
}
void GuiPresenter::set_spectrum_channel(int channel){_state.file_configs.core.spectrum_channel=channel;emit on_config_updated();}
void GuiPresenter::set_spectrum_merge(int){set_apply_status(ui::text("Draft"));}
void GuiPresenter::_sync_processing_config(){}
void GuiPresenter::apply_processing_settings(){apply_pipeline_graph({});}
void GuiPresenter::start_wled_audio_reactive_server(){set_apply_status(ui::text("Draft"));}
void GuiPresenter::stop_wled_audio_reactive_server(){}
void GuiPresenter::restart_wled_audio_reactive_server(){start_wled_audio_reactive_server();}
void GuiPresenter::set_visible_views(quint32 mask){_visible_views=mask;}
void GuiPresenter::schedule_subscription_update() {
    if(_subscription_queued)return;
    _subscription_queued=true;
    QMetaObject::invokeMethod(this,[this] {
        bool ready=true;
        emit workspace_subscription_requested(ready);
        _subscription_queued=false;
        if(ready)publish_subscription();
    },Qt::QueuedConnection);
}
void GuiPresenter::publish_subscription() {
    auto endpoints=_numeric_endpoints;
    append_unique_endpoints(endpoints,_editor_numeric_endpoints);
    for(const auto& [owner,observed]:_observer_numeric_endpoints)append_unique_endpoints(endpoints,observed);
    std::sort(endpoints.begin(),endpoints.end());
    if(_published_subscription==endpoints)return;
    _published_subscription=endpoints;
    request_subscription(std::move(endpoints));
}
void GuiPresenter::request_subscription(std::vector<pipeline::EndpointIdentity> endpoints) {
    const bool rebootstrap=_bootstrap_rebound_client && !endpoints.empty();
    const auto request=++_subscription_request;
    const QPointer presenter(this);
    _client->request_numeric_frame_subscription(std::move(endpoints),
        [presenter,request](QString error) {
            if(presenter)presenter->complete_subscription(request,std::move(error));
        });
    if(presenter && request==_subscription_request && rebootstrap && _published_subscription) {
        _bootstrap_rebound_client=false;
        _client->request_numeric_snapshots();
    }
}
void GuiPresenter::complete_subscription(quint64 request,QString error) {
    if(request!=_subscription_request)return;
    if(!error.isEmpty())_published_subscription.reset();
    _saved_graph_warning=error;
    emit saved_graph_warning_changed(error);
}

void GuiPresenter::set_observer_numeric_endpoints(QObject* owner,std::vector<pipeline::EndpointIdentity> endpoints) {
    if(!owner)return;
    auto [found,inserted]=_observer_numeric_endpoints.try_emplace(owner);
    found->second=std::move(endpoints);
    if(inserted)connect(owner,&QObject::destroyed,this,[this,owner]{_observer_numeric_endpoints.erase(owner);schedule_subscription_update();});
    schedule_subscription_update();
}
void GuiPresenter::set_editor_numeric_endpoints(std::vector<pipeline::EndpointIdentity> endpoints) {
    _editor_numeric_endpoints=std::move(endpoints);schedule_subscription_update();
}
void GuiPresenter::set_numeric_endpoints(std::vector<pipeline::EndpointIdentity> endpoints) {
    _numeric_endpoints=std::move(endpoints);schedule_subscription_update();
}
void GuiPresenter::save_device_document() {
    auto devices=_state.file_configs.raw_document.value("devices").toObject();
    auto device=devices.value(_device_id).toObject();
    device["scene_graph"]=_state.file_configs.scene_graph;
    device["presets"]=_state.file_configs.ui.pipeline_presets;
    device["editor_view"]=_state.file_configs.ui.editor_view;
    devices[_device_id]=device;
    _state.file_configs.raw_document["devices"]=devices;
}
void GuiPresenter::select_device(const QString& uuid,const QString& host,quint16 port) {
    if(uuid.isEmpty() || uuid==_device_id)return;
    save_device_document();
    release_selected_client();
    switch_selected_client(uuid,host,port);
    bind_client();_active_processing={};_decoded_processing={};_applied_numeric.reset();_active_capture_devices.clear();_graph_id="main";emit views_cleared();
    restore_selected_device_document();
    if(_remote)_client->connect_remote();accept_snapshot(_client->snapshot());
}
void GuiPresenter::release_selected_client() {
    const auto pending_graphs=_pending_graphs;
    for(const auto& pending:pending_graphs)emit graph_apply_finished(pending.logical_id,false,QStringLiteral("Selected device changed"));
    _pending_graphs.clear();_queued_graph.reset();_numeric_endpoints.clear();_editor_numeric_endpoints.clear();
    _client->set_numeric_frame_handler({});_client->set_numeric_history_handler({});_client->set_numeric_history_snapshot_handler({});
    _client->set_snapshot_handler({});_client->set_reply_handler({});
    _client->request_numeric_frame_subscription({});
}
void GuiPresenter::switch_selected_client(const QString& uuid,const QString& host,quint16 port) {
    _inactive_clients[_device_id]=std::move(_client);
    _device_id=uuid;_remote=uuid!=_local_device_id;
    _remote_endpoint=_remote?QJsonObject{{"address",host},{"port",port}}:QJsonObject{};
    auto found=_inactive_clients.find(uuid);
    _bootstrap_rebound_client=found!=_inactive_clients.end();
    if(found!=_inactive_clients.end()){_client=std::move(found->second);_inactive_clients.erase(found);}
    else _client=_provider->create(_remote?host:QString{},port);
}
void GuiPresenter::restore_selected_device_document() {
    const auto saved=_state.file_configs.raw_document.value("devices").toObject().value(_device_id).toObject();
    _state.file_configs.ui.pipeline_presets=saved.value("presets").toArray();
    if(!saved.isEmpty())emit selected_device_changed(saved["scene_graph"].toObject(),saved["editor_view"].toObject());
}
