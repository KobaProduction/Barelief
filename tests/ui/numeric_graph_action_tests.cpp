#include <pipeline/graph_value_access.h>
#include <desktop/editor_project_access.h>
#include "isolated_gui_platform.h"
#include "../support/synthetic_capture.h"
#include "editor_ui_test_fixture.h"
#include <core_app/core_application.h>
#include <core_app/graph_panel.h>
#include <core_app/main_window.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <core_app/numeric_default_graph.h>
#include <core_app/workspace/workspace_window.h>
#include <desktop/numeric_project_document.h>
#include <barelief/numeric_metrics_view.h>
#include <barelief/ui_text.h>
#include <QtNodes/DataFlowGraphicsScene>
#include <QtNodes/internal/NodeGraphicsObject.hpp>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QMenu>
#include <QAction>
#include <QtTest/QSignalSpy>
#include <algorithm>
#include <cstdio>
#include <stdexcept>
static void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
using editor_ui_test_fixture::wait_until;
static QList<WorkspaceDock*> docks(int node){QList<WorkspaceDock*> result;const auto widgets=QApplication::allWidgets();for(auto* widget:widgets)if(auto* dock=qobject_cast<WorkspaceDock*>(widget);dock && dock->property("graphNode").isValid() && dock->property("graphNode").toInt()==node)result.append(dock);return result;}
static QtNodes::NodeGraphicsObject* owning_node(QGraphicsItem* hit){
    for(auto* parent=hit;parent;parent=parent->parentItem())
        if(auto* node=qgraphicsitem_cast<QtNodes::NodeGraphicsObject*>(parent))return node;
    return nullptr;
}
static void require_menu_target(QtNodes::NodeGraphicsObject* item,QtNodes::NodeGraphicsObject* owner,
                                int node,QPointF point){
    if(owner->nodeId()==static_cast<QtNodes::NodeId>(node))return;
    std::fprintf(stderr,"Menu hit desired=%d actual=%u desiredPos=(%.1f,%.1f) hitPos=(%.1f,%.1f) point=(%.1f,%.1f) desiredBounds=(%.1f,%.1f)\n",node,owner->nodeId(),item->pos().x(),item->pos().y(),owner->pos().x(),owner->pos().y(),point.x(),point.y(),item->boundingRect().width(),item->boundingRect().height());
    throw std::runtime_error("Menu precondition: target node overlapped");
}
static QMenu* node_menu(QtNodes::DataFlowGraphicsScene* scene,int node){
    auto* item=scene->nodeGraphicsObject(node);require(item,"Scene node missing");
    const auto point=item->sceneBoundingRect().center();
    const auto items=scene->items(point);
    for(auto* hit:items)if(auto* owner=owning_node(hit)){
        require_menu_target(item,owner,node,point);break;
    }
    return scene->createSceneMenu(point);
}
static void report_missing_dock(int node,const QString& name,const QAction& action,qsizetype before){
    std::fprintf(stderr,"Action node=%d name=%s label=%s before=%lld after=%lld\n",node,qPrintable(name),qPrintable(action.text()),static_cast<long long>(before),static_cast<long long>(docks(node).size()));
    const auto widgets=QApplication::allWidgets();for(auto* widget:widgets)if(auto* dock=qobject_cast<WorkspaceDock*>(widget);dock && dock->property("graphNode").isValid())
        std::fprintf(stderr,"Dock graphNode=%d closed=%d floating=%d\n",dock->property("graphNode").toInt(),dock->isClosed(),dock->isFloating());
}
static WorkspaceDock* trigger(QtNodes::DataFlowGraphicsScene* scene,int node,const QString& name){
    const auto before=docks(node);std::unique_ptr<QMenu> menu(node_menu(scene,node));auto* action=menu->findChild<QAction*>(name);require(action && action->isEnabled(),"Requested graph QAction absent/disabled");action->trigger();
    if(!wait_until([&]{return docks(node).size()==before.size()+1;})){
        report_missing_dock(node,name,*action,before.size());
        throw std::runtime_error("Actual QAction failed to create exactly one graph representation");
    }
    WorkspaceDock* created=nullptr;const auto current=docks(node);for(auto* dock:current)if(!before.contains(dock))created=dock;require(created && !created->isClosed(),"New representation remains closed");return created;
}
static application::editor_graph::NumericProcessingGraph action_graph(){
    auto graph=pipeline::editor_graph(numeric_basic_signal_graph());
    auto single=numeric_editor::default_node("FFTView");
    single.id=9;
    graph.nodes.push_back(std::move(single));
    auto multiple=numeric_editor::default_node("ScalarMetricsView");
    multiple.id=10;
    require(multiple.inputs.size()==1,"Scalar metrics fixture has unexpected inputs");
    auto second=multiple.inputs.front();
    second.id=1;
    multiple.inputs.push_back(std::move(second));
    graph.nodes.push_back(std::move(multiple));
    return graph;
}
static void verify_catalog_models(QtNodes::NodeDelegateModelRegistry& registry){
    const auto kinds=numeric_editor::model_catalog();
    for(const auto& kind:kinds){
        if(!numeric_editor::is_graph_view(kind))continue;
        auto model=registry.create(kind);
        const auto* view=dynamic_cast<const AudioNodeModel*>(model.get());
        require(view && view->name()==kind,"Registered graph view factory lost its stable kind");
        auto configured=numeric_editor::default_node(kind);
        application::editor_graph::ResolvedProcessingNode resolved;
        require(bool(application::editor_graph::resolve_processing_node(configured,numeric_editor::limits(),resolved)) &&
            resolved.role==application::editor_graph::NodeRole::Sink && !application::editor_graph::data_inputs(configured).empty(),
            "Registered graph view lacks a valid sink contract");
    }
}
static desktop::NumericDraftPresentation graph_settings(const application::editor_graph::NumericProcessingGraph& graph){
    desktop::NumericDraftPresentation settings;
    settings.application_settings={{"ui",QJsonObject{{"autosave_enabled",false},{"pipeline_auto_apply",false},{"graph_rendering",QJsonObject{{"gui_fps_mode","fixed"},{"gui_target_fps",1}}},{"language","en"},{"theme","light"},{"show_data_flow",true},{"show_raw_samples",false},{"show_amplitudes",false},{"show_test_amplitudes",false},{"show_spectrogram",false}}}};
    int position=0;for(const auto& node:graph.nodes){settings.positions[QString::number(node.id)]=QJsonObject{{"x",(position%4)*10000},{"y",(position/4)*10000}};++position;}
    return settings;
}
static void verify_single_input_menu(QtNodes::DataFlowGraphicsScene* scene,int node){
    auto& graph=static_cast<NumericEditorGraphModel&>(scene->graphModel());
    auto* model=graph.delegateModel<AudioNodeModel>(node);
    const auto inputs=application::editor_graph::data_inputs(*model->numeric_node());
    require(std::any_of(inputs.begin(),inputs.end(),[](const auto& port){
        return port.id==application::editor_graph::frequency_step_input;
    }),"FFT view must keep the explicit frequency-axis input");
    const auto before=graph.save();
    QSignalSpy parameters(model,&AudioNodeModel::parameter_values_changed);
    QSignalSpy redraw(model,&AudioNodeModel::requestNodeUpdate);
    std::unique_ptr<QMenu> english(node_menu(scene,node));
    require(!english->findChild<QAction*>("openGraphPort0") &&
            !english->findChild<QAction*>("openGraphPort65526"),
            "Single data input or parameter port leaked into English view menu");
    require(english->findChild<QAction*>("openGraphPlacement1"),"Graph placement missing from English view menu");
    require(ui::Language::instance().set("ru"),"Russian UI translation unavailable");
    std::unique_ptr<QMenu> russian(node_menu(scene,node));
    require(!russian->findChild<QAction*>("openGraphPort0") &&
            !russian->findChild<QAction*>("openGraphPort65526"),
            "Single data input or parameter port leaked into Russian view menu");
    require(russian->findChild<QAction*>("openGraphPlacement1"),"Graph placement missing from Russian view menu");
    require(ui::Language::instance().set("en"),"English UI translation unavailable");
    require(parameters.isEmpty() && graph.save()==before,
            "Language refresh changed the graph or published a parameter edit");
    require(redraw.size()>=2,"Language refresh failed to invalidate the node display");
}
static void verify_multi_input_menu(QtNodes::DataFlowGraphicsScene* scene,int node,CoreApplication& app){
    std::unique_ptr<QMenu> menu(node_menu(scene,node));
    const auto* first=menu->findChild<QAction*>("openGraphPort0");
    const auto* second=menu->findChild<QAction*>("openGraphPort1");
    require(first && second && first->text()=="Input port 1" && second->text()=="Input port 2",
            "Multi-input view lost its distinct data port choices");
    auto* dock=trigger(scene,node,"openGraphPort1");
    const auto key=dock->property("graphViewKey").toString();
    const auto binding=dock->property("numericEndpoint").toMap();
    require(!key.isEmpty() && app._ctx.file_configs.ui.graph_views.value(key).toObject().value("port").toInt(-1)==1,
        "Selected data port was not preserved in the new view settings");
    // Metrics views show all enabled inputs and expose the first binding as the dock endpoint.
    const auto* panel=qobject_cast<GraphPanel*>(dock->widget());
    require(panel && panel->metrics_view() && panel->metrics_view()->input_count()==2,
        "Per-port action changed the metrics input list");
    require(binding.value("node").toInt()==node && binding.value("port",-1).toInt()==0 &&
        binding.value("direction").toString()=="input" && binding.value("device").toString()==app.presenter().device_id(),
        "Metrics dock does not report its first input binding");
}
static void open_sink_views(QtNodes::DataFlowGraphicsScene* scene,MainWindow* window,
                            CoreApplication& app,QList<WorkspaceDock*>& requested){
    auto* fixed=window->workspaceDock("spectrogramDock");
    require(fixed && fixed->isClosed(),"All-closed graph fixture lost its closed fixed tab");
    auto* dock=trigger(scene,3,"openGraphPlacement1");
    requested.append(dock);
    require(window->tabifiedDockWidgets(fixed).contains(dock) && fixed->isClosed(),
            "Open in new tab detached from the existing group or reopened a closed graph");
    verify_single_input_menu(scene,9);
    verify_multi_input_menu(scene,10,app);
}
static WorkspaceDock* open_placement_variants(QtNodes::DataFlowGraphicsScene* scene,QList<WorkspaceDock*>& requested){
    auto* first=trigger(scene,3,"openGraphPlacement1");requested.append(first);
    requested.append(trigger(scene,9,"openGraphPlacement1"));
    auto* repeated=trigger(scene,3,"openGraphPlacement1");requested.append(repeated);
    require(repeated!=first && !first->isClosed(),"New tab reused or destroyed existing representation");
    auto* here=trigger(scene,3,"openGraphPlacement2");requested.append(here);
    require(!here->isFloating(),"Open here unexpectedly floated graph");
    auto* external=trigger(scene,3,"openGraphPlacement0");requested.append(external);
    require(external->isFloating() && !here->isClosed(),"External action failed or moved existing internal graph");
    return external;
}
static void open_split_and_selected(QtNodes::DataFlowGraphicsScene* scene,SchemeEditorWidget* editor,
                                    QSignalSpy& opened){
    std::unique_ptr<QMenu> splitMenu(node_menu(scene,9));auto* beside=splitMenu->findChild<QMenu*>("graphPlacementTargets");
    require(beside && beside->isEnabled() && !beside->actions().isEmpty(),"Split target menu unavailable");
    const auto beforeSplit=docks(9).size();const auto actions=beside->actions();actions.first()->trigger();
    require(wait_until([&]{return docks(9).size()==beforeSplit+1;}),"Actual split QAction did not create representation");
    scene->clearSelection();scene->nodeGraphicsObject(3)->setSelected(true);
    auto* selected=editor->findChild<QAction*>("showSelectedGraph");require(selected,"Selected graph action missing");
    const auto beforeSelected=docks(3).size();selected->trigger();
    require(wait_until([&]{return docks(3).size()==beforeSelected+1;}) && !opened.isEmpty() &&
        opened.last()[0].toInt()==3 && opened.last()[1].toInt()==1,"Selected graph QAction lost node/placement routing");
}
static void verify_no_apply(CoreApplication& app,const QSignalSpy& applied,quint64 initialRevision){
    require(!wait_until([&]{return !applied.isEmpty() || app.presenter().graph_request_pending() ||
        app.presenter().client().snapshot().graph_revision!=initialRevision;},500),
        "Graph opening scheduled processing Apply");
    const auto preApply=app.presenter().client().snapshot();
    require(applied.isEmpty() && !app.presenter().graph_request_pending() && preApply.graph_revision==initialRevision &&
        preApply.statuses.value("analyzer").state==pipeline::State::Running,"Graph opening changed the working core");
}
static void verify_dock_bindings(const QList<WorkspaceDock*>& requested,const application::editor_graph::NumericProcessingGraph& graph,
                                 CoreApplication& app){
    for(auto* dock:requested){
        const auto binding=dock->property("numericEndpoint").toMap();const auto id=dock->property("graphNode").toInt();
        const application::editor_graph::ConfiguredProcessingNode* configured=nullptr;
        for(const auto& node:graph.nodes)if(node.id==id)configured=&node;
        require(configured,"Dock node ID drifted");application::editor_graph::ResolvedProcessingNode resolved;
        require(bool(application::editor_graph::resolve_processing_node(*configured,numeric_editor::limits(),resolved)),"Bound node invalid");
        require(binding["node"].toInt()==id && binding["graph"].toString()==QString::fromStdString(graph.graph_id) &&
            binding["device"].toString()==app.presenter().device_id() && binding["port"].toInt()==0 &&
            binding["direction"].toString()==(resolved.role==application::editor_graph::NodeRole::Sink?"input":"output"),"Actual runtime binding has wrong endpoint semantic/identity");
    }
}
static void verify_floating_editor(MainWindow* window,SchemeEditorWidget* editor,
                                   QtNodes::DataFlowGraphicsScene* scene,WorkspaceDock* external){
    WorkspaceDock* flow=nullptr;
    const auto windowDocks=window->findChildren<WorkspaceDock*>();
    for(auto* dock:windowDocks)if(dock->widget()==editor)flow=dock;
    require(flow,"Data Flow dock missing");flow->setFloating(true);
    require(wait_until([&]{return flow->isFloating();}),"Isolated Data Flow did not float");
    auto* scoped=trigger(scene,3,"openGraphPlacement1");
    require(scoped->sharesHost(flow),"Opening from floating editor targeted another pipeline host");
    require(!external->isClosed() && external->isFloating(),"Floating editor open stole earlier external representation");
}
static void run_action_scenario(CoreApplication& app,const application::editor_graph::NumericProcessingGraph& graph){
    QElapsedTimer elapsed;elapsed.start();
    app._ctx.file_configs.ui.autosave_enabled=false;
    auto* window=editor_ui_test_fixture::main_window(require);window->show();
    auto* editor=editor_ui_test_fixture::editor(*window,require);
    auto* scene=editor_ui_test_fixture::scene(*editor,require);
    const bool initialReady=wait_until([&]{return editor->isVisible() && app.presenter().client().snapshot().graph_revision>0 &&
        !app.presenter().graph_request_pending();});
    std::fprintf(stderr,"Graph action phase=initial-ready ready=%d pending=%d elapsed_ms=%lld\n",initialReady,
        app.presenter().graph_request_pending(),static_cast<long long>(elapsed.elapsed()));
    std::fflush(stderr);
    require(initialReady,"Initial continuous graph unavailable");
    const auto initialRevision=app.presenter().client().snapshot().graph_revision;
    QSignalSpy applied(&app.presenter(),&GuiPresenter::graph_apply_finished);
    QSignalSpy opened(editor,&SchemeEditorWidget::graph_open_requested);
    QList<WorkspaceDock*> requested;
    open_sink_views(scene,window,app,requested);
    std::fprintf(stderr,"Graph action phase=sink-views elapsed_ms=%lld\n",static_cast<long long>(elapsed.elapsed()));
    auto* external=open_placement_variants(scene,requested);
    open_split_and_selected(scene,editor,opened);
    std::fprintf(stderr,"Graph action phase=placements elapsed_ms=%lld\n",static_cast<long long>(elapsed.elapsed()));
    verify_dock_bindings(requested,graph,app);
    verify_floating_editor(window,editor,scene,external);
    verify_no_apply(app,applied,initialRevision);
    std::fprintf(stderr,"Graph action phase=complete elapsed_ms=%lld\n",static_cast<long long>(elapsed.elapsed()));
}
int main(int argc,char** argv){
    if(!test_fixture::isolated_gui_platform()){
        std::fprintf(stderr,"This fixture requires explicit QT_QPA_PLATFORM=offscreen\n");
        return 2;
    }
    try {
        QTemporaryDir directory;require(directory.isValid(),"Isolated directory unavailable");
        const auto path=directory.filePath("project.json");
        const auto graph=action_graph();
        require(editor_ui_test_fixture::save_project(path,graph,graph_settings(graph),require),
                "Isolated saved graph write failed");
        auto encoded=path.toLocal8Bit();
        char executable[]="numeric_graph_action_tests",option[]="--config";
        char* arguments[]={executable,option,encoded.data(),nullptr};int count=3;
        CoreApplication app(count,arguments,test_fixture::synthetic_capture_factory(false));
        require(test_fixture::isolated_gui_platform(),"This fixture must only run with offscreen platform");
        verify_catalog_models(*app._ctx.delegate_model_registry);
        run_action_scenario(app,graph);
        std::puts("Graph QAction placements, endpoint bindings, floating editor scope and catalog factories PASS");
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
