// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <set>
#include <stdexcept>

namespace full_comparison {
namespace {
rhythm_frontend::Port frame_port(const Composition& composition) {
    for(const auto& edge:composition.graph.graph.edges)
        if(edge.to==composition.frontend.unwindowed_pcm.node && edge.input_port==0)return {edge.from,edge.output_port};
    throw std::invalid_argument("FullComparison framed PCM publication missing");
}
void configure_limits(Composition& result) {
    result.graph.limits.max_nodes=512;result.graph.limits.max_edges=4096;
    result.graph.limits.frame.max_elements=4194304;result.graph.limits.frame.max_payload_bytes=16777216;
    result.graph.graph.graph_id="full-comparison-v1";
}
Composition prepare_frontend(const Config& config) {
    Composition result{rhythm_frontend::make(config.frontend,config.source_rate,config.packet_samples)};
    result.configuration=config;
    result.frontend=rhythm_frontend::endpoints();
    result.analysis_frame=frame_port(result);
    configure_limits(result);
    if(config.observer)result.observer=rhythm_frontend::append_compact_observer(result.graph,result.frontend,config.frontend,
        config.frontend.sample_rate==36000 && config.frontend.fft_size==4096);
    return result;
}
bool include_ancestors(const domain::NumericProcessingGraph& graph,std::set<domain::NodeId>& retained) {
    const auto before=retained.size();
    for(const auto& edge:graph.edges)if(retained.contains(edge.to))retained.insert(edge.from);
    for(const auto& binding:graph.configuration_bindings)if(retained.contains(binding.to))retained.insert(binding.from);
    for(const auto& node:graph.nodes)if(retained.contains(node.id) && node.clock_node>=0)retained.insert(node.clock_node);
    return retained.size()!=before;
}
void retain_aubio_btrack_pair(Composition& result) {
    std::erase_if(result.methods,[](const Method& method){
        return !(method.family=="aubio" && method.variant=="frequency-content") &&
            !(method.family=="btrack" && method.variant=="positive-complex-difference");
    });
    if(result.methods.size()!=2 || result.observer.history.node<0)
        throw std::invalid_argument("Aubio/BTrack pair requires both methods and the compact observer");
    std::vector<domain::NodeId> roots{result.analysis_frame.node,result.observer.history.node};
    for(const auto& method:result.methods)for(const auto& output:method.outputs){
        roots.push_back(output.port.node);
        if(output.gate.node>=0)roots.push_back(output.gate.node);
        if(output.snapshot.node>=0)roots.push_back(output.snapshot.node);
    }
    retain_dependencies(result.graph.graph,roots);
}
}
void retain_dependencies(domain::NumericProcessingGraph& graph,std::span<const domain::NodeId> roots) {
    std::set<domain::NodeId> retained(roots.begin(),roots.end());
    while(include_ancestors(graph,retained)){}
    std::erase_if(graph.nodes,[&](const auto& node){return !retained.contains(node.id);});
    std::erase_if(graph.edges,[&](const auto& edge){return !retained.contains(edge.from) || !retained.contains(edge.to);});
    std::erase_if(graph.configuration_bindings,[&](const auto& binding){return !retained.contains(binding.from) || !retained.contains(binding.to);});
}
Composition make(const Config& config) {
    if(!rhythm_frontend::valid_profile(config.frontend))throw std::invalid_argument("FullComparison frontend profile");
    if(!config.aubio_btrack_pair && config.aubio_acf!=AubioAcfArm::Automatic && config.aubio_acf!=AubioAcfArm::EveryWindow)
        throw std::invalid_argument("Private Aubio autocorrelation requires the Aubio/BTrack pair");
    auto result=prepare_frontend(config);
    if(!config.aubio_btrack_pair)detail::append_librosa(result,config);
    detail::append_aubio_btrack(result,config);
    detail::reuse_identical_aubio(result);
    if(config.aubio_btrack_pair){retain_aubio_btrack_pair(result);return result;}
    detail::append_madmom(result,config);detail::append_essentia(result,config);return result;
}
NumericExampleGraph finish_example(Composition&& result) {
    const auto title=result.configuration.aubio_btrack_pair?"FullComparison: Aubio and BTrack":"FullComparison: all classical methods";
    return {"full-comparison-v1",title,result.graph.finish()};
}
NumericExampleGraph example(const Config& config) {return finish_example(make(config));}
}
