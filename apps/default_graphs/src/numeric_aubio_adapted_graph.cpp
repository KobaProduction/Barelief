// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_graph_adapters/preset_stage.h>
#include <core_app/numeric_adapted_reference_graphs.h>
#include "adapted_reference_builder.h"
#include <rhythm_graph_adapters/composition.h>
#include <rhythm_graph_adapters/descriptor_composition.h>
#include <rhythm_graph_adapters/event_composition.h>
#include <rhythm_graph_adapters/pcm_stage_composition.h>
#include <rhythm_graph_adapters/stage_ports.h>
#include <domain/numeric/array_processing_ports.h>
#include <domain/numeric/correlation_ports.h>
#include <cmath>
#include <limits>

namespace aubio_adapted {
namespace {
using graph_core::preset_graph::literal;
using namespace domain;using namespace graph_core::frames;using namespace rhythm_graph_adapters::preset;
using namespace rhythm_graph_adapters;using namespace adapted_reference_builder;using examples::transform;
void magnitude(examples::Builder& b,NodeId id,rhythm_frontend::Port raw,const rhythm_frontend::Profile& p,AubioRecipe c) {
    stage(b,id,"OnsetMagnitude",rhythm_graph_adapters::preset::PortStage::Spectral,transform({{"whiten",c.whitening},{"compression",literal(c.compression)},
        {"frame_period_s",literal(float(p.hop_samples)/float(p.sample_rate))},
        {"relax_time_s",literal(c.whitening_config.relax_time_s)},{"floor",literal(c.whitening_config.floor)}}),{{raw}});
}
void descriptor(examples::Builder& b,NodeId id,NodeId mag,rhythm_frontend::Port phase,AubioDescriptor method) {
    const auto parameters=transform({{"method",literal(descriptor_parameter(method))},{"preserve_source_extent",true}});
    if(method==AubioDescriptor::Complex || method==AubioDescriptor::Phase || method==AubioDescriptor::WeightedPhase)
        stage(b,id,"OnsetDescriptor",rhythm_graph_adapters::preset::PortStage::Descriptor,parameters,{{{mag,0}},{phase,1}});
    else stage(b,id,"OnsetDescriptor",rhythm_graph_adapters::preset::PortStage::Descriptor,parameters,{{{mag,0}}});
}
struct Branch {
    NodeId magnitude,descriptor,peak,silence;
    AubioDescriptor method;
    AubioRecipe settings;
};
bool same_magnitude(const AubioRecipe& a,const AubioRecipe& b) noexcept {
    return a.whitening==b.whitening && a.compression==b.compression &&
        a.whitening_config.relax_time_s==b.whitening_config.relax_time_s && a.whitening_config.floor==b.whitening_config.floor;
}
AubioDescriptor descriptor_method(AubioDescriptor method) noexcept {return method==AubioDescriptor::OldDefault?AubioDescriptor::FrequencyContent:method;}
domain::ProcessingParameterValue integer(std::size_t value){return literal(std::uint64_t(value));}
NumericArray reversed_indices(std::size_t count) {
    NumericArray indices;indices.values.resize(count);
    for(std::size_t i=0;i<count;++i)indices.values[i]=float(count-i-1);
    return indices;
}
TransformProcessingParameters smoothing() {
    const auto coeff=[](std::span<const float> values){return NumericArray{{values.begin(),values.end()}};};
    const auto coefficients=aubio_smoothing();
    return transform({{"numerator",coeff(coefficients.numerator)},{"denominator",coeff(coefficients.denominator)},
        {"form",integer(1)},{"subnormal",integer(0)},{"state_policy",integer(1)},
        {"input_zero_threshold",literal(std::nextafter(2e-42f,std::numeric_limits<float>::infinity()))}});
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
    stage(b,id,"AdaptivePeakPicker",rhythm_graph_adapters::preset::PortStage::Event,transform({{"threshold",literal(threshold)},{"preserve_source_extent",true},
        {"pre",literal(std::uint64_t(c.picker_pre))},{"post",literal(std::uint64_t(c.picker_post))}}),{{{smoothed,0}}});
}
Branch onset_branch(examples::Builder& b,NodeId id,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,
    const Config& c,AubioDescriptor method,AubioRecipe recipe,const Branch* reuse=nullptr) {
    Branch out{id,id+1,id+2,id+3,descriptor_method(method),recipe};
    if(reuse && same_magnitude(recipe,reuse->settings))out.magnitude=reuse->magnitude;
    else magnitude(b,out.magnitude,f.magnitude,p,recipe);
    if(reuse && out.magnitude==reuse->magnitude && out.method==reuse->method)out.descriptor=reuse->descriptor;
    else descriptor(b,out.descriptor,out.magnitude,f.phase,out.method);
    if(reuse && out.descriptor==reuse->descriptor && recipe.threshold==reuse->settings.threshold)out.peak=reuse->peak;
    else picker(b,out.peak,out.descriptor,c,recipe.threshold,id+16);
    if(reuse && recipe.silence_db==reuse->settings.silence_db)out.silence=reuse->silence;
    else stage(b,out.silence,"PcmSilence",rhythm_graph_adapters::preset::PortStage::Event,transform({{"threshold_db",literal(recipe.silence_db)},{"preserve_source_extent",true}}),{{f.unwindowed_pcm}});
    return out;
}
void decision(examples::Builder& b,NodeId id,const rhythm_frontend::Profile& p,AubioRecipe recipe,const Branch& branch) {
    const auto timing=aubio_onset_timing(recipe,p.hop_samples,float(p.sample_rate));
    if(!timing)throw std::invalid_argument("Adapted aubio onset timing");
    stage(b,id+4,"OnsetDecision",rhythm_graph_adapters::preset::PortStage::Event,transform({{"hop_samples",literal(std::uint64_t(p.hop_samples))},{"preserve_source_extent",true},
        {"delay_samples",literal(timing->delay_samples)},{"minimum_interval_samples",literal(timing->minimum_interval_samples)}}),{{{branch.peak,0}},{{branch.silence,0},1}});
}
void recency(examples::Builder& b,NodeId id,NodeId raw,std::size_t size,float rate,float preferred_bpm) {
    auto weights=aubio_context_weights(size,rate,preferred_bpm);
    if(!weights)throw std::invalid_argument("Adapted Aubio recency weights");
    b.chain(id,"ArrayLength",raw);
    b.chain(id+1,"ArrayFill",id,transform({{"size",integer(size)},{"values",NumericArray{std::move(*weights)}}}));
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
struct ContextGeometry {
    std::uint32_t size,refresh;
    bool supports_private_acf() const noexcept {return size==480 && refresh==12;}
};
ContextGeometry context_geometry(const rhythm_frontend::Profile& p,const Config& c) noexcept {
    const auto requested=rhythm_frontend::frames_for_seconds(c.context_seconds,p);
    return {(requested+3u)/4u*4u,rhythm_frontend::grid_refresh_frames(p)};
}
TransformProcessingParameters context_parameters(const rhythm_frontend::Profile& p,const Config& c,ContextGeometry geometry,float rate) {
    auto params=transform({{"hop_samples",literal(std::uint64_t(p.hop_samples))},
        {"preserve_source_extent",true},
        {"tracker_window",literal(std::uint64_t(geometry.size))},{"refresh_frames",literal(std::uint64_t(geometry.refresh))},
        {"frame_rate",literal(rate)},{"preferred_bpm",literal(c.preferred_bpm)},
        {"context_variance",literal(c.context_variance_seconds*rate)},{"min_period_frames",literal(c.min_period_seconds*rate)},
        {"tatums_per_beat",literal(std::uint64_t(c.tatums_per_beat))},{"poll_tatum",true}});
    if(c.due_only_autocorrelation)params.values.push_back({"due_only_autocorrelation",true});
    if(c.progressive_autocorrelation)params.values.push_back({"progressive_autocorrelation",true});
    return params;
}
void context_sequence(examples::Builder& b,NodeId id,NodeId raw,NodeId silent,
    std::size_t size,TransformProcessingParameters params,bool due_only) {
    const Link previous{{raw,0},context_sequence_ports::history_input}, silence{{silent,0},context_sequence_ports::silence};
    const Link weighted{{id+31,0},context_sequence_ports::reversed_weighted_history};
    if(due_only){
        stage(b,id+9,"ContextBeatSequence",PortStage::Pcm,std::move(params),{previous,silence,weighted});
        return;
    }
    correlate(b,id+32,raw,size);
    stage(b,id+9,"ContextBeatSequence",PortStage::Pcm,std::move(params),{previous,silence,weighted,
        {{id+32,0},context_sequence_ports::autocorrelation_input}});
}
void context(examples::Builder& b,NodeId id,const rhythm_frontend::Profile& p,const Config& c,const Branch& branch) {
    const auto geometry=context_geometry(p,c);
    const auto size=geometry.size;const float rate=float(p.sample_rate)/float(p.hop_samples);
    const bool private_acf=c.due_only_autocorrelation || c.progressive_autocorrelation;
    if(size<4 || size/4<geometry.refresh || (private_acf && !geometry.supports_private_acf()))
        throw std::invalid_argument("Adapted aubio context geometry");
    const auto raw=history(b,id+26,branch.peak,size);
    recency(b,id+28,raw,size,rate,c.preferred_bpm);
    context_sequence(b,id,raw,branch.silence,size,context_parameters(p,c,geometry,rate),private_acf);
}
}
bool supports_private_autocorrelation(const rhythm_frontend::Profile& p,const Config& c) noexcept {
    return context_geometry(p,c).supports_private_acf();
}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& f,const rhythm_frontend::Profile& p,const Config& c,domain::NodeId id) {
    if(!rhythm_frontend::valid_profile(p) || !rhythm_frontend::matches_profile(b,f,p) || unsigned(c.method)>9 || unsigned(c.tempo_method)>9)throw std::invalid_argument("Adapted aubio profile");
    const auto onset=c.onset.value_or(aubio_descriptor_recipe(c.method)),tempo=c.tempo.value_or(aubio_descriptor_recipe(c.tempo_method));
    const auto first=onset_branch(b,id,f,p,c,c.method,onset);decision(b,id,p,onset,first);
    const auto second=onset_branch(b,id+5,f,p,c,c.tempo_method,tempo,&first);context(b,id,p,c,second);
    const auto history=rhythm_frontend::frames_for_seconds(c.history_seconds,p);if(!history)throw std::invalid_argument("Adapted aubio history duration");
    b.chain(id+10,"Window",first.descriptor,transform({{"size",literal(std::uint64_t(history))}}));
    b.chain(id+11,"Window",second.peak,transform({{"size",literal(std::uint64_t(history))}}),2);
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
