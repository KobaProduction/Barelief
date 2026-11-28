#include <core_app/settings_widget.h>
#include <core_app/config_manager.h>
#include <desktop/editor_project_access.h>
#include <barelief/ui_text.h>
#include <QApplication>
#include <QSpinBox>
#include <QLabel>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include "../../apps/desktop_gui/include/core_app/desktop_engine_provider.h"

static void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
static desktop::NumericProjectDocument document(QJsonObject ui) {
    application::editor_graph::NumericProcessingGraph graph;graph.graph_id="compute-settings";
    desktop::NumericDraftPresentation presentation;presentation.application_settings={{"ui",ui}};
    desktop::NumericProjectDocument source;
    require(bool(desktop::create_numeric_project(graph,presentation,source)),"settings canonical document");
    return source;
}
static desktop::NumericProjectDocument raw_settings(const char* value) {
    QByteArray bytes=R"({"schema_version":4,"ui":{"compute_workers":)";
    bytes+=value;
    bytes+=R"(,"future_setting":1e9999},"pipeline_graph":{"version":5,"processing_version":4,"graph_id":"compute-settings","nodes":[],"connections":[],"configuration_bindings":[]}})";
    desktop::NumericProjectDocument source;
    require(bool(desktop::read_numeric_project(bytes,source)),"source-owned settings parse without a QJson numeric projection");return source;
}
static void settings_control() {
    GuiState context;SettingsWidget settings(context);
    const auto* workers=settings.findChild<QSpinBox*>("computeWorkers");
    require(workers && workers->minimum()==1 && workers->maximum()==16 && workers->value()==4,"public compute setting defaults and range");
    unsigned changed=0;
    QObject::connect(&settings,&SettingsWidget::compute_worker_count_changed,&settings,[&](unsigned count){changed=count;});
    context.file_configs.ui.autosave_enabled=false;
    const_cast<QSpinBox*>(workers)->setValue(2);
    require(changed==2 && context.file_configs.ui.compute_workers==4 && !workers->isEnabled(),"pending worker request does not change persisted settings");
    settings.complete_compute_workers(8,true,8);
    require(context.file_configs.ui.compute_workers==4 && !workers->isEnabled(),"unrelated acknowledgment cannot commit the pending value");
    settings.complete_compute_workers(2,false,4,"profile refused");
    require(workers->value()==4 && workers->isEnabled() && context.file_configs.ui.compute_workers==4,"rejected profile restores actual count without saving");
    for(const auto language:{"en","ru"}){ui::Language::instance().set(language);require(settings.findChild<QLabel*>("computeWorkersStatus")->text()==ui::text("Compute worker change was rejected"),"refusal follows current RU/EN UI language");}
    const_cast<QSpinBox*>(workers)->setValue(2);settings.complete_compute_workers(2,true,2);
    require(context.file_configs.ui.compute_workers==2 && workers->isEnabled(),"accepted acknowledgment commits requested settings");
    settings.select_section(SettingsWidget::Processing);settings.show();
    ui::Theme::instance().set("dark");
    QCoreApplication::processEvents();
    const auto base=workers->palette().color(QPalette::Active,QPalette::Base);
    require(base==QApplication::palette().color(QPalette::Active,QPalette::Base) && base.lightness()<128,
        "visible standard worker control inherits common dark palette");
    ui::Theme::instance().set("light");
}
static void bounded_application_refusal_does_not_save() {
    DesktopEngineProvider provider;auto endpoint=provider.create({},0);
    auto* host=dynamic_cast<pipeline::NumericDesktopHost*>(endpoint.get());require(host!=nullptr,"actual local application host");
    for(unsigned count=0;count<128;++count){pipeline::EngineCommand command;require(host->submit(command)!=0,"reserve application completion queue");}
    GuiState context;SettingsWidget settings(context);auto* spin=settings.findChild<QSpinBox*>("computeWorkers");
    QObject::connect(&settings,&SettingsWidget::compute_worker_count_changed,&settings,[&](unsigned count){
        provider.request_compute_workers(count,[&,count](bool accepted,unsigned actual,QString error){settings.complete_compute_workers(count,accepted,actual,error);});
    });
    spin->setValue(8);
    require(spin->value()==4 && spin->isEnabled() && context.file_configs.ui.compute_workers==4,"queue admission refusal leaves UI and settings at acknowledged count");
    require(!provider.request_compute_workers(17,{}),"application boundary rejects invalid worker profile range");
}
static void settings_roundtrip() {
    auto source=document({{"compute_workers",1},{"future_setting",42}});
    ConfigManager manager;FileSaveApplicationConfig config;
    require(manager.readNumericSettings(source,config) && config.ui.compute_workers==1,"explicit worker budget read");
    config.ui.compute_workers=16;QJsonObject delta;
    require(manager.numericSettingsDelta(source,config,delta),"worker settings delta");
    desktop::NumericDraftPresentation presentation;presentation.application_settings=delta;
    desktop::NumericProjectDocument updated;
    require(bool(desktop::stage_numeric_presentation(source,presentation,updated)),"worker settings staged");
    QJsonObject projected;require(bool(desktop::read_numeric_application_settings(updated,projected)),"updated settings projection");
    require(projected["ui"].toObject()["compute_workers"].toInt()==16 && projected["ui"].toObject()["future_setting"].toInt()==42,"worker roundtrip preserves unknown setting");
}
static void malformed_settings_rejected() {
    ConfigManager manager;FileSaveApplicationConfig before;before.ui.compute_workers=2;
    for(const auto value:{"0","17","9007199254740992","-9007199254740992","1e9999","1.5","16.0000000000000001","0.99999999999999999","\"4\"","null","true","{}","[]"}){
        auto source=raw_settings(value);const auto original=std::string(source.source_bytes());
        QJsonObject projected{{"sentinel",42}};
        require(!desktop::read_numeric_application_settings(source,projected) && projected==QJsonObject{{"sentinel",42}},"source validation rejects before changing the public settings projection");
        require(!manager.readNumericSettings(source,before) && before.ui.compute_workers==2,"malformed worker budget rejected atomically");
        require(source.source_bytes()==original,"malformed known field never edits the user's source bytes");
    }
    auto source=raw_settings("1");desktop::NumericDraftPresentation delta;
    delta.application_settings={{"ui",QJsonObject{{"compute_workers",2}}}};desktop::NumericProjectDocument updated;
    require(bool(desktop::stage_numeric_presentation(source,delta,updated)) && updated.source_bytes().find("1e9999")!=std::string_view::npos,"valid worker edit preserves unknown exact numeric extension bytes");
}
static void exact_decimal_settings_boundaries() {
    ConfigManager manager;
    for(const auto value:{"1","1.0","1.0000000000000000","0.1e1","10e-1","1000000000000000000000000e-24"}){
        auto source=raw_settings(value);FileSaveApplicationConfig config;
        require(manager.readNumericSettings(source,config) && config.ui.compute_workers==1,"exact integral decimal/exponent lower boundary remains accepted");
    }
    for(const auto value:{"16","16.0","16.0000000000000000","1.6e1","160e-1","0.016E+3","16000000000000000000000000e-24"}){
        auto source=raw_settings(value);FileSaveApplicationConfig config;
        require(manager.readNumericSettings(source,config) && config.ui.compute_workers==16,"exact integral decimal/exponent upper boundary remains accepted");
    }
}
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {settings_control();settings_roundtrip();malformed_settings_rejected();exact_decimal_settings_boundaries();bounded_application_refusal_does_not_save();return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
