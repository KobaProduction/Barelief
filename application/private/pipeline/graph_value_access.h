#pragma once
#include <pipeline/session_graph.h>
#include <application/editor_contracts.h>
#include <graph_core/editor_contracts.h>
#include <graph_core/frame_contract.h>

namespace pipeline {
// Typed bridge for Application composition and the graph editor. The owner
// remains immutable while a draft is awaiting dispatch or being displayed.
struct CoreGraphAccess {
    static SessionGraph snapshot(std::shared_ptr<const domain::NumericProcessingGraph> graph) {
        SessionGraph result;
        if(graph)result.id_=graph->graph_id;
        result.edge_=[](const void* owner,std::size_t index) noexcept -> std::optional<SessionEdge> {
            const auto& edges=static_cast<const domain::NumericProcessingGraph*>(owner)->edges;
            if(index>=edges.size())return {};
            const auto& edge=edges[index];return SessionEdge{edge.from,edge.to,edge.output_port,edge.input_port,edge.conversion};
        };
        result.owner_=std::move(graph);
        return result;
    }
    static const domain::NumericProcessingGraph* definition(const SessionGraph& graph) noexcept {
        return static_cast<const domain::NumericProcessingGraph*>(graph.owner_.get());
    }
    static SessionNodeView inspect(const domain::ConfiguredProcessingNode& node) noexcept {
        SessionNodeView view;view.node_=&node;return view;
    }
    static const domain::ConfiguredProcessingNode* definition(SessionNodeView node) noexcept {
        return static_cast<const domain::ConfiguredProcessingNode*>(node.node_);
    }
};
inline SessionAdmissionLimits session_admission(const domain::ProcessingAdmissionLimits& value) noexcept {
    const auto f=graph_core::frames::frame_limits(value);
    return {value.max_nodes,value.max_edges,value.max_ports_per_node,value.max_parameters_per_node,
        value.max_text_bytes,value.max_owned_metadata_bytes,
        {f.max_planes,f.max_elements,f.max_payload_bytes,f.max_metadata_bytes,f.max_string_bytes,f.max_coordinate_bytes}};
}
domain::ConfiguredProcessingNode core_editor_node(const application::editor_graph::ConfiguredProcessingNode&);
application::editor_graph::ConfiguredProcessingNode editor_node(const domain::ConfiguredProcessingNode&);
std::vector<application::editor_graph::ParameterDescriptor> editor_parameter_descriptors(std::span<const domain::ParameterDescriptor>);
domain::NumericProcessingGraph core_editor_graph(const application::editor_graph::NumericProcessingGraph&);
domain::NumericProcessingGraph core_execution_graph(const application::editor_graph::NumericProcessingGraph&);
bool core_admitted_execution_graph(const application::editor_graph::NumericProcessingGraph&,
    const domain::ProcessingAdmissionLimits&,domain::NumericProcessingGraph&);
application::editor_graph::NumericProcessingGraph editor_graph(const domain::NumericProcessingGraph&);
domain::ProcessingAdmissionLimits core_editor_limits(const application::editor_graph::ProcessingAdmissionLimits&);
application::editor_graph::ProcessingAdmissionLimits editor_limits(const domain::ProcessingAdmissionLimits&);
application::editor_graph::OwnedProcessingContract editor_owned_contract(domain::OwnedProcessingContract);
domain::OwnedProcessingContract core_editor_owned_contract(const application::editor_graph::OwnedProcessingContract&);
}
