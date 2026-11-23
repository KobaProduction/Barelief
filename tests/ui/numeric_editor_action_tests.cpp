#include "isolated_gui_platform.h"
#include "../support/synthetic_capture.h"
#include "editor_ui_test_fixture.h"
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <desktop/editor_project_access.h>
#include <QtNodes/internal/NodeGraphicsObject.hpp>
#include <QAbstractButton>
#include <QAction>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QLineEdit>
#include <barelief/ui_text.h>
#include <string_view>
#include <QComboBox>
#include <QLineF>
#include <cmath>
#include <QCheckBox>
#include <QtTest/QSignalSpy>
#include <cstdio>
#include <stdexcept>
#include <algorithm>
static void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
using editor_ui_test_fixture::wait_until;
static void trigger(QWidget* root,const char* name){
    if(QString::fromLatin1(name)=="undoDataFlow" || QString::fromLatin1(name)=="redoDataFlow") {
        root->activateWindow(); auto* canvas=root->findChild<QtNodes::GraphicsView*>();
        require(canvas,"history editor context"); canvas->setFocus(); QCoreApplication::processEvents();
    }
    auto* action=root->findChild<QAction*>(name);require(action && action->isEnabled(),name);action->trigger();QCoreApplication::processEvents();
}
static QAction* shortcut(QtNodes::GraphicsView* view,QKeySequence::StandardKey key){for(const auto actions=view->actions();auto* action:actions)if(action->shortcuts().contains(QKeySequence(key)))return action;throw std::runtime_error("Canvas action missing");}
struct ActionContext {
    CoreApplication& app;
    MainWindow* window;
    SchemeEditorWidget* editor;
    NumericEditorGraphModel* graph;
    QtNodes::DataFlowGraphicsScene* scene;
    QtNodes::GraphicsView* view;
};
struct ActionNodes {QtNodes::NodeId input,route,output,converter;};
static QtNodes::NodeId create_node(ActionContext& context,const QString& kind){
    auto* library=context.editor->findChild<QTreeWidget*>("pipelineNodeLibrary");
    require(library,"Editor library missing");
    const auto before=context.graph->allNodeIds();
    QTreeWidgetItem* entry=nullptr;
    for(QTreeWidgetItemIterator item(library);*item;++item)
        if((*item)->data(0,Qt::UserRole).toString()==kind)entry=*item;
    require(entry,"Library kind missing");
    emit library->itemDoubleClicked(entry,0);QCoreApplication::processEvents();
    for(auto id:context.graph->allNodeIds())if(!before.contains(id))return id;
    throw std::runtime_error("Library action did not create node");
}
static ActionNodes create_action_nodes(ActionContext& context){
    return {create_node(context,"NetworkInput"),create_node(context,"Switch"),
            create_node(context,"NetworkOutput"),create_node(context,"Converter")};
}
static void exercise_network_adapter(ActionContext& context,QtNodes::NodeId inputId){
    auto* input=context.graph->delegateModel<AudioNodeModel>(inputId);
    std::unique_ptr<QWidget> form(input->parameter_widget());
    auto* stream=form->findChild<QLineEdit*>("adapterStreamId");
    require(stream,"Registered network source control missing");
    const auto dspBefore=context.graph->numeric_graph();
    stream->setText("stream-main");stream->setModified(true);
    QMetaObject::invokeMethod(stream,"editingFinished",Qt::DirectConnection);
    require(input->adapter().value("stream_id")=="stream-main","Actual source metadata edit missing");
    trigger(context.window,"undoDataFlow");require(input->adapter().isEmpty(),"Source metadata Undo failed");
    trigger(context.window,"redoDataFlow");require(stream->text()=="stream-main","Source metadata Redo does not sync form");
    QByteArray before,after;
    desktop::encode_numeric_graph(dspBefore,before);
    desktop::encode_numeric_graph(context.graph->numeric_graph(),after);
    require(before==after,"Application adapter changes DSP DTO");
}
static void exercise_typed_routes(ActionContext& context,ActionNodes nodes){
    context.graph->addConnection({nodes.input,0,nodes.route,0});
    context.graph->addConnection({nodes.route,0,nodes.output,0});
    require(context.graph->connectionExists({nodes.input,0,nodes.route,0}) &&
            context.graph->connectionExists({nodes.route,0,nodes.output,0}),"Typed routes not created");
}
static void exercise_exact_parameter(ActionContext& context,QtNodes::NodeId converter){
    auto* model=context.graph->delegateModel<AudioNodeModel>(converter);
    std::unique_ptr<QWidget> form(model->parameter_widget());
    auto* type=form->findChild<QComboBox*>("numericNan_type");
    auto* literal=form->findChild<QLineEdit*>("numericNan");
    require(type && literal,"Exact parameter controls missing");
    type->setCurrentIndex(int(signal_contracts::NumericLiteral{std::uint64_t{0}}.index()));literal->setText("18446744073709551615");literal->setModified(true);
    QMetaObject::invokeMethod(literal,"editingFinished",Qt::DirectConnection);
    auto nan=[&]{return std::get<application::editor_graph::ConverterProcessingParameters>(model->numeric_node()->parameters).policy.nan_replacement;};
    require(std::get<std::uint64_t>(nan())==UINT64_MAX,"Actual edit rounds UInt64");
    trigger(context.window,"undoDataFlow");require(std::get<std::uint64_t>(nan())==0,"File Undo does not undo parameter edit");
    trigger(context.window,"redoDataFlow");require(std::get<std::uint64_t>(nan())==UINT64_MAX,"File Redo loses exact parameter");
    auto* visible=form->findChild<QAction*>("showOnBlock_numericNan");
    require(visible,"Presentation toggle missing");visible->trigger();
}
static QtNodes::NodeId copy_selected(ActionContext& context,QtNodes::NodeId id){
    context.scene->clearSelection();context.scene->nodeGraphicsObject(id)->setSelected(true);
    const auto before=context.graph->allNodeIds();
    shortcut(context.view,QKeySequence::Copy)->trigger();
    shortcut(context.view,QKeySequence::Paste)->trigger();QCoreApplication::processEvents();
    QtNodes::NodeId copied=QtNodes::InvalidNodeId;
    for(auto current:context.graph->allNodeIds())if(!before.contains(current))copied=current;
    require(copied!=QtNodes::InvalidNodeId && context.graph->allNodeIds().size()==before.size()+1,
            "Actual Copy/Paste failed");
    return copied;
}
static void exercise_converter_copy(ActionContext& context,QtNodes::NodeId converter){
    auto copied=copy_selected(context,converter);
    auto* source=context.graph->delegateModel<AudioNodeModel>(converter);
    auto* duplicate=context.graph->delegateModel<AudioNodeModel>(copied);
    require(application::editor_graph::same_processing_parameters(source->numeric_node()->parameters,duplicate->numeric_node()->parameters) &&
            duplicate->parameter_on_block("numericNan"),"Copy/Paste loses exact parameter or block flag");
    trigger(context.window,"undoDataFlow");require(!context.graph->nodeExists(copied),"Paste Undo leaves node");
    trigger(context.window,"redoDataFlow");require(context.graph->nodeExists(copied),"Paste Redo loses node");
}
static void exercise_partial_route_copy(ActionContext& context,QtNodes::NodeId route){
    const auto copiedRoute=copy_selected(context,route);
    require(context.graph->connections(copiedRoute,QtNodes::PortType::In,0).empty() &&
            context.graph->connections(copiedRoute,QtNodes::PortType::Out,0).empty(),
            "Copy partial selection aliases external route IDs");
}
static void exercise_route_delete(ActionContext& context,ActionNodes nodes){
    context.scene->clearSelection();context.scene->nodeGraphicsObject(nodes.output)->setSelected(true);
    context.view->deleteSelectionAction()->trigger();
    require(!context.graph->nodeExists(nodes.output) &&
            !context.graph->connectionExists({nodes.route,0,nodes.output,0}),"Delete action leaves route");
    trigger(context.window,"undoDataFlow");
    require(context.graph->nodeExists(nodes.output) &&
            context.graph->connectionExists({nodes.route,0,nodes.output,0}),"Delete Undo loses route");
}
static QJsonObject save_layout_preset(ActionContext& context,QtNodes::NodeId converter){
    require(context.graph->nodeData(converter,QtNodes::NodeRole::Position).toPointF()==QPointF(1234,5678),
            "Preset fixture position changed before save");
    require(context.editor->save_preset("canonical exact layout"),"Preset save failed");
    return context.app._ctx.file_configs.ui.pipeline_presets.last().toObject();
}
static void verify_saved_camera(ActionContext& context,const QJsonObject& savedView){
    const auto loadedCenter=context.view->mapToScene(context.view->viewport()->rect().center());
    std::fprintf(stderr,"Preset camera desired=(%.3f,%.3f)/%.4f actual=(%.3f,%.3f)/%.4f\n",
        savedView["center_x"].toDouble(),savedView["center_y"].toDouble(),savedView["scale"].toDouble(),
        loadedCenter.x(),loadedCenter.y(),context.view->getScale());
    require(std::abs(context.view->getScale()-savedView["scale"].toDouble())<.001 &&
            QLineF(loadedCenter,QPointF(savedView["center_x"].toDouble(),savedView["center_y"].toDouble())).length()<
                5/context.view->getScale(),"Preset camera not restored");
}
static void reject_future_presentation(ActionContext& context,const QJsonObject& saved);
static void restore_saved_preset(ActionContext& context,ActionNodes nodes,
                                 const QJsonObject& saved,const QJsonObject& savedView){
    context.graph->setNodeData(nodes.converter,QtNodes::NodeRole::Position,QPointF(-9000,-9000));
    context.view->centerOn(0,0);
    require(context.editor->load_preset(saved["id"].toString()),"Preset load failed");
    QCoreApplication::processEvents();
    require(context.graph->nodeData(nodes.converter,QtNodes::NodeRole::Position).toPointF()==QPointF(1234,5678),
            "Preset inherits previous graph positions");
    verify_saved_camera(context,savedView);
    require(context.graph->delegateModel<AudioNodeModel>(nodes.input)->adapter().value("stream_id")=="stream-main",
            "Preset loses network source metadata");
    const auto savedPosition=context.graph->nodeData(nodes.converter,QtNodes::NodeRole::Position).toPointF();
    context.editor->hide();context.editor->show();QCoreApplication::processEvents();
    require(context.graph->nodeData(nodes.converter,QtNodes::NodeRole::Position).toPointF()==savedPosition,
            "Preset explicit layout repeated on show");
}
static void exercise_saved_preset(ActionContext& context,ActionNodes nodes){
    context.graph->setNodeData(nodes.converter,QtNodes::NodeRole::Position,QPointF(1234,5678));
    context.view->setupScale(.7);context.view->centerOn(1300,5700);
    context.editor->flush_presentation();
    const auto savedView=context.app._ctx.file_configs.ui.editor_view;
    const auto saved=save_layout_preset(context,nodes.converter);
    restore_saved_preset(context,nodes,saved,savedView);
    reject_future_presentation(context,saved);
}
static void reject_future_presentation(ActionContext& context,const QJsonObject& saved){
    auto malformed=saved;malformed["id"]="invalid-presentation";
    malformed["presentation"]=QJsonObject{{"version",2}};
    context.app._ctx.file_configs.ui.pipeline_presets.append(malformed);
    const auto beforeInvalid=context.editor->document();
    require(!context.editor->load_preset("invalid-presentation") &&
            context.editor->document()==beforeInvalid,"Future presentation mutates draft");
}
static void exercise_coordinate_free_preset(ActionContext& context,QtNodes::NodeId converter){
    application::editor_graph::NumericProcessingGraph typed;QString exportError;
    const bool exported=context.editor->numeric_draft(typed,&exportError);
    if(!exported)std::fprintf(stderr,"Typed export diagnostic: %s\n",qPrintable(exportError));
    require(exported,"Typed export failed");
    QByteArray canonical;
    require(bool(desktop::encode_numeric_graph(typed,canonical)),"Canonical encoding failed");
    context.app._ctx.file_configs.ui.pipeline_presets.append(
        QJsonObject{{"version",1},{"id","no-layout"},{"name","No coordinates"},{"graph",QJsonDocument::fromJson(canonical).object()}});
    const auto prior=context.graph->nodeData(converter,QtNodes::NodeRole::Position).toPointF();
    context.editor->hide();
    require(context.editor->load_preset("no-layout"),"Coordinate-free preset rejected");
    require(context.graph->nodeData(converter,QtNodes::NodeRole::Position).toPointF()!=prior,
            "Coordinate-free preset inherited preceding positions");
    context.editor->show();
    require(wait_until([&]{return context.graph->nodeData(converter,QtNodes::NodeRole::Position).toPointF()!=QPointF{};}),
            "Deferred preset layout missing");
    context.graph->setNodeData(converter,QtNodes::NodeRole::Position,QPointF(300,400));
    context.editor->hide();context.editor->show();QCoreApplication::processEvents();
    require(context.graph->nodeData(converter,QtNodes::NodeRole::Position).toPointF()==QPointF(300,400),
            "Preset arrange repeats after user move");
}
static void verify_basic_example(ActionContext& context,quint64 initialRevision,QSignalSpy& applied){
    emit context.editor->generator_loopback_graph_requested();
    require(wait_until([&]{return context.graph->allNodeIds().size()==3 &&
            context.graph->nodeData(2,QtNodes::NodeRole::Position).toPointF()!=QPointF{};}),
            "Actual stereo example action did not arrange graph");
    const auto& basic=context.graph->numeric_graph();
    require(basic.nodes.size()==3 && basic.edges.size()==2 && basic.nodes[0].kind=="SignalGenerator",
            "Basic example must contain generator, generic window and line view");
    const auto position=context.graph->nodeData(2,QtNodes::NodeRole::Position).toPointF();
    context.editor->hide();context.editor->show();QCoreApplication::processEvents();
    require(context.graph->nodeData(2,QtNodes::NodeRole::Position).toPointF()==position,
            "Default layout repeated on show");
    require(wait_until([&]{return context.app.presenter().client().snapshot().graph_revision>initialRevision &&
            !context.app.presenter().graph_request_pending();}) &&
            !applied.isEmpty() && applied.last()[1].toBool() &&
            context.app.presenter().client().snapshot().statuses.value("analyzer").state==pipeline::State::Running,
            "Default action did not apply continuous processing");
}
static ActionContext editor_context(CoreApplication& app) {
    auto* window=editor_ui_test_fixture::main_window(require);window->show();
    auto* editor=editor_ui_test_fixture::editor(*window,require);
    auto* graph=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    auto* scene=editor_ui_test_fixture::scene(*editor,require);
    auto* view=editor_ui_test_fixture::view(*editor,require);
    require(graph && editor->findChild<QTreeWidget*>("pipelineNodeLibrary"),"Editor components missing");
    require(wait_until([&]{return editor->isVisible() && app.presenter().client().snapshot().graph_revision>0 &&
            !app.presenter().graph_request_pending();}),"Initial graph not applied");
    return {app,window,editor,graph,scene,view};
}
static void run_action_oracles(CoreApplication& app) {
    auto context=editor_context(app);
    const auto initialRevision=app.presenter().client().snapshot().graph_revision;
    QSignalSpy applied(&app.presenter(),&GuiPresenter::graph_apply_finished);
    const auto nodes=create_action_nodes(context);
    exercise_network_adapter(context,nodes.input);
    exercise_typed_routes(context,nodes);
    exercise_exact_parameter(context,nodes.converter);
    exercise_converter_copy(context,nodes.converter);
    exercise_partial_route_copy(context,nodes.route);
    exercise_route_delete(context,nodes);
    exercise_saved_preset(context,nodes);
    exercise_coordinate_free_preset(context,nodes.converter);
    verify_basic_example(context,initialRevision,applied);
}
static QTreeWidgetItem* library_entry(QTreeWidget& tree,const QString& kind) {
    for(QTreeWidgetItemIterator item(&tree);*item;++item)
        if((*item)->data(0,Qt::UserRole).toString()==kind)return *item;
    return nullptr;
}

