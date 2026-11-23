#pragma once
#include <application/editor_contracts.h>
#include <pipeline/engine_port.h>

namespace pipeline {
std::optional<application::editor_graph::NumericProcessingGraph> read_editor_graph(const SessionGraph&);
std::optional<application::editor_graph::ProcessingAdmissionLimits> editor_admission(std::optional<SessionAdmissionLimits>) noexcept;
GraphSubmission make_graph_submission(const application::editor_graph::NumericProcessingGraph&,QJsonObject adapters={});
std::optional<EngineDiagnostic> check_editor_node(const EnginePort&,const application::editor_graph::ConfiguredProcessingNode&);
application::editor_graph::ProcessingDiagnostic editor_diagnostic(const EngineDiagnostic&) noexcept;
}
