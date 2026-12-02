#pragma once
#include <application/editor_contracts.h>
#include <core_app/core_application.h>
#include <core_app/numeric_default_graph.h>
#include <desktop/numeric_project_types.h>
#include <optional>
#include <QThread>
struct CoreApplication::StartupState {
    QString config_path,startup_error,load_error;
    bool existing_config=false,loaded=false,first_run_demo=false;
    application::editor_graph::NumericProcessingGraph numeric_draft;
    desktop::NumericDraftPresentation draft_presentation;
    QJsonObject runtime_config;
    std::optional<NumericExampleGraph> first_example;
};
struct CoreApplication::ProjectSaveSnapshot {
    application::editor_graph::NumericProcessingGraph draft;
    std::vector<application::editor_graph::ConfiguredProcessingNode> nodes;
    desktop::NumericDraftPresentation presentation;
    FileSaveApplicationConfig config;
    quint64 project_revision=0,preferences_revision=0;
    bool full_graph=false;
    quint64 applied_epoch=0,applied_revision=0;
    bool prepare_presentation(const desktop::NumericProjectDocument&,const ConfigManager&,QString& error);
    desktop::NumericDocumentResult stage(const desktop::NumericProjectDocument&,desktop::NumericProjectDocument&) const;
    bool empty() const;
};
struct CoreApplication::SaveState {
    QString path,target;
    bool recover_source=false,save_as=false,canceled=false;
    ProjectSaveSnapshot snapshot;
    std::optional<desktop::NumericSaveConsent> consent;
    std::unique_ptr<desktop::NumericProjectDocument> new_document;
};
struct CoreApplication::AsyncSave {
    std::unique_ptr<desktop::NumericProjectDocument> document;
    ProjectSaveSnapshot snapshot;
    QString path,error;
    bool project=false,saved=false;
    void run();
    void save_project();
};
