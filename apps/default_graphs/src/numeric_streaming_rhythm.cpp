#include <core_app/numeric_streaming_rhythm.h>
#include <domain/music/contracts.h>
#include <graph_core/processing_values.h>
#include <limits>
#include <stdexcept>
#include <utility>

namespace streaming_rhythm {
namespace {
using graph_core::preset_graph::literal;
namespace geometry=domain::streaming_rhythm_profile;
bool fixed_profile(const rhythm_frontend::Profile& p) noexcept {
    return p.sample_rate==geometry::analysis_rate_hz && p.fft_size==geometry::fft_size &&
        p.hop_samples==geometry::hop_samples && p.window_function==geometry::window_function &&
        p.periodic==geometry::periodic_window;
}
bool ids_available(const examples::Builder& b,domain::NodeId first) noexcept {
    if(first<0 || first==std::numeric_limits<domain::NodeId>::max())return false;
    for(const auto& node:b.graph.nodes)if(node.id==first || node.id==first+1)return false;
    return b.graph.nodes.size()+2<=b.limits.max_nodes;
}
bool note_ids_available(const examples::Builder& b,domain::NodeId first) noexcept {
    return first<=std::numeric_limits<domain::NodeId>::max()-5 && ids_available(b,first+4) &&
        b.graph.nodes.size()+4<=b.limits.max_nodes;
}
domain::NodeId append_note_lane(examples::Builder& b,const rhythm_frontend::Ports& frontend,
    const rhythm_frontend::Profile& profile,domain::NodeId first) {
    const auto notes=rhythm_frontend::append_note_spectrum(b,frontend,profile,frontend.useful_calibrated_amplitude,first+4);
    const auto concat=first+5;
    b.add(concat,"ArrayConcat");b.connect(first,concat);b.connect(notes.node,concat,notes.port,1);b.derive(concat);
    return concat;
}
domain::TransformProcessingParameters analyzer_parameters(const rhythm_frontend::Profile& profile,std::string_view tempo_refinement,
    std::uint64_t budget_ops,std::uint32_t refinement_period_frames,bool note_onset_lane) {
    auto params=examples::transform({{"feature_bins",literal(std::uint64_t{geometry::feature_bins})},
        {"feature_rate_fps",literal(std::uint64_t{geometry::feature_rate_fps})},{"sample_rate",literal(std::uint64_t(profile.sample_rate))},
        {std::string{domain::tempo_refinement_key},std::string{tempo_refinement}},{"budget_ops",literal(budget_ops)},
        {"refinement_period_frames",literal(std::uint64_t{refinement_period_frames})},
        {"feature_window_samples",literal(std::uint64_t(profile.fft_size))},{"feature_hop_samples",literal(std::uint64_t(profile.hop_samples))}});
    if(note_onset_lane)params.values.push_back({"note_onset_lane",true});
    return params;
}
}
Ports append(examples::Builder& b,const rhythm_frontend::Ports& frontend,const rhythm_frontend::Profile& profile,domain::NodeId first,
             std::string_view tempo_refinement,std::uint64_t budget_ops,std::uint32_t refinement_period_frames,bool note_onset_lane) {
    if(!fixed_profile(profile) || !ids_available(b,first) || b.limits.max_ports_per_node<domain::rhythm_output_count ||
        !rhythm_frontend::matches_profile(b,frontend,profile))
        throw std::invalid_argument("Streaming rhythm requires the declared36k/4096/H600 periodic-Hann shared frontend");
    if(note_onset_lane && !note_ids_available(b,first))throw std::invalid_argument("Streaming note lane requires two additional node IDs");
    const auto input=frontend.useful_calibrated_amplitude;
    b.chain(first,"RhythmFeatures",input.node,examples::transform({{"feature_bins",literal(std::uint64_t{geometry::feature_bins})},
        {"input_representation",std::string{"peak_amplitude"}}}),input.port);
    const auto packed=note_onset_lane?append_note_lane(b,frontend,profile,first):first;
    b.chain(first+1,"RhythmAnalyzer",packed,analyzer_parameters(profile,tempo_refinement,budget_ops,refinement_period_frames,note_onset_lane));
    b.connect(frontend.sample_rate.node,first+1,frontend.sample_rate.port,domain::target_sample_rate_input);b.derive(first+1);
    return {{first,0},{first+1,0}};
}
SharedGraph make_shared(std::uint32_t source_rate,std::uint32_t packet_samples,const Options& options) {
    const rhythm_frontend::Profile profile;
    auto builder=rhythm_frontend::make(profile,source_rate,packet_samples);
    builder.graph.graph_id="streaming-rhythm";
    const auto frontend=rhythm_frontend::endpoints();
    const auto streaming=append(builder,frontend,profile,12000,options.tempo_refinement,options.budget_ops,
        options.refinement_period_frames,options.note_onset_lane);
    return {std::move(builder),frontend,streaming};
}
rhythm_frontend::Port append_pcm_energy(examples::Builder& b,rhythm_frontend::Port raw,domain::NodeId first,
                                       std::optional<domain::NodeId> analyzer) {
    namespace values=graph_core::processing_values;
    const auto& contract=b.output(raw.node,raw.port);
    if(!ids_available(b,first) || !domain::rhythm_pcm_source_contract(contract))
        throw std::invalid_argument("PCM energy requires declared 48 kHz mono source intervals and two free node IDs");
    const auto count=literal(std::uint64_t(pcm_energy_block_samples));
    b.chain(first,"FrameBuffer",raw.node,examples::transform({{"size",count},{"hop_samples",count}}),raw.port);
    domain::ReduceProcessingParameters reduction;
    reduction.operation=domain::NumericReduction::RMS;
    values::set_reduction_policy(reduction,{values::PrecisionLoss::AllowDeclared});
    b.chain(first+1,"ScalarReduce",first,std::move(reduction));
    if(analyzer)b.connect(first+1,*analyzer,0,domain::rhythm_pcm_energy_input);
    return {first+1,0};
}
}
NumericExampleGraph numeric_streaming_rhythm_example() {
    auto [builder,frontend,streaming]=streaming_rhythm::make_shared();
    const auto rms=streaming_rhythm::append_pcm_energy(builder,{1,0},12002,streaming.analyzer.node);
    constexpr domain::NodeId metrics=12100,tempo_history=12101,tempo_view=12102,rms_view=12103;
    examples::add_rhythm_output_views(builder,streaming.analyzer.node,metrics,tempo_history,tempo_view);
    builder.chain(rms_view,"ScalarMetricsView",rms.node,{},rms.port);
    NumericExampleGraph example{"streaming-rhythm","Streaming rhythm analysis",builder.finish()};
    examples::describe_rhythm_metrics(example,metrics);
    example.node_names={{metrics,"Rhythm metrics"},{tempo_view,"Candidate tempo history"},{rms_view,"Input PCM RMS"}};
    example.scalar_names.push_back({rms_view,{"Input PCM RMS"}});
    example.initial_graph_node=metrics;
    return example;
}
