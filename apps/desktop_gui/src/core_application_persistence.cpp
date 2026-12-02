#include <desktop/editor_project_access.h>
#include <application/editor_contracts.h>
#include <core/diagnostic_saves.h>
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <barelief/ui_text.h>
#include <QJsonArray>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QElapsedTimer>
#include <QDebug>
#include <QStatusBar>
#include <utility>

#include "core_application_state.h"
namespace {
class SavePhaseTrace {
    const char* phase;
    QElapsedTimer timer;
public:
    explicit SavePhaseTrace(const char* name):phase(name) {
        if(core::diagnostics::trace_saves())timer.start();
    }
    ~SavePhaseTrace() {
        if(timer.isValid())qInfo().noquote()<<"BARELIEF_SAVE_PHASE"<<phase<<"ms="<<timer.nsecsElapsed()/1e6;
    }
};
}
void CoreApplication::_update_configuration_save_status() {
    if(!_main_window)return;
    using State=MainWindow::ConfigurationSaveState;
    const auto state=!_configuration_load_error.isEmpty()?State::LoadError:!_configuration_save_failure.error.isEmpty()?State::Error:_saving_configuration?State::Saving:(_configuration_project_dirty || _configuration_preferences_dirty || _ctx.editor_draft_modified)?State::Unsaved:State::Saved;
    const auto path=_configuration_save_failure.path.isEmpty()?_config_manager.getConfigPath():_configuration_save_failure.path;
    _main_window->set_configuration_save_state(state,path,_configuration_error());
}
QString CoreApplication::_configuration_error() const {
    const auto& error=_configuration_save_failure.error;
    const auto& failed_path=_configuration_save_failure.path;
    if(_configuration_load_error.isEmpty() || (!failed_path.isEmpty() && failed_path!=_config_manager.getConfigPath()))return error;
    const bool extra=!error.isEmpty() && error!=_configuration_load_error;
    return _configuration_load_error+(extra?"\n"+error:QString{});
}
bool CoreApplication::_save_ui_preferences(bool force) {
    _configuration_preferences_dirty=true;++_preferences_save_revision;_update_configuration_save_status();
    if(!force && _configuration_load_error.isEmpty()){_queue_autosave();return true;}
    if(force){_autosave_queued=false;_finish_autosave();}
    if(!_main_window || _saving_configuration)return false;
    if(!force && !_ctx.file_configs.ui.autosave_enabled)return true;
    QString error;
    const bool recovery=!_configuration_load_error.isEmpty();
    return _finish_preferences_save(recovery?_config_manager.saveWorkspaceRecovery(_ctx.file_configs,&error):_persist_ui_preferences(error),error,recovery);
}
bool CoreApplication::_finish_preferences_save(bool saved,const QString& error,bool recovery) {
    if(saved){_configuration_preferences_dirty=false;_configuration_save_failure={};}
    else _configuration_save_failure={error,_config_manager.getConfigPath()};
    _update_configuration_save_status();
    if(!saved && !recovery)_show_save_failure(_config_manager.getConfigPath(),error);
    return saved;
}
bool CoreApplication::_persist_ui_preferences(QString& error) {
    if(!_numeric_document){error=QStringLiteral("Canonical project document is unavailable");return false;}
    const QScopedValueRollback saving(_saving_configuration,true);
    _update_configuration_save_status();
    return _config_manager.saveNumericPreferences(*_numeric_document,_ctx.file_configs,&error);
}
void CoreApplication::_show_save_failure(const QString& path,const QString& error) {
    _main_window->statusBar()->showMessage(ui::text("Could not save settings: %1\n%2").arg(path,error),10000);
}
bool CoreApplication::_report_save_failure(const QString& error,const QString& path) {
    _configuration_save_failure={error.isEmpty()?QStringLiteral("Configuration could not be saved"):error,path};
    _update_configuration_save_status();
    _show_save_failure(path,error);return false;
}
bool CoreApplication::_save_configuration(bool force,const QString& saveAsPath) {
    if(!_main_window)return false;
    if(!force){
        _configuration_project_dirty=true;++_project_save_revision;_update_configuration_save_status();
        _queue_autosave();return true;
    }
    const bool queued=std::exchange(_autosave_queued,false);
    _finish_autosave();
    if(_saving_configuration)return true;
    const bool autosave_pending=queued || _configuration_project_dirty || _configuration_preferences_dirty;
    const bool saved=_save_current_project(force,saveAsPath,autosave_pending);
    _update_configuration_save_status();
    return saved;
}
bool CoreApplication::_save_current_project(bool force,const QString& saveAsPath,bool autosave_pending) {
    const SavePhaseTrace trace("manual_project_save");
    SaveState state;
    state.save_as=!saveAsPath.isEmpty();
    state.path=state.save_as?QFileInfo(saveAsPath).absoluteFilePath():_config_manager.getConfigPath();
    state.target=desktop::numeric_project_path(state.path);
    state.recover_source=!_configuration_load_error.isEmpty();
    if(state.recover_source && !force)return _report_save_failure(ui::text("This project could not be opened. Select a current preset and use Save As to create a new project."),state.path);
    const auto project_revision=_project_save_revision,preferences_revision=_preferences_save_revision;
    const bool saved=_save_project(state,force);
    if(state.canceled && _configuration_save_failure.error.isEmpty() &&
        (autosave_pending || project_revision!=_project_save_revision ||
         preferences_revision!=_preferences_save_revision))_queue_autosave();
    return saved;
}
bool CoreApplication::_save_project(SaveState& state,bool force) {
    const QScopedValueRollback saving(_saving_configuration,true);
    _update_configuration_save_status();
    if(!_prepare_save_destination(state,force))return false;
    _configuration_project_dirty=true;
    if(!_collect_save_draft(state))return false;
    if(!_prepare_save_document(state))return false;
    auto& document=state.new_document?*state.new_document:*_numeric_document;
    return _write_saved_project(state,document);
}
bool CoreApplication::_write_saved_project(SaveState& state,desktop::NumericProjectDocument& document) {
    QString error;
    if(!state.snapshot.prepare_presentation(document,_config_manager,error))return _report_save_failure(error,state.path);
    desktop::NumericProjectDocument staged;
    auto result=state.snapshot.stage(document,staged);
    if(result)result=desktop::save_numeric_project(staged,state.target,state.consent?&*state.consent:nullptr);
    if(!result)return _report_save_failure(result.error,state.path);
    document=std::move(staged);_commit_saved_project(state);return true;
}
bool CoreApplication::_prepare_save_destination(SaveState& state,bool force) {
    if(!force)return true;
    if(state.save_as && _numeric_document &&
        desktop::same_numeric_project_target(_numeric_document->active_path,state.target))return true;
    desktop::NumericSaveConsent destination;
    const auto inspected=desktop::inspect_numeric_save_destination(state.target,destination);
    if(!inspected)return _report_save_failure(inspected.error,state.path);
    const bool unsupported=destination.existed && !_readable_save_destination(destination);
    // Exact observed bytes authorize recreation or confirmed replacement only.
    if(!destination.existed || unsupported)state.consent=std::move(destination);
    state.canceled=unsupported && !_confirm_configuration_overwrite(state.target);
    return !state.canceled;
}
bool CoreApplication::_readable_save_destination(const desktop::NumericSaveConsent& destination) const {
    desktop::NumericProjectDocument readable;application::editor_graph::NumericProcessingGraph loaded;
    return desktop::read_numeric_project(destination.bytes,readable) && desktop::read_numeric_draft(readable,loaded);
}
bool CoreApplication::_confirm_configuration_overwrite(const QString& target) {
    QMessageBox dialog(QMessageBox::Warning,ui::text("Overwrite configuration?"),ui::text("Replace the contents of %1 with the current configuration? This cannot be undone.").arg(target),QMessageBox::NoButton,_main_window);
    dialog.setObjectName("confirmConfigurationOverwrite");
    dialog.setOption(QMessageBox::Option::DontUseNativeDialog);dialog.setTextFormat(Qt::PlainText);
    auto* overwrite=dialog.addButton(ui::text("Overwrite"),QMessageBox::AcceptRole);
    auto* cancel=dialog.addButton(QMessageBox::Cancel);cancel->setText(ui::text("Cancel"));
    dialog.setDefaultButton(cancel);dialog.setEscapeButton(cancel);dialog.exec();
    return dialog.clickedButton()==overwrite;
}
bool CoreApplication::_collect_save_draft(SaveState& state) {
    const SavePhaseTrace trace("capture_draft");
    auto* model=dynamic_cast<NumericEditorGraphModel*>(_ctx.data_flow_graph.get());
    if(!model || (!_numeric_draft_loaded && !model->has_numeric_nodes()))return _report_save_failure(QStringLiteral("Canonical numeric editor is unavailable"),state.path);
    QString error;
    if(!_capture_save_graph(state.snapshot,error,true))return _report_save_failure(error,state.path);
    _capture_save_settings(state.snapshot);
    _capture_applied_graph(state.snapshot,true);
    return true;
}
bool CoreApplication::_prepare_save_document(SaveState& state) {
    if(_numeric_document && !state.recover_source)return true;
    if(state.recover_source && state.snapshot.draft.nodes.empty())return _report_save_failure(ui::text("This project could not be opened. Select a current preset and use Save As to create a new project."),state.path);
    state.new_document=std::make_unique<desktop::NumericProjectDocument>();
    const auto result=desktop::create_numeric_project(state.snapshot.draft,{},*state.new_document);
    return result?true:_report_save_failure(result.error,state.path);
}
QJsonObject CoreApplication::_persisted_node_presentation(const QJsonObject& presentation) const {
    QJsonObject out{{"inline_parameters",presentation.value("inline_parameters").toArray()},
        {"input_port_order",presentation.value("input_port_order").toArray()},
        {"output_port_order",presentation.value("output_port_order").toArray()},
        {"port_labels",presentation.value("port_labels").toObject()},
        {"show_dc_outputs",presentation.value("show_dc_outputs").toBool()},
        {"display_name",presentation.value("display_name").toString()},
        {"display_name_key",presentation.value("display_name_key").toString()},
        {"scalar_inputs",presentation.value("scalar_inputs").toObject()},
        {"stream_names",presentation.value("stream_names").toArray()}};
    for(const auto* key:{"first_midi","bin_hz","first_bin"})
        if(presentation.contains(key))out[key]=presentation.value(key);
    return out;
}
void CoreApplication::_commit_saved_project(SaveState& state) {
    _remember_saved_applied(state.snapshot);
    _clear_save_changes();
    auto& document=state.new_document?*state.new_document:*_numeric_document;
    _config_manager.setConfigPath(document.active_path);
    if(state.new_document)_numeric_document=std::move(state.new_document);
    if(state.recover_source){_configuration_load_error.clear();_presenter->clear_file_protection_warning();}
    _numeric_draft_loaded=true;_ctx.editor_draft_modified=false;
    _configuration_project_dirty=false;_configuration_preferences_dirty=false;
    _configuration_save_failure={};
}
