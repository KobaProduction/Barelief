#include <desktop/editor_project_access.h>
#include <application/editor_session.h>
#include <core/diagnostic_saves.h>
#include "core_application_state.h"
#include <core_app/main_window.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <config/config_document.h>
#include <core/performance.h>
#include <barelief/ui_text.h>
#include <QElapsedTimer>
#include <QDebug>
#include <QTimer>
#include <exception>
#include <utility>
namespace {
void retain_changed_fields(QJsonObject& updates,const QJsonObject& before) {
    for(auto it=updates.begin();it!=updates.end();) {
        const auto changed=configuration::changed_fields(before.value(it.key()).toObject(),it.value().toObject());
        if(changed.isEmpty())it=updates.erase(it);
        else {it.value()=changed;++it;}
    }
}
void exclude_editor_view(QJsonObject& settings) {
    auto ui=settings.value("ui").toObject();ui.remove("editor_view");
    if(ui.isEmpty())settings.remove("ui");else settings["ui"]=ui;
}
void retain_changed_adapters(QJsonObject& updates,const QJsonObject& before) {
    for(auto it=updates.begin();it!=updates.end();)
        if(before.value(it.key()).toObject()==it.value().toObject())it=updates.erase(it);else ++it;
}
void prepare_editor_view_delta(desktop::NumericDraftPresentation& presentation,const QJsonObject& before) {
    presentation.editor_view=configuration::changed_fields(before,presentation.editor_view);
    if(presentation.clear_editor_camera)
        for(const auto* key:{"version","scale","center_x","center_y"})presentation.editor_view.remove(key);
}
void capture_changed_nodes(NumericEditorGraphModel& model,const QSet<unsigned int>& ids,
                           std::vector<application::editor_graph::ConfiguredProcessingNode>& nodes) {
    for(auto id:ids) {
        const auto* node=model.delegateModel<AudioNodeModel>(id);
        if(node && node->numeric_node())nodes.push_back(*node->numeric_node());
    }
}
void flush_pending_editor_draft(MainWindow* window,bool autosave_enabled) {
    if(!window || !autosave_enabled)return;
    if(auto* editor=window->data_flow_editor())editor->flush_presentation(true);
}
}

