// SPDX-License-Identifier: AGPL-3.0-or-later
#include <pipeline/graph_editor_access.h>
#include "research_gui_engine.h"
#include "research_profile.h"
#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
#include <mir_native_execution/reference_graph.h>
#include <mir_graph_adapters/placement.h>
#endif


std::unique_ptr<pipeline::NumericEngine> make_research_gui_engine(pipeline::AudioSourceFactory source,unsigned workers) {
    return std::make_unique<pipeline::NumericEngine>(std::move(source),nullptr,research_profile_for_gui,research_local_control_envelope_bytes,workers);
}

#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
namespace {
using mir_graph_adapters::OperationPlacement;
using mir_graph_adapters::OperationRegistration;
using numeric_editor::ResearchNodeDescriptor;

std::optional<application::editor_graph::ConfiguredProcessingNode> validated_default(
    const OperationRegistration& entry,const OperationPlacement* placement,const pipeline::NumericEngine* engine) {
    if(!entry.placement_default || !placement || !engine)return {};
    domain::ConfiguredProcessingNode candidate;
    if(!entry.placement_default(entry.kind,*placement,candidate))return {};
    const auto support=engine->check_node(pipeline::CoreGraphAccess::inspect(candidate));
    if(!support || support->error!=pipeline::GraphError::None)return {};
    return pipeline::editor_node(candidate);
}

QString label_key(std::string_view value) {
    return QString::fromUtf8(value.data(),qsizetype(value.size()));
}

std::vector<ResearchNodeDescriptor> catalogue(
    const pipeline::NumericEngine* engine,const OperationPlacement* placement) {
    const auto& entries=mir_native_execution::reference_prepared_registrations();
    std::vector<ResearchNodeDescriptor> nodes;
    nodes.reserve(entries.size());
    for(const auto& entry:entries) {
        const auto source=mir_graph_adapters::registration_source_slug(entry);
        if(!source.empty())nodes.push_back({QString::fromStdString(entry.kind),label_key(source),
            label_key(entry.display_name_key),validated_default(entry,placement,engine),entry.musical_analysis,pipeline::editor_parameter_descriptors(entry.editable_parameters)});
    }
    return nodes;
}
}

std::vector<numeric_editor::ResearchNodeDescriptor> research_gui_catalogue(const pipeline::NumericEngine* engine) {
    const auto capabilities=engine?engine->capabilities():graph_core::ProcessingCapabilities{};
    if(!capabilities.numeric)return catalogue(nullptr,nullptr);
    const auto& limits=capabilities.numeric->runtime.admission;
    const domain::NodeFactorySettings settings{};
    domain::ConfiguredProcessingNode source;
    if(!domain::make_processing_node("AudioSource",0,limits,source,settings) || source.outputs.empty())
        return catalogue(nullptr,nullptr);
    auto pcm=source.outputs.front();
    pcm.direction=domain::PortDirection::Input;
    const OperationPlacement placement{settings,pcm,limits};
    return catalogue(engine,&placement);
}
#endif
