// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_graph_builder.h>
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <rhythm_graph_adapters/preset_stage.h>
#include <stdexcept>

namespace adapted_reference_builder {
using Maker=rhythm_graph_adapters::preset::PortStage;
struct Link {rhythm_frontend::Port from;domain::PortId input=0;};
inline void stage(examples::Builder& b,domain::NodeId id,std::string_view kind,Maker maker,
    domain::TransformProcessingParameters parameters,std::initializer_list<Link> links) {
    std::vector<domain::ProcessingPort> inputs;inputs.reserve(links.size());
    for(const auto& link:links)inputs.push_back({link.input,domain::PortDirection::Input,b.output(link.from.node,link.from.port)});
    domain::ConfiguredProcessingNode node;
    if(make_stage(maker,id,kind,inputs,std::move(parameters),b.limits,node)!=graph_core::frames::Status::ok)
        throw std::invalid_argument("Adapted rhythm stage: "+std::string(kind));
    b.graph.nodes.push_back(std::move(node));
    for(const auto& link:links)b.connect(link.from.node,id,link.from.port,link.input);
}
}