bool CoreApplication::ProjectSaveSnapshot::prepare_presentation(const desktop::NumericProjectDocument& document,
    const ConfigManager& manager,QString& error) {
    desktop::NumericDraftPresentation before;
    auto result=desktop::read_numeric_presentation(document,before);
    if(!result){error=result.error;return false;}
    retain_changed_fields(presentation.positions,before.positions);
    retain_changed_fields(presentation.node_presentations,before.node_presentations);
    retain_changed_adapters(presentation.node_adapters,before.node_adapters);
    prepare_editor_view_delta(presentation,before.editor_view);
    if(!manager.numericSettingsDelta(document,config,presentation.application_settings,&error))return false;
    // editor_view has its own validated delta; do not stage it a second time.
    exclude_editor_view(presentation.application_settings);return true;
}
bool CoreApplication::ProjectSaveSnapshot::empty() const {
    return !full_graph && nodes.empty() && !presentation.clear_positions && !presentation.clear_editor_camera &&
        presentation.positions.isEmpty() && presentation.node_presentations.isEmpty() && presentation.node_adapters.isEmpty() &&
        presentation.editor_view.isEmpty() && presentation.application_settings.isEmpty() && !presentation.applied_graph;
}
desktop::NumericDocumentResult CoreApplication::ProjectSaveSnapshot::stage(const desktop::NumericProjectDocument& document,
    desktop::NumericProjectDocument& staged) const {
    if(!full_graph && nodes.empty())return desktop::stage_numeric_presentation(document,presentation,staged);
    const auto result=full_graph?desktop::stage_numeric_draft(document,draft,staged):desktop::stage_numeric_nodes(document,nodes,staged);
    return result?desktop::stage_numeric_presentation(staged,presentation,staged):result;
}
void CoreApplication::AsyncSave::save_project() {
    const ConfigManager manager(path);
    if(!snapshot.prepare_presentation(*document,manager,error))return;
    if(snapshot.empty()){saved=true;return;}
    desktop::NumericProjectDocument staged;
    auto result=snapshot.stage(*document,staged);
    if(result)result=desktop::save_numeric_project(staged,path);
    saved=bool(result);error=result.error;
    if(saved)*document=std::move(staged);
}
void CoreApplication::AsyncSave::run() {
    const core::perf::Scope trace(core::perf::Stage::ProjectSaveWrite);
    QElapsedTimer timer;timer.start();
    try {
        if(project)save_project();
        else {
            ConfigManager manager(path);
            saved=manager.saveNumericPreferences(*document,snapshot.config,&error);
        }
    } catch(const std::exception& failure) { error=QString::fromUtf8(failure.what()); }
    if(core::diagnostics::trace_saves())
        qInfo().noquote()<<"BARELIEF_SAVE_TRACE background=completed success="<<saved<<" ms="<<timer.nsecsElapsed()/1e6;
}
void CoreApplication::_queue_autosave() {
    if(!_main_window || _saving_configuration || _autosave_queued || !_ctx.file_configs.ui.autosave_enabled)return;
    _autosave_queued=true;
    // Coalesce notifications from one event; this adds no inactivity timeout.
    QTimer::singleShot(0,this,[this]{if(_autosave_queued){_autosave_queued=false;_start_autosave();}});
}
bool CoreApplication::_capture_save_graph(ProjectSaveSnapshot& save,QString& error,bool force_full) {
    auto* editor=_main_window->data_flow_editor();
    auto* model=dynamic_cast<NumericEditorGraphModel*>(_ctx.data_flow_graph.get());
    if(!editor || !model){error=ui::text("Numeric editor unavailable");return false;}
    editor->flush_presentation();
    save.full_graph=force_full || _save_graph_all;
    save.presentation.clear_positions=editor->initial_layout_pending();
    save.presentation.clear_editor_camera=editor->initial_camera_pending();
    if(save.full_graph && !editor->numeric_draft(save.draft,&error,false))return false;
    if(!save.full_graph)capture_changed_nodes(*model,_save_nodes,save.nodes);
    _capture_save_presentation(save,*model);
    return true;
}
void CoreApplication::_capture_save_settings(ProjectSaveSnapshot& save) {
    save.config=_ctx.file_configs;
    save.project_revision=_project_save_revision;
    save.preferences_revision=_preferences_save_revision;
}
void CoreApplication::_capture_applied_graph(ProjectSaveSnapshot& save,bool full) {
    // The engine can publish before the presenter receives its GUI event.
    const auto applied=_presenter->client().snapshot();
    save.applied_epoch=applied.epoch;
    save.applied_revision=applied.graph_revision;
    if(full || save.applied_epoch!=_saved_applied_epoch || save.applied_revision!=_saved_applied_revision)
        save.presentation.applied_graph=pipeline::read_editor_graph(applied.processing);
}
void CoreApplication::_remember_saved_applied(const ProjectSaveSnapshot& save) {
    if(!save.presentation.applied_graph)return;
    _saved_applied_epoch=save.applied_epoch;
    _saved_applied_revision=save.applied_revision;
}
bool CoreApplication::_capture_autosave(AsyncSave& job) {
    const core::perf::Scope trace(core::perf::Stage::ProjectSaveCapture);
    job.path=_config_manager.getConfigPath();
    auto& save=job.snapshot;
    if(job.project && !_capture_save_graph(save,job.error))return _report_save_failure(job.error,job.path);
    _capture_save_settings(save);
    if(job.project) {
        _capture_applied_graph(save,false);
        _clear_save_changes();
    }
    return true;
}
void CoreApplication::_start_autosave() {
    if(_saving_configuration || !_ctx.file_configs.ui.autosave_enabled || !_numeric_document || !_configuration_load_error.isEmpty())return;
    if(!_configuration_project_dirty && !_configuration_preferences_dirty)return;
    auto job=std::make_unique<AsyncSave>();job->project=_configuration_project_dirty;
    _saving_configuration=true;
    QElapsedTimer capture;capture.start();
    if(!_capture_autosave(*job)){_saving_configuration=false;_update_configuration_save_status();return;}
    if(core::diagnostics::trace_saves())qInfo().noquote()<<"BARELIEF_SAVE_PHASE gui_capture ms="<<capture.nsecsElapsed()/1e6
        <<" full_graph="<<job->snapshot.full_graph<<" nodes="<<job->snapshot.nodes.size()<<" positions="<<job->snapshot.presentation.positions.size();
    _launch_autosave(std::move(job));
}
void CoreApplication::_launch_autosave(std::unique_ptr<AsyncSave> job) {
    if(!_save_thread) {
        _save_thread=std::make_unique<QThread>();_save_worker=new QObject;
        _save_worker->moveToThread(_save_thread.get());
        connect(_save_thread.get(),&QThread::finished,_save_worker,&QObject::deleteLater);
        _save_thread->start();
    }
    job->document=std::move(_numeric_document);
    _async_save=std::move(job);auto* pending=_async_save.get();
    const auto id=++_save_job_id;
    QMetaObject::invokeMethod(_save_worker,[this,pending,id]{
        pending->run();QMetaObject::invokeMethod(this,[this,id]{_complete_autosave(id);},Qt::QueuedConnection);
    },Qt::QueuedConnection);
    _update_configuration_save_status();
}
void CoreApplication::_complete_autosave(quint64 id) {
    if(id!=_save_job_id || !_async_save)return;
    _finish_autosave(false);
    if(_configuration_save_failure.error.isEmpty() && (_configuration_project_dirty || _configuration_preferences_dirty))_queue_autosave();
}
void CoreApplication::_finish_autosave(bool wait) {
    if(!_async_save)return;
    if(wait)QMetaObject::invokeMethod(_save_worker,[]{},Qt::BlockingQueuedConnection);
    auto job=std::move(_async_save);
    _numeric_document=std::move(job->document);_saving_configuration=false;
    if(!job->saved){_save_graph_all=true;_report_save_failure(job->error,job->path);return;}
    _remember_saved_applied(job->snapshot);
    _accept_autosave(*job);
}
void CoreApplication::_accept_autosave(const AsyncSave& job) {
    _configuration_save_failure={};
    if(job.project && job.snapshot.project_revision==_project_save_revision) {
        _configuration_project_dirty=false;_ctx.editor_draft_modified=false;_numeric_draft_loaded=true;
    }
    if(job.snapshot.preferences_revision==_preferences_save_revision)_configuration_preferences_dirty=false;
    _update_configuration_save_status();
}
void CoreApplication::_flush_autosave() {
    // Publish the pending draft revision before reconciling an older save.
    flush_pending_editor_draft(_main_window,_ctx.file_configs.ui.autosave_enabled);
    _autosave_queued=false;_finish_autosave();
    if(!_main_window || !_ctx.file_configs.ui.autosave_enabled || _saving_configuration)return;
    if(_configuration_load_error.isEmpty() && _configuration_project_dirty)_save_configuration(true);
    else if(_configuration_preferences_dirty)_save_ui_preferences(true);
}
