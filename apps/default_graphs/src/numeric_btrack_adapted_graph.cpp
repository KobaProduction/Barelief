// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_graph_adapters/preset_stage.h>
#include <core_app/numeric_adapted_reference_graphs.h>
#include "adapted_reference_builder.h"
#include <rhythm_graph_adapters/btrack_composition.h>

namespace btrack_adapted {
namespace {
using graph_core::preset_graph::literal;
using namespace domain;using namespace graph_core::frames;using namespace adapted_reference_builder;using examples::transform;
TransformProcessingParameters settings(const rhythm_frontend::Profile& p,const Config& c) {
    const auto history=rhythm_frontend::frames_for_seconds(c.context_seconds,p);
    if(!history)throw std::invalid_argument("Adapted BTrack context duration");
    return transform({{"sample_rate",literal(std::uint64_t(p.sample_rate))},{"hop_samples",literal(std::uint64_t(p.hop_samples))},
        {"frame_samples",literal(std::uint64_t(p.fft_size))},{"history_size",literal(std::uint64_t(history))},
        {"method",literal(rhythm_graph_adapters::preset::descriptor_parameter(c.method))},{"minimum_bpm",literal(c.minimum_bpm)},
        {"maximum_bpm",literal(c.maximum_bpm)},{"preferred_bpm",literal(c.preferred_bpm)},
        {"alpha",literal(c.alpha)},{"tightness",literal(c.tightness)},
        {"refresh_frames",literal(std::uint64_t(rhythm_frontend::grid_refresh_frames(p)))}});
}
}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,domain::NodeId id) {
    if(!rhythm_frontend::valid_profile(p) || !rhythm_frontend::matches_profile(b,f,p))throw std::invalid_argument("Adapted BTrack frontend profile");
    const auto s=settings(p,c);const auto maker=rhythm_graph_adapters::preset::PortStage::BTrack;
    if(unsigned(c.method)<2)stage(b,id,"AdaptedBTrackOnset",maker,s,{{f.unwindowed_pcm}});
    else stage(b,id,"AdaptedBTrackOnset",maker,s,{{f.magnitude},{f.phase,1}});
    b.chain(id+1,"NumberAccumulator",id,HistoryProcessingParameters{rhythm_frontend::frames_for_seconds(c.context_seconds,p)},2);
    b.chain(id+2,"FrameStride",id+1,transform({{"every_n",literal(std::uint64_t(rhythm_frontend::grid_refresh_frames(p)))},{"materialize",true}}));
    stage(b,id+3,"AdaptedBTrackHistoryResample",maker,s,{{{id+2,0}}});
    stage(b,id+4,"AdaptedBTrackCombObservation",maker,s,{{{id+3,0}}});
    auto prediction=s;
    if(c.tempo_update_receipt)prediction.values.push_back({"tempo_update_receipt",true});
    stage(b,id+5,"AdaptedBTrackBeatDecision",maker,prediction,{{{id,1}},{{id+4,0},1}});
    return {{id,0},{id+1,0},{id+2,0},{id+3,0},{id+4,0},{id+5,0}};
}
examples::Builder make(const rhythm_frontend::Profile& p,const Config& c,std::uint32_t rate,std::uint32_t packet) {
    auto b=rhythm_frontend::make(p,rate,packet);b.graph.graph_id="btrack-adapted";append(b,rhythm_frontend::endpoints(),p,c);return b;
}
NumericExampleGraph example(const rhythm_frontend::Profile& p,const Config& c) {
    auto b=make(p,c);b.chain(13500,"ScalarMetricsView",13005,{},1);b.chain(13501,"VectorLineView",13003);
    b.chain(13502,"VectorLineView",13004,{},2);b.chain(13503,"VectorLineView",13005,{},7);
    NumericExampleGraph out{"btrack-adapted","BTrack: shared PCM / ten ODFs / predictive tempo",b.finish()};
    out.node_names={{13500,"BTrack tempo, BPM"},{13501,"BTrack resampled ODF"},{13502,"BTrack ACF"},{13503,"BTrack tempo state"}};
    for(std::size_t i=0;i<out.graph.nodes.size();++i)out.positions.push_back({out.graph.nodes[i].id,double(i%8)*440,double(i/8)*420});
    return out;
}
}
