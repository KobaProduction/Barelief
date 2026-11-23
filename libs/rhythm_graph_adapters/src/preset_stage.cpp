// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_graph_adapters/preset_stage.h>

#include <rhythm_graph_adapters/batch_composition.h>
#include <rhythm_graph_adapters/btrack_composition.h>
#include <rhythm_graph_adapters/composition.h>
#include <rhythm_graph_adapters/descriptor_composition.h>
#include <rhythm_graph_adapters/essentia_composition.h>
#include <rhythm_graph_adapters/event_composition.h>
#include <rhythm_graph_adapters/pcm_stage_composition.h>
#include <rhythm_graph_adapters/sequence_source_composition.h>
#include <rhythm_graph_adapters/tracking_composition.h>
#include <utility>

namespace rhythm_graph_adapters::preset {
namespace {
template<class Input>
using Factory=signal_contracts::Status (*)(domain::NodeId,std::string_view,Input,domain::TransformProcessingParameters,
    const signal_contracts::FrameLimits&,std::size_t,domain::ConfiguredProcessingNode&);
using PortFactory=Factory<std::span<const domain::ProcessingPort>>;
using ContractFactory=Factory<std::span<const domain::OwnedProcessingContract>>;
PortFactory factory(PortStage stage) noexcept {
    switch(stage){
    case PortStage::BTrack:return make_btrack_operation_node;
    case PortStage::Descriptor:return make_descriptor_operation_node;
    case PortStage::Event:return make_event_operation_node;
    case PortStage::Pcm:return make_pcm_stage_node;
    case PortStage::Spectral:return make_spectral_operation_node;
    case PortStage::Tracking:return make_tracking_operation_node;
    }
    return nullptr;
}
ContractFactory factory(ContractStage stage) noexcept {
    switch(stage){
    case ContractStage::Batch:return make_batch_operation_node;
    case ContractStage::Essentia:return make_essentia_operation_node;
    case ContractStage::SequenceSource:return make_sequence_source_node;
    case ContractStage::Tracking:return make_tracking_operation_node;
    }
    return nullptr;
}
template<class Input,class Stage>
graph_core::frames::Status compose(Stage stage,domain::NodeId id,std::string_view kind,Input input,
    domain::TransformProcessingParameters parameters,const domain::ProcessingAdmissionLimits& limits,
    domain::ConfiguredProcessingNode& node) {
    const auto make=factory(stage);
    if(!make)return graph_core::frames::Status::invalid_argument;
    return graph_core::frames::Status(make(id,kind,input,std::move(parameters),limits.frame,limits.max_owned_metadata_bytes,node));
}
}
graph_core::frames::Status make_stage(PortStage stage,domain::NodeId id,std::string_view kind,
    std::span<const domain::ProcessingPort> input,domain::TransformProcessingParameters parameters,
    const domain::ProcessingAdmissionLimits& limits,domain::ConfiguredProcessingNode& node) {
    return compose(stage,id,kind,input,std::move(parameters),limits,node);
}
graph_core::frames::Status make_stage(ContractStage stage,domain::NodeId id,std::string_view kind,
    std::span<const domain::OwnedProcessingContract> input,domain::TransformProcessingParameters parameters,
    const domain::ProcessingAdmissionLimits& limits,domain::ConfiguredProcessingNode& node) {
    return compose(stage,id,kind,input,std::move(parameters),limits,node);
}
graph_core::frames::Status make_interval_stage(domain::NodeId id,std::string_view kind,
    const domain::OwnedProcessingContract& input,domain::TransformProcessingParameters parameters,
    const domain::ProcessingAdmissionLimits& limits,domain::ConfiguredProcessingNode& node) {
    return graph_core::frames::Status(make_interval_operation_node(id,kind,input,std::move(parameters),
        limits.frame,limits.max_owned_metadata_bytes,node));
}
}
