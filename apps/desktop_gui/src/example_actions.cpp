#include <core_app/editor_example_graph.h>
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/example_presentation.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core/telemetry.h>
#include <pipeline/audio_source.h>
#include <barelief/ui_text.h>
#include <QFutureWatcher>
#include <QPromise>
#include <QStatusBar>
#include <QThreadPool>
#include <algorithm>

namespace {
QJsonObject preset_positions(const NumericExampleGraph& example) {
    QJsonObject positions;
    for(const auto& point:example.positions)positions[QString::number(point.node)]=QJsonObject{{"x",point.x},{"y",point.y}};
    return positions;
}
std::array<bool,2> preset_capture_kinds(const application::editor_graph::NumericProcessingGraph& graph) {
    std::array<bool,2> required{};
    for(const auto& node:graph.nodes) {
        if(node.kind!="AudioSource")continue;
        const auto kind=numeric_editor::capture_source_kind(node);
        if(kind>=0)required.at(std::size_t(kind))=true;
    }
    return required;
}
DefaultCaptureFormats probe_preset_capture_formats(const std::array<bool,2>& required) {
    BARELIEF_PROFILE_FUNCTION();
    DefaultCaptureFormats formats;
    for(std::size_t kind=0;kind<required.size();++kind)
        if(required[kind])formats.devices[kind]=pipeline::query_audio_capture_device(pipeline::AudioSourceKind(kind),{});
    return formats;
}
}

struct CoreApplication::ExampleInstall {
    SchemeEditorWidget* editor;
    NumericExampleGraph example;
    application::editor_graph::NumericProcessingGraph draft;
    std::function<void()> shown;
    QString device;
    quint64 epoch,graph_revision,draft_revision;
    bool current(GuiPresenter& presenter) const {
        const auto state=presenter.client().snapshot();
        return !presenter.graph_request_pending() && presenter.device_id()==device && state.epoch==epoch &&
            state.graph_revision==graph_revision && editor->draft_revision()==draft_revision;
    }
};

void CoreApplication::_load_example(SchemeEditorWidget* editor,NumericExampleGraph example,std::function<void()> shown) {
    BARELIEF_PROFILE_FUNCTION();
    if(_example_preparation || _presenter->graph_request_pending()){
        _main_window->statusBar()->showMessage(ui::text("Wait for the current scheme update"),5000);
        return;
    }
    const auto* model=dynamic_cast<const NumericEditorGraphModel*>(_ctx.data_flow_graph.get());
    auto draft=editor_example_graph(example);
    if(model)draft.graph_id=model->graph_id();
    const auto state=_presenter->client().snapshot();
    const auto kinds=preset_capture_kinds(draft);
    auto request=std::make_shared<ExampleInstall>(ExampleInstall{editor,std::move(example),std::move(draft),
        std::move(shown),_presenter->device_id(),state.epoch,state.graph_revision,editor->draft_revision()});
    if(!_presenter->is_remote() && std::ranges::any_of(kinds,[](bool wanted){return wanted;}))
        _prepare_example(std::move(request),kinds);
    else _finish_example(*request,{});
}
void CoreApplication::_prepare_example(std::shared_ptr<ExampleInstall> request,std::array<bool,2> kinds) {
    auto* watcher=new QFutureWatcher<DefaultCaptureFormats>(request->editor);
    _example_preparation=watcher;
    connect(watcher,&QFutureWatcher<DefaultCaptureFormats>::finished,watcher,[this,watcher,request]{
        _example_preparation.clear();
        watcher->deleteLater();
        if(watcher->future().resultCount()!=0)_finish_example(*request,watcher->result());
    });
    QPromise<DefaultCaptureFormats> promise;
    promise.start();watcher->setFuture(promise.future());
    QThreadPool::globalInstance()->start([kinds,promise=std::move(promise)]() mutable {
        promise.addResult(probe_preset_capture_formats(kinds));promise.finish();
    });
}
void CoreApplication::_finish_example(const ExampleInstall& request,const DefaultCaptureFormats& formats) {
    BARELIEF_PROFILE_FUNCTION();
    auto* editor=request.editor;
    if(!request.current(*_presenter))return;
    QString error;
    if(!editor->load_numeric_draft(request.draft,&error,{},&formats)) {
        _presenter->report_graph_rejection(error);
        _main_window->statusBar()->showMessage(error,10000);
        return;
    }
    apply_example_labels(dynamic_cast<NumericEditorGraphModel*>(_ctx.data_flow_graph.get()),request.example);
    editor->initialize_preset_layout(preset_positions(request.example));
    emit editor->preset_presentation_requested(example_presentation(request.example,request.device,
        QString::fromStdString(request.draft.graph_id)),request.example.initial_graph_node.value_or(-1));
    _presenter->apply_pipeline_graph({});
    if(request.shown)request.shown();
}
