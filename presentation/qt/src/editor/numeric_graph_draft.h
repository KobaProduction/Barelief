#pragma once
#include <application/editor_contracts.h>
#include <functional>
#include <string_view>
namespace numeric_editor {
// Draft transformations only. Admission remains the canonical domain resolver;
// validation supplied by the caller includes its selected backend capabilities.
bool draft_view(std::string_view);
bool draft_view_accepts(std::string_view,const application::editor_numeric::NumericContract&);
bool view_connection_accepts(std::string_view,application::editor_graph::PortId,const application::editor_numeric::DataContract&);
bool set_sample_rate(application::editor_graph::ConfiguredProcessingNode&,std::uint32_t);
bool set_contract(application::editor_graph::ConfiguredProcessingNode&,application::editor_graph::PortDirection,application::editor_graph::PortId,const application::editor_numeric::DataContract&);
using NodeCheck=std::function<bool(const application::editor_graph::ConfiguredProcessingNode&)>;
application::editor_graph::ProcessingAdmissionLimits limits();
bool clock_node(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::ClockContract&,const application::editor_numeric::ExtentBounds* = nullptr);
bool bind_target_clock(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::ClockContract&);
bool adopt_extract_input(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::NumericContract&);
bool adopt_matrix_input(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::NumericContract&);
bool matrix_operation(std::string_view);
bool adopt_history_input(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::NumericContract&);
bool adapt_mel_parameters(application::editor_graph::ConfiguredProcessingNode&);
bool music_operation(std::string_view);
bool adopt_music_input(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::NumericContract&);
bool adopt_sample_input(application::editor_graph::ConfiguredProcessingNode&,const application::editor_numeric::NumericContract&);
bool propagate_clock(application::editor_graph::NumericProcessingGraph&,application::editor_graph::NodeId,const NodeCheck&);
bool adapt_connection_clock(const application::editor_graph::Edge&,application::editor_graph::NumericProcessingGraph&,const NodeCheck&);
}
