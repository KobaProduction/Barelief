#include <rhythm_graph_adapters/preset_stage.h>
#include "essentia_graph_parts.h"
#include <rhythm_graph_adapters/essentia_ports.h>
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_essentia_adapted_graph.h>
#include <rhythm_graph_adapters/essentia_composition.h>
#include <rhythm_graph_adapters/tracking_composition.h>
#include <rhythm_graph_adapters/sequence_source_composition.h>
#include <rhythm_graph_adapters/batch_composition.h>
#include <rhythm_graph_adapters/composition.h>
#include <stdexcept>
namespace essentia_adapted {
namespace {
using graph_core::preset_graph::literal;
using namespace domain;using namespace graph_core::frames;using rhythm_frontend::Port;using rhythm_frontend::Profile;
using Maker=rhythm_graph_adapters::preset::ContractStage;
Port stage(examples::Builder& b,NodeId id,std::string_view name,Maker make,TransformProcessingParameters parameters,std::initializer_list<Port> sources) {
    std::vector<OwnedProcessingContract> contracts;for(auto source:sources)contracts.push_back(b.output(source.node,source.port));
    ConfiguredProcessingNode node;
    if(make_stage(make,id,name,contracts,std::move(parameters),b.limits,node)!=Status::ok)
        throw std::runtime_error("Adapted Essentia stage "+std::string(name));
    b.graph.nodes.push_back(std::move(node));PortId port=0;
    for(auto source:sources)b.connect(source.node,id,source.port,port++);
    return {id,0};
}
TransformProcessingParameters parameters(const Profile& p) {
    return examples::transform({{"sample_rate",literal(float(p.sample_rate))},{"fft_size",literal(std::uint64_t(p.fft_size))},
        {"hop_samples",literal(std::uint64_t(p.hop_samples))},{"frame_rate",literal(float(p.sample_rate)/float(p.hop_samples))}});
}
void scalar_setting(TransformProcessingParameters& p,std::string key,double value) {p.values.push_back({std::move(key),literal(float(value))});}
Port snapshot(examples::Builder& b,NodeId id,Port source,std::uint32_t frames,std::uint32_t refresh) {
    const auto scalar=std::get<NumericContract>(describe(b.output(source.node,source.port))).shape.rank==Rank::Scalar;
    b.chain(id,scalar?"NumberAccumulator":"Spectrogram",source.node,HistoryProcessingParameters{frames,true},source.port);
    b.chain(id+1,"FrameStride",id,examples::transform({{"every_n",literal(std::uint64_t(refresh))},
        {"offset",literal(std::uint64_t(refresh-1))},{"materialize",true}}));return {id+1,0};
}
Port reindex(examples::Builder& b,NodeId id,Port source,std::size_t first,std::size_t count) {
    NumericArray indices;for(std::size_t i=0;i<count;++i)indices.values.push_back(float(first+i));
    b.chain(id,"IndexExtract",source.node,examples::transform({{"mode",literal(std::uint64_t{1})},{"indices",std::move(indices)}}),source.port);return {id,0};
}
Port interval(examples::Builder& b,NodeId id,std::string_view kind,Port input,TransformProcessingParameters p={}) {
    ConfiguredProcessingNode n;
    if(rhythm_graph_adapters::preset::make_interval_stage(id,kind,b.output(input.node,input.port),std::move(p),b.limits,n)!=Status::ok)throw std::runtime_error("Adapted Essentia interval stage "+std::string(kind));
    b.graph.nodes.push_back(std::move(n));b.connect(input.node,id,input.port);return {id,0};
}
Port pcm_snapshot(examples::Builder& b,Port input,NodeId id,std::uint32_t refresh) {
    b.chain(id,"FrameStride",input.node,examples::transform({{"every_n",literal(std::uint64_t(refresh))},
        {"offset",literal(std::uint64_t(refresh-1))},{"materialize",true}}),input.port);return {id,0};
}
void beats(examples::Builder& b,Ports& out,const Profile& p,NodeId id,double context) {
    using namespace rhythm_graph_adapters;
    auto readiness=parameters(p);scalar_setting(readiness,"minimum_time",context);
    readiness.values.push_back({"empty_silent_curves",true});
    const auto barrier=stage(b,id-1,"EssentiaCandidateInputs",rhythm_graph_adapters::preset::ContractStage::Essentia,readiness,
        {out.odfs[0],out.odfs[1],out.odfs[2],out.odfs[3],out.odfs[4]});
    out.readiness={barrier.node,5};
    for(std::size_t i=0;i<5;++i){
        const auto target=id+NodeId(i);
        essentia_graph::candidate_at(b,barrier.node,PortId(i),target,id+110+NodeId(23*i),float(p.sample_rate)/p.hop_samples,1);
        out.candidates[i]={target,PortId(RenewalOutput::Times)};
    }
    NumericArray offsets;offsets.values={0,0,0,0,-5.f/(float(p.sample_rate)/float(p.hop_samples))};
    out.agreement=stage(b,id+5,"EssentiaAgreement",rhythm_graph_adapters::preset::ContractStage::Essentia,examples::transform({{"minimum_time",literal(5.f)},{"time_offsets_seconds",std::move(offsets)}}),
        {out.candidates[0],out.candidates[1],out.candidates[2],out.candidates[3],out.candidates[4]});
    out.degara=stage(b,id+6,"BeatIntervalSummary",rhythm_graph_adapters::preset::ContractStage::SequenceSource,{}, {out.candidates[0]});
    out.multifeature=stage(b,id+7,"BeatIntervalSummary",rhythm_graph_adapters::preset::ContractStage::SequenceSource,examples::transform({{"paired_confidence",true}}),
        {out.agreement,{out.agreement.node,1}});
}
void legacy(examples::Builder& b,Ports& out,const Profile& p,const Options& options,NodeId id,std::uint32_t frames,std::uint32_t refresh) {
    const auto energy=snapshot(b,id+13,{out.features.node,12},frames,refresh);
    for(std::size_t i=0;i<3;++i){
        Port features{out.features.node,8};
        if(i)features=reindex(b,id+NodeId(i*4),features,i==1?0:3,i==1?3:8);
        const auto rows=snapshot(b,id+NodeId(i*4)+1,features,frames,refresh);
        auto settings=parameters(p);scalar_setting(settings,"period_seconds",options.legacy_period_seconds);
        scalar_setting(settings,"update_seconds",p.grid_refresh_seconds);
        const auto columns=i==0?11u:i==1?3u:8u;
        settings.values.push_back({"maximum_matches",literal(std::uint64_t(frames)*(frames+1)*columns/2)});
        out.legacy[i]=stage(b,id+NodeId(i*4)+3,"EssentiaSharedLegacy",rhythm_graph_adapters::preset::ContractStage::Essentia,settings,{rows,energy});
    }
}
void onset_tempos(examples::Builder& b,Ports& out,const Profile& p,const Options& options,NodeId id,std::uint32_t frames,std::uint32_t refresh) {
    using namespace rhythm_graph_adapters;
    const auto rate=snapshot(b,id,{out.features.node,5},frames,refresh);
    out.onset_rate_standard=stage(b,id+2,"EssentiaSharedOnsetRate",rhythm_graph_adapters::preset::ContractStage::Essentia,parameters(p),{rate,out.pcm_snapshot});
    auto settings=parameters(p);settings.values.push_back({"streaming",true});
    out.onset_rate_streaming=stage(b,id+3,"EssentiaSharedOnsetRate",rhythm_graph_adapters::preset::ContractStage::Essentia,settings,
        {out.onset_rate_standard,rate,{out.onset_rate_standard.node,3}});
    const auto pulse=snapshot(b,id+4,{out.features.node,6},frames,refresh);
    settings=parameters(p);scalar_setting(settings,"window_seconds",options.pulse_window_seconds);scalar_setting(settings,"update_seconds",p.grid_refresh_seconds);
    out.pulse_tempo=stage(b,id+6,"EssentiaSharedPulseTempo",rhythm_graph_adapters::preset::ContractStage::Essentia,settings,{pulse});
    out.pulse_diagnostics={out.pulse_tempo.node,3};
    out.loop_tempo=stage(b,id+7,"EssentiaSharedLoopDecision",rhythm_graph_adapters::preset::ContractStage::Essentia,parameters(p),{out.pcm_snapshot,out.pulse_tempo,pulse});
    const auto trajectory=snapshot(b,id+8,{out.features.node,7},frames,refresh);
    out.trajectory=stage(b,id+10,"EssentiaSharedTrajectory",rhythm_graph_adapters::preset::ContractStage::Essentia,parameters(p),{trajectory});
    if(options.diagnostics)out.danceability=stage(b,id+11,"EssentiaSharedDanceability",rhythm_graph_adapters::preset::ContractStage::Essentia,parameters(p),{out.pcm_snapshot,pulse});
}
void helpers(examples::Builder& b,Ports& out,const Profile& p,NodeId id,std::uint32_t frames,std::uint32_t refresh) {
    using namespace rhythm_graph_adapters;
    const auto bands=snapshot(b,id,{out.features.node,9},frames,refresh);
    const auto novelty=stage(b,id+2,"EssentiaAdaptedBandNovelty",rhythm_graph_adapters::preset::ContractStage::Batch,parameters(p),{bands});
    out.novelty_histogram=stage(b,id+3,"EssentiaAdaptedNoveltyHistogram",rhythm_graph_adapters::preset::ContractStage::Batch,parameters(p),{novelty});
    out.fixed_candidates=stage(b,id+4,"EssentiaAdaptedFixedTempo",rhythm_graph_adapters::preset::ContractStage::Batch,parameters(p),{novelty});
    out.harmonic_candidates=interval(b,id+5,"HarmonicTempoCandidates",{out.multifeature.node,3});
    out.tempo_changes=interval(b,id+6,"TempoChangeSections",out.agreement);
    out.beat_histogram=interval(b,id+7,"BeatIntervalHistogram",{out.multifeature.node,2});
}
void feature_streams(examples::Builder& b,Ports& out,const rhythm_frontend::Ports& input,const Profile& p,NodeId id,std::uint32_t frames,std::uint32_t refresh) {
    using namespace rhythm_graph_adapters;
    auto settings=parameters(p);settings.values.push_back({"maximum_frames",literal(std::uint64_t(frames))});
    settings.values.push_back({"hop",literal(std::uint64_t(refresh))});
    out.features=stage(b,id,"EssentiaSharedFeatures",rhythm_graph_adapters::preset::ContractStage::Essentia,settings,{input.magnitude,input.phase,input.unwindowed_pcm});out.event_offsets={id,11};
    for(std::size_t i=0;i<3;++i)out.odfs[i]=snapshot(b,id+10+NodeId(2*i),{id,PortId(i)},frames,refresh);
    out.odfs[4]=snapshot(b,id+16,{id,3},frames,refresh);
    const auto erb=snapshot(b,id+18,{id,4},frames,refresh);
    out.odfs[3]=stage(b,id+20,"EssentiaAdaptedBandEmphasis",rhythm_graph_adapters::preset::ContractStage::Batch,parameters(p),{erb});
    out.global_information=out.odfs[4];out.global_emphasis=out.odfs[3];
 }
void valid_ids(const examples::Builder& b,NodeId id) {
    if(id<0 || id>INT32_MAX-255)throw std::invalid_argument("Adapted Essentia node ID range");
    for(const auto& node:b.graph.nodes)if(node.id>=id && node.id<=id+255)throw std::invalid_argument("Adapted Essentia node IDs overlap existing graph");
}

}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& input,const Profile& p,const Options& options,NodeId id) {
    using namespace rhythm_graph_adapters;
    if(!rhythm_frontend::matches_profile(b,input,p))throw std::invalid_argument("Adapted Essentia physical frontend/profile mismatch");
    valid_ids(b,id);
    const auto frames=rhythm_frontend::frames_for_seconds(options.context_seconds,p),refresh=rhythm_frontend::grid_refresh_frames(p);
    if(!frames || !refresh || frames>65536 || options.legacy_period_seconds>options.context_seconds)
        throw std::invalid_argument("Adapted Essentia explicit durations/profile");
    Ports out;
    feature_streams(b,out,input,p,id,frames,refresh);
    beats(b,out,p,id+30,options.context_seconds);legacy(b,out,p,options,id+50,frames,refresh);
    out.pcm_snapshot=pcm_snapshot(b,{out.features.node,13},id+70,refresh);
    onset_tempos(b,out,p,options,id+80,frames,refresh);
    if(options.tempo_helpers)helpers(b,out,p,id+110,frames,refresh);
    return out;
}
NumericExampleGraph example(const Profile& p,const Options& options) {
    auto b=rhythm_frontend::make(p);
    b.limits.frame.max_elements=std::max(std::size_t{2097152},b.limits.frame.max_elements);
    b.limits.frame.max_payload_bytes=std::max(std::size_t{8388608},b.limits.frame.max_payload_bytes);
    append(b,rhythm_frontend::endpoints(),p,options);
    b.graph.graph_id="essentia-adapted-classical";
    return {"essentia-adapted-classical","Essentia: shared spectral classical family",b.finish()};
}
}