static void verify_source_group(QTreeWidget& tree,const QString& kind,const char* family,const char* root) {
    const auto* entry=library_entry(tree,kind);
    require(entry && entry->parent() && entry->parent()->parent(),"Prepared entry has selectable library group");
    require(entry->parent()->text(0)==QString::fromUtf8(family),"Group comes from actual source library");
    require(entry->parent()->parent()->text(0)==ui::text(root),"Entry is in the expected subject folder");
}

static float pitch_silence_value(const AudioNodeModel& model) {
    const auto& params=std::get<application::editor_graph::TransformProcessingParameters>(model.numeric_node()->parameters);
    const auto value=std::find_if(params.values.begin(),params.values.end(),[](const auto& option){return option.key=="silence";});
    require(value!=params.values.end(),"Pitch DTO has explicit source silence");
    return std::get<float>(std::get<signal_contracts::NumericLiteral>(value->value));
}

static void verify_pitch_silence(ActionContext& context,QtNodes::NodeId pitch) {
    auto* model=context.graph->delegateModel<AudioNodeModel>(pitch);
    require(model && model->numeric_node() && model->name()=="mir.aubio.pitch.yin","Pitch action creates qualified method");
    std::unique_ptr<QWidget> form(model->parameter_widget());
    auto* silence=form->findChild<QLineEdit*>("silence");
    require(silence && !form->findChild<QLineEdit*>("sample_rate"),"Real silence control is available while source rate stays explicit");
    silence->setText("-40");silence->setModified(true);
    QMetaObject::invokeMethod(silence,"editingFinished",Qt::DirectConnection);
    model=context.graph->delegateModel<AudioNodeModel>(pitch);
    require(model && model->numeric_node() && pitch_silence_value(*model)==-40.f,
            "Editing the visible pitch control updates the actual graph DTO");
    form.reset();
    trigger(context.window,"undoDataFlow");
    model=context.graph->delegateModel<AudioNodeModel>(pitch);
    require(model && model->numeric_node() && pitch_silence_value(*model)==-50.f,"Undo restores the source setting");
}

