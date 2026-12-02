#pragma once
#include <application/editor_contracts.h>
#include <QByteArray>
#include <QByteArrayView>
#include <QJsonObject>
#include <QString>
#include <optional>
#include <memory>
#include <string_view>

namespace project_storage { class OwnedProjectSource; }

namespace desktop {
struct NumericDraftPresentation {
    QJsonObject positions; // Decimal node-ID keys -> {x,y}; known UI projection only.
    QJsonObject node_presentations; // Node-ID keys -> registered UI deltas; display_name overrides the translatable display_name_key.
    QJsonObject node_adapters; // Decimal node-ID keys -> FULL registered adapter snapshot; {} clears known fields.
    QJsonObject editor_view; // version1, scale, center_x, center_y.
    QJsonObject application_settings; // Explicit settings deltas; ui.pipeline_presets reconciles stable IDs against raw source.
    std::optional<application::editor_graph::NumericProcessingGraph> applied_graph; // Explicit successfully applied snapshot; absent keeps existing applied source.
    bool clear_positions = false; // Pending layout clears known coordinates, retaining opaque fields.
    bool clear_editor_camera = false; // A pending fit clears the previously persisted camera.
};
QString numeric_project_path(const QString& explicit_path = {});
bool same_numeric_project_target(const QString& first,const QString& second);
struct NumericDocumentResult {
    QString error, path;
    explicit operator bool() const { return error.isEmpty(); }
};
NumericDocumentResult decode_numeric_preset_presentation(QByteArrayView, QJsonObject&);
NumericDocumentResult decode_numeric_node_adapter(QByteArrayView, QJsonObject&);
// The document keeps source bytes and parsed records together. Clone explicitly.
struct NumericProjectDocument {
    NumericProjectDocument();
    NumericProjectDocument(NumericProjectDocument&&) noexcept;
    NumericProjectDocument& operator=(NumericProjectDocument&&) noexcept;
    ~NumericProjectDocument();
    std::string_view source_bytes() const noexcept;
    QString active_path;
    QByteArray disk_baseline; // Exact loaded/committed bytes, never a Qt JSON tree.
private:
    std::unique_ptr<project_storage::OwnedProjectSource> source_;
    friend struct NumericProjectSourceAccess;
};
NumericDocumentResult read_numeric_project(QByteArrayView, NumericProjectDocument&);
NumericDocumentResult clone_numeric_project(const NumericProjectDocument&, NumericProjectDocument&);
NumericDocumentResult read_project_graph_edition(const NumericProjectDocument&, std::uint32_t&);
NumericDocumentResult read_numeric_application_settings(const NumericProjectDocument&, QJsonObject&);
NumericDocumentResult read_numeric_network_settings(const NumericProjectDocument&, std::size_t maximum_routes, QJsonObject&);
NumericDocumentResult read_numeric_presentation(const NumericProjectDocument&, NumericDraftPresentation&);
// Stage registered presentation deltas. Unknown descendants stay source-owned.
NumericDocumentResult stage_numeric_presentation(const NumericProjectDocument&, const NumericDraftPresentation&,
                                                NumericProjectDocument&);
struct NumericSaveConsent {QString path;QByteArray bytes;bool existed=false;};
NumericDocumentResult inspect_numeric_save_destination(const QString&,NumericSaveConsent&);
// A changed destination requires consent for the exact bytes the caller showed.
NumericDocumentResult save_numeric_project(NumericProjectDocument&, const QString& path = {},const NumericSaveConsent* consent=nullptr);
}
