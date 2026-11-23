#include <application/editor_contracts.h>
#include "numeric_graph_draft.h"
#include <core_app/plot_composition.h>
#include <algorithm>
#include <variant>
namespace numeric_editor {
bool music_operation(std::string_view kind) {
    if(kind=="RhythmAnalyzer" || kind=="RhythmFeatures")return true;
    return kind=="BroadbandRow" || kind=="NoteSpectrum" || kind=="ArrayConcat" || kind=="MusicalSpectrogram" || kind=="ArrayFill" || kind=="ArrayMultiply" || kind=="AmplitudePhase" || kind=="ComplexPolar" || kind=="Fourier" || kind=="RealFourier" || kind=="RFFT" || kind=="SpectrumProjection" || kind=="FrequencyNormalizer" ||
        kind=="BroadbandFeatures" || kind=="NoteSalience" || kind=="SpectralQuantize";
}
bool draft_view(std::string_view kind) {
    const auto k=application::editor_graph::node_kind(kind);
    return k && application::editor_graph::node_role(*k)==application::editor_graph::NodeRole::Sink && application::editor_graph::is_view(*k);
}
bool draft_view_accepts(std::string_view kind,const application::editor_numeric::NumericContract& c) {
    return draft_view(kind) && presentation::accepts_plot_contract(kind,c);
}

bool matrix_operation(std::string_view kind){return kind.starts_with("Matrix");}
namespace {
bool adopt(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return bool(application::editor_graph::configure_processing_input(node,input,limits()));}
}
bool adopt_music_input(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return adopt(node,input);}
bool adopt_sample_input(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return adopt(node,input);}
bool adopt_history_input(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return adopt(node,input);}
bool adopt_matrix_input(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return adopt(node,input);}
bool adopt_extract_input(application::editor_graph::ConfiguredProcessingNode& node,const application::editor_numeric::NumericContract& input){return adopt(node,input);}
bool adapt_mel_parameters(application::editor_graph::ConfiguredProcessingNode& node){return bool(application::editor_graph::derive_processing_node_contracts(node,limits()));}
bool propagate_clock(application::editor_graph::NumericProcessingGraph& graph,application::editor_graph::NodeId root,const NodeCheck&) {
    application::editor_graph::NumericProcessingGraph evaluated,executable;
    if(!application::editor_graph::resolve_numeric_parameter_bindings(graph,limits(),evaluated,executable,root))return false;
    graph=std::move(evaluated);return true;
}
namespace {
application::editor_graph::ConfiguredProcessingNode* find_destination(application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::Edge& edge) {
    auto to=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& n){return n.id==edge.to;});
    return to==graph.nodes.end()?nullptr:&*to;
}
bool same_connected_numeric_dtype(const application::editor_graph::ProcessingPort& source,const application::editor_graph::ProcessingPort& target) {
    const auto from=source.contract.view(),to=target.contract.view();
    const auto* input=std::get_if<application::editor_numeric::NumericContract>(&from);
    const auto* previous=std::get_if<application::editor_numeric::NumericContract>(&to);
    return input && previous && input->dtype==previous->dtype;
}
bool adopt_connected_input(const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::Edge& edge,application::editor_graph::ConfiguredProcessingNode& target,bool fresh) {
    const auto from=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& node){return node.id==edge.from;});
    auto in=std::find_if(target.inputs.begin(),target.inputs.end(),[&](const auto& port){return port.id==edge.input_port;});
    if(from==graph.nodes.end() || in==target.inputs.end())return false;
    const auto out=std::find_if(from->outputs.begin(),from->outputs.end(),[&](const auto& port){return port.id==edge.output_port;});
    if(out==from->outputs.end())return false;
    if(!view_connection_accepts(target.kind,edge.input_port,out->contract.view()))return false;
    if(!fresh && !same_connected_numeric_dtype(*out,*in))return true;
    in->contract=out->contract;return true;
}
bool adopt_connected_inputs(const application::editor_graph::NumericProcessingGraph& graph,application::editor_graph::ConfiguredProcessingNode& target,const application::editor_graph::Edge& added) {
    for(const auto& edge:graph.edges)if(edge.to==target.id)
        if(!adopt_connected_input(graph,edge,target,&edge==&added))return false;
    return true;
}

bool connect_candidate(const application::editor_graph::Edge& edge,application::editor_graph::NumericProcessingGraph& candidate,application::editor_graph::NodeId& destination) {
    auto* to=find_destination(candidate,edge);if(!to)return false;
    candidate.edges.push_back(edge);
    // Retained same-dtype draft inputs also receive their directly connected
    // contracts. Existing conversions and complete preparation remain authoritative.
    if(!adopt_connected_inputs(candidate,*to,candidate.edges.back()))return false;
    if(application::editor_graph::numeric_parameter_key(to->kind,edge.input_port).empty() && !application::editor_graph::derive_processing_node_contracts(*to,limits()))return false;
    destination=to->id;return true;
}
}
bool adapt_connection_clock(const application::editor_graph::Edge& edge,application::editor_graph::NumericProcessingGraph& graph,const NodeCheck& check) {
    auto candidate=graph;
    application::editor_graph::NodeId destination{};
    if(!connect_candidate(edge,candidate,destination))return false;
    if(!propagate_clock(candidate,destination,check))return false;
    graph=std::move(candidate);return true;
}
bool view_connection_accepts(std::string_view kind,application::editor_graph::PortId port,
                             const application::editor_numeric::DataContract& contract) {
    if(!draft_view(kind) || application::editor_graph::auxiliary_observer_input(kind,port))return true;
    const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract);
    return numeric && draft_view_accepts(kind,*numeric);
}
}
