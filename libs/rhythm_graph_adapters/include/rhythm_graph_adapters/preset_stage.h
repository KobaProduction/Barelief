// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <graph_core/preset_graph.h>
#include <span>

namespace rhythm_graph_adapters::preset {
enum class PortStage {BTrack,Descriptor,Event,Pcm,Spectral,Tracking};
enum class ContractStage {Batch,Essentia,SequenceSource,Tracking};

graph_core::frames::Status make_stage(PortStage,domain::NodeId,std::string_view,
    std::span<const domain::ProcessingPort>,domain::TransformProcessingParameters,
    const domain::ProcessingAdmissionLimits&,domain::ConfiguredProcessingNode&);
graph_core::frames::Status make_stage(ContractStage,domain::NodeId,std::string_view,
    std::span<const domain::OwnedProcessingContract>,domain::TransformProcessingParameters,
    const domain::ProcessingAdmissionLimits&,domain::ConfiguredProcessingNode&);
graph_core::frames::Status make_interval_stage(domain::NodeId,std::string_view,
    const domain::OwnedProcessingContract&,domain::TransformProcessingParameters,
    const domain::ProcessingAdmissionLimits&,domain::ConfiguredProcessingNode&);
}