static void run_mir_catalogue_scenario(CoreApplication& app) {
    auto context=editor_context(app);
    auto* library=context.editor->findChild<QTreeWidget*>("pipelineNodeLibrary");
    require(library,"Actual editor palette exists");
    verify_source_group(*library,"mir.aubio.pitch.yin","aubio","Musical analysis");
    verify_source_group(*library,"mir.silvet.compressor","silvet","Research processing");
    require(!library_entry(*library,"mir.librosa.yin"),"Cold YIN has no prepared palette entry");
    require(!library_entry(*library,"mir.aubio.statistics.centroid"),"Configured-only method has no fabricated default");
    verify_pitch_silence(context,create_node(context,"mir.aubio.pitch.yin"));
}

int main(int argc,char** argv){
    if(!test_fixture::isolated_gui_platform())return 2;
    try{
        QTemporaryDir temporary;require(temporary.isValid(),"Temporary directory missing");
        const auto path=temporary.filePath("project.json");
        application::editor_graph::NumericProcessingGraph empty;empty.graph_id="main";
        desktop::NumericDraftPresentation presentation;
        presentation.application_settings={{"ui",QJsonObject{{"autosave_enabled",false},{"pipeline_auto_apply",false},
            {"language","en"},{"show_spectrogram",false},{"show_data_flow",true}}}};
        require(editor_ui_test_fixture::save_project(path,empty,presentation,require),
                "Saved canonical fixture creation failed");
        auto encoded=path.toLocal8Bit();
        char executable[]="numeric_editor_action_tests",option[]="--config";
        char* arguments[]={executable,option,encoded.data(),nullptr};int count=3;
        CoreApplication app(count,arguments,test_fixture::synthetic_capture_factory(false));
        if(argc==2 && std::string_view(argv[1])=="--mir-catalogue") {
            run_mir_catalogue_scenario(app);
            return 0;
        }
        run_action_oracles(app);
        std::puts("canonical editor actions: create/edit/copy/paste/undo/redo/delete/routes, exact presets, deferred layout/default and manual Apply isolation PASS");
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
