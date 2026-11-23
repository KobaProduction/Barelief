#pragma once
#include <pipeline/engine_port.h>
#include <pipeline/graph_value_access.h>

namespace pipeline {
inline GraphSubmission make_graph_submission(domain::NumericProcessingGraph graph,QJsonObject adapters={}) {
    return {CoreGraphAccess::snapshot(std::make_shared<const domain::NumericProcessingGraph>(std::move(graph))),std::move(adapters)};
}
inline EngineDiagnostic own_diagnostic(const domain::ProcessingDiagnostic& value) {
    return {GraphError(value.error),value.node,value.port,value.edge,GraphReason(value.reason),
        value.parameter.size()<=128?std::string(value.parameter):std::string{}};
}
}
