// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_adapted_reference_graphs.h>
#include "adapted_reference_builder.h"
#include <rhythm_graph_adapters/composition.h>
#include <rhythm_graph_adapters/descriptor_composition.h>
#include <rhythm_graph_adapters/event_composition.h>
#include <rhythm_graph_adapters/pcm_stage_composition.h>
#include <rhythm_reference_ports/context_beat_sequence.h>
#include <rhythm_reference_ports/adaptive_peak_picker.h>
#include <rhythm_graph_adapters/stage_ports.h>
#include <domain/numeric/array_processing_ports.h>
#include <domain/numeric/correlation_ports.h>
#include <cmath>
#include <limits>

namespace aubio_adapted {
namespace {
using namespace domain;using namespace signal_contracts;using namespace rhythm_reference_ports;
using namespace rhythm_graph_adapters;using namespace adapted_reference_builder;using examples::transform;
void magnitude(examples::Builder& b,NodeId id,rhythm_frontend::Port raw,const rhythm_frontend::Profile& p,OnsetRecipeParameters c) {
    stage(b,id,"OnsetMagnitude",make_spectral_operation_node,transform({{"whiten",c.whitening},{"compression",NumericLiteral{c.compression}},
        {"frame_period_s",NumericLiteral{float(p.hop_samples)/float(p.sample_rate)}},
        {"relax_time_s",NumericLiteral{c.whitening_config.relax_time_s}},{"floor",NumericLiteral{c.whitening_config.floor}}}),{{raw}});
}
void descriptor(examples::Builder& b,NodeId id,NodeId mag,rhythm_frontend::Port phase,OnsetRecipe method) {
    const auto parameters=transform({{"method",NumericLiteral{std::uint64_t(method)}},{"preserve_source_extent",true}});
    if(method==OnsetRecipe::Complex || method==OnsetRecipe::Phase || method==OnsetRecipe::WeightedPhase)
        stage(b,id,"OnsetDescriptor",make_descriptor_operation_node,parameters,{{{mag,0}},{phase,1}});
    else stage(b,id,"OnsetDescriptor",make_descriptor_operation_node,parameters,{{{mag,0}}});
}
struct Branch {
    NodeId magnitude,descriptor,peak,silence;
    OnsetRecipe method;
    OnsetRecipeParameters settings;
};
bool same_magnitude(const OnsetRecipeParameters& a,const OnsetRecipeParameters& b) noexcept {
    return a.whitening==b.whitening && a.compression==b.compression &&
        a.whitening_config.relax_time_s==b.whitening_config.relax_time_s && a.whitening_config.floor==b.whitening_config.floor;
}
OnsetRecipe descriptor_method(OnsetRecipe method) noexcept {return method==OnsetRecipe::OldDefault?OnsetRecipe::FrequencyContent:method;}
NumericLiteral integer(std::size_t value){return NumericLiteral{std::uint64_t(value)};}
NumericArray reversed_indices(std::size_t count) {
    NumericArray indices;indices.values.resize(count);
    for(std::size_t i=0;i<count;++i)indices.values[i]=float(count-i-1);
    return indices;
}
TransformProcessingParameters smoothing() {
    const auto coeff=[](std::span<const float> values){return NumericArray{{values.begin(),values.end()}};};
    return transform({{"numerator",coeff(adaptive_peak_numerator)},{"denominator",coeff(adaptive_peak_denominator)},
        {"form",integer(1)},{"subnormal",integer(0)},{"state_policy",integer(1)},
        {"input_zero_threshold",NumericLiteral{std::nextafter(2e-42f,std::numeric_limits<float>::infinity())}}});
}
void reverse(examples::Builder& b,NodeId id,NodeId input,std::size_t count) {
    b.chain(id,"IndexExtract",input,transform({{"mode",integer(1)},{"indices",reversed_indices(count)}}));
}
NodeId smooth(examples::Builder& b,NodeId id,NodeId descriptor,std::size_t count) {
    b.chain(id,"Window",descriptor,transform({{"size",integer(count)}}));
    b.chain(id+1,"RecursiveFilter",id,smoothing());
    reverse(b,id+2,id+1,count);
    b.chain(id+3,"RecursiveFilter",id+2,smoothing());
    reverse(b,id+4,id+3,count);
    return id+4;
}
void picker(examples::Builder& b,NodeId id,NodeId input,const Config& c,float threshold,NodeId first) {
    const auto smoothed=smooth(b,first,input,c.picker_pre+c.picker_post+1);
    stage(b,id,"AdaptivePeakPicker",make_event_operation_node,transform({{"threshold",NumericLiteral{threshold}},{"preserve_source_extent",true},
        {"pre",NumericLiteral{std::uint64_t(c.picker_pre)}},{"post",NumericLiteral{std::uint64_t(c.picker_post)}}}),{{{smoothed,0}}});
}
Branch onset_branch(examples::Builder& b,NodeId id,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,
    const Config& c,OnsetRecipe method,OnsetRecipeParameters recipe,const Branch* reuse=nullptr) {
    Branch out{id,id+1,id+2,id+3,descriptor_method(method),recipe};
    if(reuse && same_magnitude(recipe,reuse->settings))out.magnitude=reuse->magnitude;
    else magnitude(b,out.magnitude,f.magnitude,p,recipe);
    if(reuse && out.magnitude==reuse->magnitude && out.method==reuse->method)out.descriptor=reuse->descriptor;
    else descriptor(b,out.descriptor,out.magnitude,f.phase,out.method);
    if(reuse && out.descriptor==reuse->descriptor && recipe.threshold==reuse->settings.threshold)out.peak=reuse->peak;
    else picker(b,out.peak,out.descriptor,c,recipe.threshold,id+16);
    if(reuse && recipe.silence_db==reuse->settings.silence_db)out.silence=reuse->silence;
    else stage(b,out.silence,"PcmSilence",make_event_operation_node,transform({{"threshold_db",NumericLiteral{recipe.silence_db}},{"preserve_source_extent",true}}),{{f.unwindowed_pcm}});
    return out;
}
void decision(examples::Builder& b,NodeId id,const rhythm_frontend::Profile& p,OnsetRecipeParameters recipe,const Branch& branch) {
    OnsetDecisionConfig timing;if(!onset_decision_parameters(recipe,p.hop_samples,float(p.sample_rate),timing))throw std::invalid_argument("Adapted aubio onset timing");
    stage(b,id+4,"OnsetDecision",make_event_operation_node,transform({{"hop_samples",NumericLiteral{std::uint64_t(p.hop_samples)}},{"preserve_source_extent",true},
        {"delay_samples",NumericLiteral{timing.delay_samples}},{"minimum_interval_samples",NumericLiteral{timing.minimum_interval_samples}}}),{{{branch.peak,0}},{{branch.silence,0},1}});
}
void recency(examples::Builder& b,NodeId id,NodeId raw,std::size_t size,ContextBeatTrackerConfig config) {
    NumericArray weights;weights.values.resize(size);
    if(!context_detection_weights(config,weights.values))throw std::invalid_argument("Adapted Aubio recency weights");
    b.chain(id,"ArrayLength",raw);
    b.chain(id+1,"ArrayFill",id,transform({{"size",integer(size)},{"values",std::move(weights)}}));
    b.add(id+2,"ArrayMultiply");b.connect(raw,id+2);b.connect(id+1,id+2,0,1);b.derive(id+2);
    reverse(b,id+3,id+2,size);
}
NodeId history(examples::Builder& b,NodeId id,NodeId trigger,std::size_t size) {
    b.chain(id,"Window",trigger,transform({{"size",integer(size+1)}}),peak_picker_ports::thresholded);
    b.chain(id+1,"IndexExtract",id,transform({{"mode",integer(1)},{"length",integer(size)}}));
    return id+1;
}
void correlate(examples::Builder& b,NodeId id,NodeId source,std::size_t size) {
    b.add(id,"DirectCorrelation",transform({{"lags",integer(size)},{"normalization",integer(1)}}));
    b.connect(source,id,processing_output,PortId(CorrelationInput::Reference));
    b.connect(source,id,processing_output,PortId(CorrelationInput::Compared));
    b.derive(id);
}
void context(examples::Builder& b,NodeId id,const rhythm_frontend::Profile& p,const Config& c,const Branch& branch) {
    const auto requested=rhythm_frontend::frames_for_seconds(c.context_seconds,p);
    const auto size=(requested+3u)/4u*4u;const float rate=float(p.sample_rate)/float(p.hop_samples);
    if(!requested || size<4 || size/4<rhythm_frontend::grid_refresh_frames(p))throw std::invalid_argument("Adapted aubio context geometry");
    const auto raw=history(b,id+26,branch.peak,size);
    ContextBeatTrackerConfig tracker;tracker.window=size;tracker.frame_rate=rate;tracker.preferred_bpm=c.preferred_bpm;
    recency(b,id+28,raw,size,tracker);correlate(b,id+32,raw,size);
    stage(b,id+9,"ContextBeatSequence",make_pcm_stage_node,transform({{"hop_samples",NumericLiteral{std::uint64_t(p.hop_samples)}},
        {"preserve_source_extent",true},
        {"tracker_window",NumericLiteral{std::uint64_t(size)}},{"refresh_frames",NumericLiteral{std::uint64_t(rhythm_frontend::grid_refresh_frames(p))}},
        {"frame_rate",NumericLiteral{rate}},{"preferred_bpm",NumericLiteral{c.preferred_bpm}},
        {"context_variance",NumericLiteral{c.context_variance_seconds*rate}},{"min_period_frames",NumericLiteral{c.min_period_seconds*rate}},
        {"tatums_per_beat",NumericLiteral{std::uint64_t(c.tatums_per_beat)}},{"poll_tatum",true}}),{{{raw,0},context_sequence_ports::history_input},
        {{branch.silence,0},context_sequence_ports::silence},{{id+31,0},context_sequence_ports::reversed_weighted_history},
        {{id+32,0},context_sequence_ports::autocorrelation_input}});
}
}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,domain::NodeId id) {
    if(!rhythm_frontend::valid_profile(p) || !rhythm_frontend::matches_profile(b,f,p) || unsigned(c.method)>9 || unsigned(c.tempo_method)>9)throw std::invalid_argument("Adapted aubio profile");
    const auto onset=c.onset.value_or(onset_recipe_parameters(c.method)),tempo=c.tempo.value_or(onset_recipe_parameters(c.tempo_method));
    const auto first=onset_branch(b,id,f,p,c,c.method,onset);decision(b,id,p,onset,first);
    const auto second=onset_branch(b,id+5,f,p,c,c.tempo_method,tempo,&first);context(b,id,p,c,second);
    const auto history=rhythm_frontend::frames_for_seconds(c.history_seconds,p);if(!history)throw std::invalid_argument("Adapted aubio history duration");
    b.chain(id+10,"Window",first.descriptor,transform({{"size",NumericLiteral{std::uint64_t(history)}}}));
    b.chain(id+11,"Window",second.peak,transform({{"size",NumericLiteral{std::uint64_t(history)}}}),2);
    return {{first.magnitude,0},{first.descriptor,0},{first.peak,0},{first.silence,0},{id+4,0},{second.magnitude,0},{second.descriptor,0},{second.peak,0},{second.silence,0},{id+9,0},{id+10,0},{id+11,0}};
}
examples::Builder make(const rhythm_frontend::Profile& p,const Config& c,std::uint32_t rate,std::uint32_t packet) {
    auto b=rhythm_frontend::make(p,rate,packet);b.graph.graph_id="aubio-adapted";append(b,rhythm_frontend::endpoints(),p,c);return b;
}
NumericExampleGraph example(const rhythm_frontend::Profile& p,const Config& c) {
    auto b=make(p,c);b.chain(12500,"ScalarMetricsView",12004,{},2);b.chain(12501,"ScalarMetricsView",12009,{},4);
    b.chain(12502,"VectorLineView",12009,{},10);b.chain(12503,"VectorLineView",12009,{},12);
    NumericExampleGraph out{"aubio-adapted","Aubio: shared PCM / nine onset recipes / context tempo",b.finish()};
    out.node_names={{12500,"Aubio accepted onset"},{12501,"Aubio context tempo, BPM"},{12502,"Aubio ACF"},{12503,"Aubio phase response"}};
    for(std::size_t i=0;i<out.graph.nodes.size();++i)out.positions.push_back({out.graph.nodes[i].id,double(i%8)*440,double(i/8)*420});
    return out;
}
}
