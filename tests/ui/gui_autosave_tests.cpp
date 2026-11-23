#include <desktop/editor_project_access.h>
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
#include <QFileInfo>
#include <QLabel>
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
static bool seed(const QString& path) {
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
    if(!desktop::stage_numeric_draft(document,graph,document) || !desktop::stage_numeric_presentation(document,display,document))return false;
    const auto content=document.source_bytes();
    QByteArray annotated(content.data(),qsizetype(content.size()));
    annotated.replace("\"output\":\"sample_clock\"","\"output\":\"sample_clock\",\"future_axis\":\"clock annotation\"");
    annotated.replace("\"output\":\"frequency_grid\"","\"output\":\"frequency_grid\",\"future_axis\":\"grid annotation\"");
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
static QByteArray persisted_workspace_geometry(const QString& path) {
    return saved_settings(read(path)).value("ui").toObject().value("workspace").toObject()
        .value("geometry").toString().toLatin1();
}
static bool save_resized_workspace(MainWindow& window,const QString& path) {
    bool requested=false;
    QObject connection_lifetime;
    QObject::connect(&window,&MainWindow::settings_change_requested,&connection_lifetime,
        [&requested](const ui::SettingsChangeRequest& request){
            if(request.scope==ui::SettingsChangeScope::SessionWorkspace)requested=true;
        });
    const auto prior=persisted_workspace_geometry(path);
    window.resize(window.width()+16,window.height());
    return wait_until([&]{
        const auto persisted=persisted_workspace_geometry(path);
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
static bool disabled_save_and_close(CoreApplication& app,MainWindow* window,const QString& path) {
    app._ctx.file_configs.ui.autosave_enabled=false;
    const auto disabled=read(path);if(!edit(app,window,456))return false;
    for(int i=0;i<30;++i){QCoreApplication::processEvents();QThread::msleep(2);}
    if(!require(read(path)==disabled,"disabled autosave wrote the project"))return false;
    app.save_configuration_as(path);
    if(!require(position(path,456),"manual Save failed with autosave disabled"))return false;
    desktop::NumericProjectDocument document;QJsonObject settings;
    if(!require(desktop::read_numeric_project(read(path),document) &&
        desktop::read_numeric_application_settings(document,settings) &&
        settings.value("ui").toObject().value("camera").toObject()==app._ctx.file_configs.ui.camera,
        "manual Save did not persist the remembered camera"))return false;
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
int main(int argc,char** argv) {
    const bool conflict=argc==2 && QByteArray(argv[1])=="--conflict";
    if(!test_fixture::isolated_gui_platform())return 1;
    QTemporaryDir directory;const auto path=directory.filePath("project.json");
    if(!require(seed(path),"seed failed"))return 1;
    {
        QByteArray executable="gui_autosave_tests",option="--config",file=path.toUtf8();
        char* arguments[]{executable.data(),option.data(),file.data(),nullptr};int count=3;
        CoreApplication app(count,arguments,test_fixture::synthetic_capture_factory());
        if(!(conflict?external_change(app,path):exercise(app,path)))return 1;
    }
    if(!conflict && !require(position(path,789),"closing lost the final edit"))return 1;
    std::puts("background autosave: concurrent edits, disable, manual save, close flush and opaque source PASS");return 0;
}
