#include <desktop/editor_project_access.h>
#include <application/editor_session.h>
#include "isolated_gui_platform.h"
#include "../support/synthetic_capture.h"
#include <core_app/core_application.h>
#include <core_app/config_manager.h>
#include <core_app/main_window.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/numeric_node_operations.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <barelief/spectrograms/spectrogram_graph.h>
#include <FloatingDockContainer.h>
#include <QAction>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QDebug>
#include <config/config_document.h>
#include <QFile>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QThread>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopedValueRollback>
#include <algorithm>
#include <cstdio>

static bool require(bool okay,const char* message) {
    if(!okay)std::fprintf(stderr,"FAIL: %s\n",message);
    return okay;
}
static QByteArray read(const QString& path) {
    QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};
}
static bool wait_until(const auto& predicate) {
    QElapsedTimer timer;timer.start();
    while(timer.elapsed()<10000) {
        QCoreApplication::processEvents();if(predicate())return true;QThread::msleep(2);
    }
    return false;
}
static bool seed(const QString& path,bool explicit_position) {
    desktop::NumericProjectDocument document;
    const auto source=QByteArray("{\"schema_version\":4,\"opaque\":{\"exact\":1e9999,\"payload\":\"")+QByteArray(800000,'a')+"\"}}";
    if(!desktop::read_numeric_project(source,document))return false;
    application::editor_graph::NumericProcessingGraph graph;graph.graph_id="main";
    auto node=numeric_editor::default_node("Converter");node.id=7;graph.nodes.push_back(node);
    auto view=numeric_editor::default_node("FFTView");view.id=8;graph.nodes.push_back(view);
    using Role=application::editor_graph::ConfigurationRole;
    graph.configuration_bindings={{7,8,Role::SampleClock,Role::SampleClock},{7,8,Role::FrequencyGrid,Role::FrequencyGrid}};
    desktop::NumericDraftPresentation display;
    display.application_settings={{"ui",QJsonObject{{"pipeline_auto_apply",false},{"show_spectrogram",false}}}};
    if(explicit_position){
        display.positions["7"]=QJsonObject{{"x",77},{"y",88}};
        display.editor_view={{"version",1},{"scale",0.75},{"center_x",77},{"center_y",88},{"node_width",180}};
    }
    if(!desktop::stage_numeric_draft(document,graph,document) || !desktop::stage_numeric_presentation(document,display,document))return false;
    const auto content=document.source_bytes();
    QByteArray annotated(content.data(),qsizetype(content.size()));
    annotated.replace("\"output\":\"sample_clock\"","\"output\":\"sample_clock\",\"future_axis\":\"clock annotation\"");
    annotated.replace("\"output\":\"frequency_grid\"","\"output\":\"frequency_grid\",\"future_axis\":\"grid annotation\"");
    if(explicit_position)
        annotated.replace("\"position\":{\"x\":77,\"y\":88}","\"position\":{\"x\":77,\"y\":88,\"future_coordinate\":1e9999}");
    return desktop::read_numeric_project(annotated,document) && desktop::save_numeric_project(document,path);
}
static QJsonArray saved_view_links(const QString& path) {
    const auto source=read(path);
    const auto graph=source.indexOf("\"scene_graph\"");
    if(graph<0)return {};
    const auto bindings=source.indexOf("\"configuration_bindings\"",graph);
    if(bindings<0)return {};
    const auto begin=source.indexOf('[',bindings),end=source.indexOf(']',begin);
    if(begin<0 || end<0)return {};
    return QJsonDocument::fromJson(source.sliced(begin,end-begin+1)).array();
}
static bool contains_view_link(const QJsonValue& entry,const char* role,const char* extension) {
    const auto value=entry.toObject();
    return value.value("from").toInt()==7 && value.value("to").toInt()==8 &&
        value.value("input").toString()==role && value.value("output").toString()==role &&
        value.value("future_axis").toString()==extension;
}
static bool saved(MainWindow* window);
static bool reordered_view_links(CoreApplication& app,MainWindow* window,const QString& path) {
    auto* editor=window->findChild<SchemeEditorWidget*>();
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    if(!editor || !model)return false;
    auto draft=model->numeric_graph();
    if(!require(draft.configuration_bindings.size()==2,"view associations loaded into the editor"))return false;
    std::reverse(draft.configuration_bindings.begin(),draft.configuration_bindings.end());
    QString error;
    if(!require(editor->load_numeric_draft(draft,&error),"reordered view associations could not be loaded"))return false;
    emit editor->numeric_draft_changed();
    return require(wait_until([&] {
        if(!saved(window))return false;
        const auto links=saved_view_links(path);
        return links.size()==2 && contains_view_link(links[0],"frequency_grid","grid annotation") &&
            contains_view_link(links[1],"sample_clock","clock annotation");
    }),"full autosave must keep unknown fields attached to their original view roles after reordering");
}
class PresetBindingRoundtrip {
    QTemporaryDir directory;
    QString path=directory.filePath("canonical-preset.json");
    ConfigManager manager{path};
    desktop::NumericProjectDocument document;
    application::editor_graph::NumericProcessingGraph graph;
    FileSaveApplicationConfig settings;
    QByteArray canonical;
    QJsonObject visual;
    bool initialize(NumericEditorGraphModel& editor) {
        NumericEditorGraphModel fixture(editor.dataModelRegistry());
        const auto id=fixture.addNode("FFTView");
        graph=fixture.numeric_graph();
        using namespace application::editor_graph;
        graph.configuration_bindings={{91,NodeId(id)},{91,NodeId(id),ConfigurationRole::FrequencyGrid,ConfigurationRole::FrequencyGrid}};
        if(!desktop::encode_numeric_graph(graph,canonical) || !fixture.set_numeric_graph(graph))return false;
        visual=fixture.save();
        return directory.isValid();
    }
    bool seed_preset(bool use_visual) {
        if(use_visual)path=directory.filePath("visual-preset.json");
        manager.setConfigPath(path);
        auto encoded=use_visual?QJsonDocument(visual).toJson(QJsonDocument::Compact):canonical;
        encoded.replace("\"output\":\"sample_clock\"","\"output\":\"sample_clock\",\"clock_extension\":18446744073709551616");
        encoded.replace("\"output\":\"frequency_grid\"","\"output\":\"frequency_grid\",\"grid_extension\":9007199254740993");
        const auto source="{\"schema_version\":4,\"scene_graph\":"+canonical+
            ",\"ui\":{\"pipeline_presets\":[{\"version\":1,\"id\":\"axis\",\"name\":\"Axis\",\"graph\":"+encoded+"}]}}";
        return desktop::read_numeric_project(source,document) && desktop::save_numeric_project(document,path);
    }
    bool load_preset(CoreApplication& app,SchemeEditorWidget& editor,NumericEditorGraphModel& model) {
        if(!manager.loadNumeric(document,graph) || !manager.readNumericSettings(document,settings))return false;
        auto& presets=app._ctx.file_configs.ui.pipeline_presets;
        const QScopedValueRollback replace(presets,settings.ui.pipeline_presets);
        return editor.load_preset("axis") && model.numeric_graph().configuration_bindings==graph.configuration_bindings;
    }
    bool reorder_and_save() {
        auto& presets=settings.ui.pipeline_presets;
        auto preset=presets[0].toObject();
        auto projected=preset.value("graph").toObject();
        const auto links=projected.value("configuration_bindings").toArray();
        if(links.size()!=2)return false;
        projected["configuration_bindings"]=QJsonArray{links[1],links[0]};
        preset["graph"]=projected;
        presets[0]=preset;
        if(!manager.saveNumericPreferences(document,settings))return false;
        const auto raw=read(path);
        const auto grid=raw.indexOf("\"output\":\"frequency_grid\",\"grid_extension\":9007199254740993");
        const auto clock=raw.indexOf("\"output\":\"sample_clock\",\"clock_extension\":18446744073709551616");
        return grid>=0 && clock>grid;
    }
public:
    bool run(CoreApplication& app,SchemeEditorWidget& editor,NumericEditorGraphModel& model) {
        if(!initialize(model))return false;
        for(const auto use_visual:{false,true}) {
            if(!seed_preset(use_visual) || !load_preset(app,editor,model) || !reorder_and_save())return false;
            if(!wait_until([&]{return !app.presenter().graph_request_pending();}))return false;
        }
        return true;
    }
};
static bool exact_preset_link_roundtrip(CoreApplication& app,MainWindow* window) {
    auto* editor=window->findChild<SchemeEditorWidget*>();
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    if(!editor || !model)return false;
    const QScopedValueRollback autosave(app._ctx.file_configs.ui.autosave_enabled,false);
    const auto original=model->numeric_graph();
    PresetBindingRoundtrip scenario;
    const auto passed=scenario.run(app,*editor,*model);
    return require(passed && editor->load_numeric_draft(original),"both preset formats must retain full identities and exact opaque values through load and save");
}
static MainWindow* main_window() {
    for(const auto widgets=QApplication::topLevelWidgets();auto* widget:widgets)if(auto* window=qobject_cast<MainWindow*>(widget))return window;
    return nullptr;
}
static bool saved(MainWindow* window) {
    auto* status=window->findChild<QLabel*>("configurationSaveStatus");
    return status && status->property("saveState").toInt()==int(MainWindow::ConfigurationSaveState::Saved);
}
static bool edit(CoreApplication& app,MainWindow* window,double x) {
    auto* editor=window->findChild<SchemeEditorWidget*>();
    auto* graph=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    if(!editor || !graph)return false;
    graph->setNodeData(7,QtNodes::NodeRole::Position,QPointF(x,88));
    app._ctx.editor_draft_modified=true;emit editor->numeric_draft_changed();return true;
}
static bool position(const QString& path,double x) {
    desktop::NumericProjectDocument document;application::editor_graph::NumericProcessingGraph graph;
    desktop::NumericDraftPresentation presentation;
    return desktop::load_numeric_project(path,document,graph) && desktop::read_numeric_presentation(document,presentation)
        && presentation.positions.value("7").toObject().value("x").toDouble()==x;
}
static bool parameter_event(CoreApplication& app,MainWindow* window,const QString& path) {
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    auto* node=model?model->delegateModel<AudioNodeModel>(7):nullptr;if(!node || !node->numeric_node())return false;
    auto settings=*node->numeric_node();settings.enabled=false;node->set_numeric_node(settings);
    if(!wait_until([&]{return saved(window);}))return require(false,"node settings event was not saved");
    desktop::NumericProjectDocument document;application::editor_graph::NumericProcessingGraph graph;
    return require(desktop::load_numeric_project(path,document,graph) && !graph.nodes.front().enabled,"node settings snapshot was lost");
}
static void pump_events(int milliseconds) {
    QElapsedTimer idle;idle.start();
    while(idle.elapsed()<milliseconds){QCoreApplication::processEvents();QThread::msleep(2);}
}
static QJsonObject saved_settings(const QByteArray& source) {
    desktop::NumericProjectDocument document;QJsonObject settings;
    if(desktop::read_numeric_project(source,document))desktop::read_numeric_application_settings(document,settings);
    return settings;
}
static QByteArray persisted_workspace_field(const QString& path,const QString& key) {
    return saved_settings(read(path)).value("ui").toObject().value("workspace").toObject()
        .value(key).toString().toLatin1();
}
static bool save_resized_workspace(MainWindow& window,const QString& path) {
    bool requested=false;
    QObject connection_lifetime;
    QObject::connect(&window,&MainWindow::settings_change_requested,&connection_lifetime,
        [&requested](const ui::SettingsChangeRequest& request){
            if(request.scope==ui::SettingsChangeScope::SessionWorkspace)requested=true;
        });
    const auto prior=persisted_workspace_field(path,"geometry");
    window.resize(window.width()+16,window.height());
    return wait_until([&]{
        const auto persisted=persisted_workspace_field(path,"geometry");
        return requested && saved(&window) && persisted!=prior && persisted==window.saveGeometry().toBase64();
    });
}
static bool navigation_does_not_save(CoreApplication& app,MainWindow* window,const QString& path) {
    auto* surface=window->findChild<SpectrogramGraph*>();if(!surface)return false;
    // Earlier saves may already have written the workspace schema version.
    // Await this resize's actual save before taking the camera-only baseline.
    if(!require(save_resized_workspace(*window,path),"dock layout change was not persisted"))return false;
    const auto before=read(path);const auto baselineModified=QFileInfo(path).lastModified();
    const QJsonObject camera{{"rotation_x",17},{"rotation_y",29},{"zoom",1.25}};
    bool requested=false;
    QObject diagnostics;
    QObject::connect(window,&MainWindow::settings_change_requested,&diagnostics,[&requested](const ui::SettingsChangeRequest& request){
        requested=true;
        qWarning()<<"NAVIGATION_SAVE_REQUEST scope="<<int(request.scope)<<" force="<<request.force_save;
    });
    emit surface->camera_changed(camera);
    pump_events(2200);
    if(read(path)!=before)qWarning().noquote()<<"NAVIGATION_SAVE_DELTA"<<QJsonDocument(configuration::changed_fields(
        saved_settings(before),saved_settings(read(path)))).toJson(QJsonDocument::Compact);
    return require(!requested && saved(window) && read(path)==before && QFileInfo(path).lastModified()==baselineModified,
        "camera navigation/idle rewrote the project or marked it dirty") &&
        require(app._ctx.file_configs.ui.camera==camera,"navigation state was not retained in memory");
}
static bool floating_window_move_is_saved(MainWindow& window,const QString& path) {
    auto* dock=window.workspaceDock("dataFlowDock");
    auto* placement=dock?dock->findChild<QAction*>("graphPlacement"):nullptr;
    if(!require(placement && placement->menu(),"Data Flow placement menu missing"))return false;
    const auto actions=placement->menu()->actions();
    if(!require(!actions.isEmpty(),"Data Flow detach action missing"))return false;

    bool requested=false;
    QObject connection_lifetime;
    QObject::connect(&window,&MainWindow::settings_change_requested,&connection_lifetime,
        [&requested](const ui::SettingsChangeRequest& request){
            if(request.scope==ui::SettingsChangeScope::SessionWorkspace)requested=true;
        });

    const auto before=persisted_workspace_field(path,"ads_state");
    actions[0]->trigger();
    if(!require(wait_until([&]{
        if(!requested || !saved(&window))return false;
        const auto persisted=persisted_workspace_field(path,"ads_state");
        return persisted!=before && persisted==window.saveState(1).toBase64();
    }),"detached workspace did not finish its initial autosave"))return false;
    requested=false;

    auto* host=dock->floatingDockContainer();
    if(!require(host && host->isVisible(),"Data Flow did not have a visible floating host"))return false;
    const auto original=window.saveState(1).toBase64();
    const auto child_geometry=dock->geometry();
    const auto target=host->pos()+QPoint(36,24);
    host->move(target);
    if(!require(host->pos()==target && dock->geometry()==child_geometry &&
                window.saveState(1).toBase64()!=original,
                "move must change floating ADS state without moving or resizing the dock child"))return false;
    return require(wait_until([&]{
        if(!requested || !saved(&window) || dock->geometry()!=child_geometry)return false;
        const auto persisted=persisted_workspace_field(path,"ads_state");
        return persisted!=original && persisted==window.saveState(1).toBase64();
    }),"moving the floating host did not request and persist SessionWorkspace");
}
static constexpr application::editor_graph::NodeId pending_apply_node=700;
static bool has_pending_apply_node(const std::optional<application::editor_graph::NumericProcessingGraph>& graph) {
    return graph && std::any_of(graph->nodes.cbegin(),graph->nodes.cend(),[](const auto& node){return node.id==pending_apply_node;});
}
static bool apply_without_gui_delivery(CoreApplication& app,application::editor_graph::NumericProcessingGraph& graph) {
    auto& client=app.presenter().client();
    const auto before=client.snapshot();
    const auto prior=pipeline::read_editor_graph(before.processing);
    if(!require(prior && !has_pending_apply_node(prior),"fixture requires an existing graph and an unused marker node ID"))return false;
    graph=*prior;
    auto number=numeric_editor::default_node("Number");
    number.id=pending_apply_node;graph.nodes.push_back(std::move(number));
    pipeline::EngineCommand command;
    command.kind=pipeline::EngineCommand::ApplyGraph;
    command.processing=pipeline::make_graph_submission(graph);
    command.expected_revision=before.graph_revision;
    if(!require(client.submit(command)!=0,"queue the graph change on the engine thread"))return false;
    QElapsedTimer timer;timer.start();
    while(timer.elapsed()<5000 && client.snapshot().graph_revision==command.expected_revision)QThread::msleep(2);
    const auto after=client.snapshot();
    const auto engine=pipeline::read_editor_graph(after.processing);
    const auto gui=app.presenter().applied_numeric_graph();
    if(!require(after.graph_revision>before.graph_revision && engine && engine->graph_id==prior->graph_id &&
        has_pending_apply_node(engine) && !has_pending_apply_node(gui),
        "engine Apply was not observable ahead of its queued presenter notification"))return false;
    graph=*engine;
    return true;
}
static bool persisted_applied_graph(const desktop::NumericProjectDocument& document,
    const application::editor_graph::NumericProcessingGraph& graph) {
    std::optional<application::editor_graph::NumericProcessingGraph> applied;
    return require(desktop::read_numeric_applied(document,applied) && applied &&
        application::editor_graph::same_numeric_processing_graph(*applied,graph),
        "manual Save substituted the stale presenter projection for the current engine graph");
}
static bool disabled_save_and_close(CoreApplication& app,MainWindow* window,const QString& path) {
    app._ctx.file_configs.ui.autosave_enabled=false;
    const auto disabled=read(path);if(!edit(app,window,456))return false;
    for(int i=0;i<30;++i){QCoreApplication::processEvents();QThread::msleep(2);}
    if(!require(read(path)==disabled,"disabled autosave wrote the project"))return false;
    application::editor_graph::NumericProcessingGraph applied;
    if(!apply_without_gui_delivery(app,applied))return false;
    app.save_configuration_as(path);
    if(!require(position(path,456),"manual Save failed with autosave disabled"))return false;
    desktop::NumericProjectDocument document;QJsonObject settings;
    if(!require(desktop::read_numeric_project(read(path),document) &&
        desktop::read_numeric_application_settings(document,settings) &&
        settings.value("ui").toObject().value("camera").toObject()==app._ctx.file_configs.ui.camera,
        "manual Save did not persist the remembered camera"))return false;
    if(!persisted_applied_graph(document,applied))return false;
    app._ctx.file_configs.ui.autosave_enabled=true;
    if(!edit(app,window,789))return false;
    QCoreApplication::processEvents();window->close();return true;
}
static bool exercise(CoreApplication& app,const QString& path) {
    auto* window=main_window();if(!require(window,"window unavailable"))return false;
    window->setAttribute(Qt::WA_ShowWithoutActivating);
    window->setWindowFlag(Qt::WindowDoesNotAcceptFocus);window->show();
    if(!require(app._ctx.file_configs.ui.autosave_enabled,"autosave default disabled"))return false;
    if(!require(wait_until([&]{return !app.presenter().graph_request_pending();}),"startup did not settle"))return false;
    const auto before=read(path);
    if(!require(edit(app,window,99),"first edit failed"))return false;
    if(!require(read(path)==before,"autosave wrote synchronously inside the edit callback"))return false;
    QCoreApplication::processEvents();
    // Capture another edit while the first immutable snapshot is in flight.
    if(!require(edit(app,window,123),"concurrent edit failed"))return false;
    if(!wait_until([&]{return saved(window);})) {
        auto* status=window->findChild<QLabel*>("configurationSaveStatus");
        std::fprintf(stderr,"save status: %s / %s\n",qPrintable(status?status->text():QString{}),qPrintable(status?status->toolTip():QString{}));
        return require(false,"background saves did not complete");
    }
    if(!require(position(path,123),"newer edit was dropped by completion of the older snapshot"))return false;
    if(!require(read(path).contains("1e9999"),"opaque source lexeme changed"))return false;
    if(!parameter_event(app,window,path))return false;
    if(!reordered_view_links(app,window,path))return false;
    if(!navigation_does_not_save(app,window,path))return false;
    if(!exact_preset_link_roundtrip(app,window))return false;
    if(!floating_window_move_is_saved(*window,path))return false;
    return disabled_save_and_close(app,window,path);
}
static bool external_change(CoreApplication& app,const QString& path) {
    auto* window=main_window();if(!window || !edit(app,window,999))return false;
    QFile file(path);if(!file.open(QIODevice::Append) || file.write("\n")!=1)return false;file.close();
    const auto changed=read(path);
    const bool refused=wait_until([&]{auto* status=window->findChild<QLabel*>("configurationSaveStatus");
        return status && status->property("saveState").toInt()==int(MainWindow::ConfigurationSaveState::Error);});
    app._ctx.file_configs.ui.autosave_enabled=false;
    return require(refused && read(path)==changed,"background save overwrote an externally changed project");
}
static constexpr int preset_extra_nodes=136;
static QJsonObject pending_typed_preset(const NumericEditorGraphModel& model) {
    auto draft=model.numeric_graph();
    for(int index=0;index<preset_extra_nodes;++index){
        auto node=numeric_editor::default_node("Number");
        node.id=1000+index;
        draft.nodes.push_back(std::move(node));
    }
    QByteArray encoded;
    if(!desktop::encode_numeric_graph(draft,encoded))return {};
    return {{"id","pending-layout"},{"version",1},{"name","Pending layout"},{"graph",QJsonDocument::fromJson(encoded).object()}};
}
static bool pending_positions(const QJsonObject& snapshot) {
    const auto nodes=snapshot.value("nodes").toArray();
    return snapshot.value("layout_pending").toBool() && !nodes.isEmpty() &&
        std::none_of(nodes.cbegin(),nodes.cend(),[](const auto& value){return value.toObject().contains("position");});
}
static bool close_pending_layout(CoreApplication& app,const QString& path) {
    auto* window=main_window();
    auto* editor=window?window->data_flow_editor():nullptr;
    auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    if(!editor || !model)return false;
    window->setAttribute(Qt::WA_ShowWithoutActivating);
    window->setWindowFlag(Qt::WindowDoesNotAcceptFocus);window->show();
    if(!require(wait_until([&]{return saved(window) && !app.presenter().graph_request_pending();}),"initial project is not clean"))return false;
    if(!require(position(path,77) && read(path).contains("\"future_coordinate\":1e9999"),"seed position or opaque sibling missing"))return false;
    app._ctx.file_configs.ui.pipeline_presets.append(pending_typed_preset(*model));
    if(!require(editor->load_preset("pending-layout"),"large positionless preset was not admitted"))return false;
    if(!require(pending_positions(editor->document()),"device snapshot contains premature positions"))return false;
    if(!require(editor->initial_camera_pending(),"camera-less preset did not request an initial fit"))return false;
    return require(window->close(),"test window rejected close while canvas was pending");
}
static bool saved_pending_layout(const QString& path) {
    desktop::NumericProjectDocument document;
    application::editor_graph::NumericProcessingGraph graph;
    desktop::NumericDraftPresentation presentation;
    return require(desktop::load_numeric_project(path,document,graph) && graph.nodes.size()==2+preset_extra_nodes,
        "closing before canvas readiness lost the newly loaded graph") &&
        require(desktop::read_numeric_presentation(document,presentation) && presentation.positions.isEmpty(),
        "closing before layout persisted placeholder or stale coordinates") &&
        require(presentation.editor_view==QJsonObject{{"node_width",180}},"previous camera displaced the pending fit") &&
        require(read(path).contains("\"future_coordinate\":1e9999"),"clearing coordinates changed an opaque sibling");
}
int main(int argc,char** argv) {
    const bool conflict=argc==2 && QByteArray(argv[1])=="--conflict";
    const bool pending=argc==2 && QByteArray(argv[1])=="--pending-preset";
    if(!test_fixture::isolated_gui_platform())return 1;
    QTemporaryDir directory;const auto path=directory.filePath("project.json");
    if(!require(seed(path,pending),"seed failed"))return 1;
    {
        QByteArray executable="gui_autosave_tests",option="--config",file=path.toUtf8();
        char* arguments[]{executable.data(),option.data(),file.data(),nullptr};int count=3;
        CoreApplication app(count,arguments,test_fixture::synthetic_capture_factory());
        if(pending ? !close_pending_layout(app,path) : !(conflict?external_change(app,path):exercise(app,path)))return 1;
    }
    if(pending)return saved_pending_layout(path)?0:1;
    if(!conflict && !require(position(path,789),"closing lost the final edit"))return 1;
    std::puts("background autosave: concurrent edits, disable, manual save, close flush and opaque source PASS");return 0;
}
