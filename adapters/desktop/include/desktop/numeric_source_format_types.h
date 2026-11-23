#pragma once
#include <application/editor_contracts.h>
#include <optional>

namespace desktop {
enum class NumericSourceFormatError {
    None, UnsupportedBounds, MissingSource, InvalidContract, ConnectedOutputUnavailable, IncompatibleRoute, AdmissionLimit
};
struct NumericSourceRouteFailure {
    application::editor_graph::ProcessingError error{};
    application::editor_graph::NodeId node=-1;
    application::editor_graph::PortId port=0;
};
struct NumericSourceFormatDiagnostic {
    NumericSourceFormatError error=NumericSourceFormatError::None;
    application::editor_graph::NodeId node=-1;
    std::optional<application::editor_graph::PortId> port;
    std::optional<NumericSourceRouteFailure> route;
};
}
