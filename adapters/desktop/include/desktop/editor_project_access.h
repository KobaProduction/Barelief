#pragma once
#include <desktop/numeric_project_types.h>
#include <desktop/numeric_source_format_types.h>
#include <QJsonArray>

namespace desktop {
namespace editing=application::editor_graph;
NumericDocumentResult encode_numeric_node(const editing::ConfiguredProcessingNode& node,QByteArray& bytes);
NumericDocumentResult decode_numeric_node(QByteArrayView bytes,editing::ConfiguredProcessingNode& out);
QJsonObject read_legacy_view_axes(QByteArrayView snapshot);
QJsonArray encode_view_configuration(std::span<const editing::ConfigurationBinding> bindings);
NumericDocumentResult encode_numeric_graph(const editing::NumericProcessingGraph& graph,QByteArray& bytes);
NumericDocumentResult decode_numeric_graph(QByteArrayView bytes,editing::NumericProcessingGraph& out);
NumericDocumentResult decode_numeric_editor_graph(QByteArrayView bytes,editing::NumericProcessingGraph& out);
NumericDocumentResult read_numeric_draft(const NumericProjectDocument& document,editing::NumericProcessingGraph& out);
NumericDocumentResult read_numeric_applied(const NumericProjectDocument& document,
    std::optional<editing::NumericProcessingGraph>& out);
NumericDocumentResult load_numeric_project(const QString& path,NumericProjectDocument& document,
    editing::NumericProcessingGraph& out);
NumericDocumentResult stage_numeric_draft(const NumericProjectDocument& previous,
    const editing::NumericProcessingGraph& graph,NumericProjectDocument& out);
NumericDocumentResult stage_numeric_nodes(const NumericProjectDocument& previous,
    std::span<const editing::ConfiguredProcessingNode> nodes,NumericProjectDocument& out);
NumericDocumentResult create_numeric_project(const editing::NumericProcessingGraph& graph,
    const NumericDraftPresentation& presentation,NumericProjectDocument& out);
NumericDocumentResult create_numeric_startup_project(const editing::NumericProcessingGraph& graph,
    NumericProjectDocument& out);
std::uint32_t numeric_source_output_count(const editing::ConfiguredProcessingNode& node,std::uint32_t native_outputs);
bool resolve_numeric_source_format(editing::NumericProcessingGraph& draft,editing::NodeId node,std::uint32_t fs,
    std::uint32_t outputs,const editing::ProcessingAdmissionLimits& limits,QString* error=nullptr,
    NumericSourceFormatDiagnostic* diagnostic=nullptr);
}
