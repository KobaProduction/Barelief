// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <tuple>

namespace full_comparison::detail {
namespace {
using namespace domain;
bool equal_parameters(const ProcessingParameters& a,const ProcessingParameters& b) {
    const auto* x=std::get_if<TransformProcessingParameters>(&a);const auto* y=std::get_if<TransformProcessingParameters>(&b);
    if(x && y)return x->values.size()==y->values.size() && std::equal(x->values.begin(),x->values.end(),y->values.begin(),
        [](const auto& left,const auto& right){return left.key==right.key && left.value==right.value;});
    const auto* h=std::get_if<HistoryProcessingParameters>(&a);const auto* k=std::get_if<HistoryProcessingParameters>(&b);
    return h && k && h->capacity==k->capacity && h->filled_only==k->filled_only;
}
auto inputs(const NumericProcessingGraph& graph,NodeId id) {
    std::vector<std::tuple<PortId,NodeId,PortId>> result;
    for(const auto& edge:graph.edges)if(edge.to==id)result.emplace_back(edge.input_port,edge.from,edge.output_port);
    std::sort(result.begin(),result.end());return result;
}
void remap(Port& port,NodeId from,NodeId to) {if(port.node==from)port.node=to;}
void replace(Composition& c,NodeId from,NodeId to) {
    auto& graph=c.graph.graph;
    std::erase_if(graph.edges,[&](const auto& edge){return edge.to==from;});
    for(auto& edge:graph.edges)if(edge.from==from)edge.from=to;
    for(auto& m:c.methods)for(auto& output:m.outputs){remap(output.port,from,to);remap(output.snapshot,from,to);remap(output.gate,from,to);}
    std::erase_if(graph.nodes,[&](const auto& node){return node.id==from;});
}
bool aubio_node(const ConfiguredProcessingNode& node) {return node.id>=aubio_first_id && node.id<aubio_end_id;}
bool same_stage(const NumericProcessingGraph& graph,const ConfiguredProcessingNode& a,const ConfiguredProcessingNode& b) {
    return aubio_node(a) && aubio_node(b) && a.kind==b.kind && a.enabled==b.enabled && a.clock_node==b.clock_node &&
        a.outputs.size()==b.outputs.size() && equal_parameters(a.parameters,b.parameters) && inputs(graph,a.id)==inputs(graph,b.id);
}
}
void reuse_identical_aubio(Composition& c) {
    auto& graph=c.graph.graph;
    for(std::size_t i=0;i<graph.nodes.size();++i){
        for(std::size_t j=0;j<i;++j){
            if(!same_stage(graph,graph.nodes[j],graph.nodes[i]))continue;
            replace(c,graph.nodes[i].id,graph.nodes[j].id);--i;break;
        }
    }
}
}
