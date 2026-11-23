#include <application/editor_session.h>
#include <application/editor_storage.h>
#include <pipeline/graph_editor_access.h>
#include <project_storage/numeric_array_codec.h>
#include <utility>

namespace pipeline {
namespace eg=application::editor_graph;
GraphSubmission make_graph_submission(const eg::NumericProcessingGraph& graph,QJsonObject adapters) {
    return make_graph_submission(core_execution_graph(graph),std::move(adapters));
}

std::optional<EngineDiagnostic> check_editor_node(const EnginePort& engine,const eg::ConfiguredProcessingNode& node) {
    const auto value=core_editor_node(node);
    return engine.check_node(CoreGraphAccess::inspect(value));
}
eg::ProcessingDiagnostic editor_diagnostic(const EngineDiagnostic& value) noexcept {
    return {eg::ProcessingError(value.error),value.node,value.port,value.edge,eg::ProcessingReason(value.reason),value.parameter};
}
}

namespace application::editor_storage {
editor_numeric::Status parse_numeric_array(std::string_view text,editor_graph::NumericArray& out) {
    domain::NumericArray value;
    const auto status=project_storage::parse_numeric_array(text,value);
    if(status!=project_storage::NumericArrayStatus::ok)return editor_numeric::Status::invalid_argument;
    out.values=std::move(value.values);
    return editor_numeric::Status::ok;
}
}

