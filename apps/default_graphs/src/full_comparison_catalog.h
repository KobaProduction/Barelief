// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <algorithm>

namespace full_comparison::detail {
using rhythm_frontend::Port;
inline constexpr domain::NodeId aubio_first_id=13000,aubio_variant_stride=40,aubio_end_id=13400;
inline Port at(Port port,domain::PortId index) {return {port.node,index};}
inline Output value(std::string key,std::string semantic,Port port,std::string unit="values") {
    Output out;out.key=std::move(key);out.semantic=std::move(semantic);out.port=port;out.unit=std::move(unit);return out;
}
inline Output events(std::string key,std::string semantic,Port port,std::string basis,Port snapshot={}) {
    auto out=value(std::move(key),std::move(semantic),port,"seconds");out.time_basis=std::move(basis);out.snapshot=snapshot;
    if(out.time_basis=="snapshot_frames")out.unit="frames";
    if(out.time_basis=="absolute_samples")out.unit="samples";
    if(out.time_basis=="decision_flag" || out.time_basis=="snapshot_mask")out.unit="flags";
    out.policy=out.time_basis=="absolute_seconds" || out.time_basis=="absolute_samples" || out.time_basis=="decision_flag"?"incremental":"latest_snapshot";return out;
}
inline Method method(std::string family,std::string variant,std::string configuration="{}") {
    Method out;out.family=std::move(family);out.variant=std::move(variant);out.label=out.family+" / "+out.variant;
    out.configuration=std::move(configuration);return out;
}
inline void diagnostics(Method& method,const examples::Builder& graph,Port producer) {
    const auto found=std::find_if(graph.graph.nodes.begin(),graph.graph.nodes.end(),[&](const auto& node){return node.id==producer.node;});
    if(found==graph.graph.nodes.end())return;
    for(const auto& port:found->outputs){
        if(std::any_of(method.outputs.begin(),method.outputs.end(),[&](const auto& output){return output.port.node==producer.node && output.port.port==port.id;}))continue;
        method.outputs.push_back(value("diagnostic_"+std::to_string(producer.node)+"_"+std::to_string(port.id),"diagnostic",{producer.node,port.id}));
    }
}
inline void add(Composition& composition,Method method,std::initializer_list<Port> producers={}) {
    for(const auto port:producers)diagnostics(method,composition.graph,port);
    composition.methods.push_back(std::move(method));
}
void append_librosa(Composition&,const Config&);
void append_aubio_btrack(Composition&,const Config&);
void append_madmom(Composition&,const Config&);
void append_essentia(Composition&,const Config&);
void reuse_identical_aubio(Composition&);
}
