#include "state.h"

namespace dsp_kernels::rhythm::detail {
namespace {
bool preliminary_ambiguity(const Engine& e) noexcept {
    const auto& output=e.out;
    if(!output.candidate_count || output.candidates[0].score<e.cfg.score_threshold)return true;
    if(output.candidate_count>1 && output.candidates[0].score-output.candidates[1].score<e.cfg.score_margin)return true;
    return e.octave_decision().status==Status::Ambiguous;
}
void accept_features(Engine& e,const Frame& frame) noexcept {
    if(!frame.saturated){
        if(e.width)e.flux.push(e.out.activity,e.temporal?e.temporal->features:Lineage{});
        e.history_count=std::min(e.history_count+1,512U);
        std::copy_n(e.current_features.begin(),feature_count(frame),e.features.begin());
        e.width=unsigned(feature_count(frame));e.feature_format=frame.features.index();
    }
    e.profile=frame.profile;e.sample_rate=frame.sample_rate_hz;e.seq=frame.sequence;
    e.sample_index=frame.sample_index;e.t_obs=frame.t_obs;e.initialized=true;
    if(e.temporal && !frame.saturated){
        e.temporal->previous_features=e.temporal->mint(e.temporal->current);
        finish_lineage(e.temporal->previous_features,e.temporal->stages[1],e.temporal->preparation.policy.mapping);
    }
}
void publish_periodicity(Engine& e,bool use_acf) noexcept {
    if(use_acf)for(const auto& value:e.acf.span())e.out.periodicity=std::max(e.out.periodicity.value_or(0),value.score);
}

bool rank_preliminary(Engine& e,const Frame& frame,bool use_acf) noexcept {
    if(e.temporal)e.temporal->begin_rank();
    e.rank(frame.t_obs,use_acf);
    return preliminary_ambiguity(e);
}
void rank_final(Engine& e,const Frame& frame,bool use_acf,bool reuse) noexcept {
    if(reuse){
        if(e.temporal)e.temporal->reuse_rank_inputs();
    }else{
        if(e.temporal)e.temporal->begin_rank();
        e.rank(frame.t_obs,use_acf);
    }
    if(e.temporal)e.temporal->sealed()[1]=e.temporal->finish_rank(e.temporal->complete(StreamingStage::FinalRank));
    publish_periodicity(e,use_acf);
}

void observe_accepted_frame(Engine& e,const Frame& frame,std::span<const AccentSourceReceipt> sources) noexcept {
    begin_temporal_frame(e,frame);e.observe(frame,sources);e.track_changes();
    if(e.temporal)finish_temporal_tracking(e,e.temporal->complete(StreamingStage::Tracking));
    accept_features(e,frame);
}
bool fresh_acf(const Engine& e,const Frame& frame) noexcept {
    return e.last_heavy_obs && frame.t_obs-*e.last_heavy_obs<=e.cfg.max_age_s;
}
void prepare_adaptive_permission(Engine& e,bool fresh) noexcept {
    if(!e.cfg.adaptive_refinement)return;
    auto& state=e.adaptive_refinement;
    if(state.recovering || !fresh || e.out.activity>0 || e.out.event_count){
        state.period=1;state.stable_frames=0;e.refinement_phase=0;
    }
}
Frame refinement_permission(const Engine& e,const Frame& frame) noexcept {
    auto permitted=frame;
    if(e.mode!=TempoRefinementMode::RefineWhenNeeded || frame.budget_ops)return permitted;
    if(e.refinement_phase)permitted.budget_ops=0;
    else if(e.cfg.adaptive_refinement)permitted.budget_ops=e.cfg.default_budget_ops;
    return permitted;
}
bool refine_frame(Engine& e,const Frame& frame,bool use_acf) noexcept {
    const bool refine_when_needed=e.mode==TempoRefinementMode::RefineWhenNeeded;
    const bool ambiguous=!refine_when_needed || rank_preliminary(e,frame,use_acf);
    const auto receipt=refine_when_needed && e.temporal?e.temporal->complete(StreamingStage::PreliminaryRank):StageReceipt{};
    const auto permitted=refinement_permission(e,frame);
    const bool attempt=e.plan_refinement(permitted,ambiguous);
    if(attempt){
        if(refine_when_needed && e.temporal)e.temporal->finish_rank(receipt);
        e.refine(frame);
    }
    return attempt;
}
bool recovery_needed(const Engine& e,bool fresh) noexcept {
    const auto& out=e.out;
    if(!fresh || out.octave.status==Status::Ambiguous || out.change.present ||
        out.pending_primary_since || out.pending_subdivision_since)return true;
    // An empty successful, still usable ACF is evidence of no positive lag
    // here. Missing/failed ACF was already rejected by the fresh check.
    const bool quiet=!e.acf.count && out.activity==0 && !out.event_count && out.octave.status==Status::Unknown;
    const bool decided=out.tempo.status==Status::Determined && out.rhythm_grid.status==Status::Determined &&
        out.rhythm_grid.reason!=Reason::BTrackPhase;
    return !decided && !quiet;
}
void advance_phase(Engine& e,unsigned period) noexcept {
    if(++e.refinement_phase==period)e.refinement_phase=0;
}
void advance_adaptive_refinement(Engine& e,const AdaptiveRefinement& policy,bool fresh) noexcept {
    auto& state=e.adaptive_refinement;
    if(recovery_needed(e,fresh)){state={};e.refinement_phase=0;return;}
    state.recovering=false;
    if(state.stable_frames<policy.stable_frames)++state.stable_frames;
    if(state.stable_frames==policy.stable_frames && state.period<policy.maximum_period_frames){
        state.period=std::uint8_t(2u*state.period);state.stable_frames=0;e.refinement_phase=0;return;
    }
    advance_phase(e,state.period);
}
void seal_result(Engine& e,const Frame& frame,bool independent_accents) noexcept {
    const auto receipt=e.temporal->complete(StreamingStage::AnalyticalResult);
    const bool unbound_accents=frame.accents && !independent_accents && !e.temporal->input.explicit_accents_share_dependency;
    seal_temporal_output(e,receipt,unbound_accents,independent_accents);
    auto& context=e.contextual_accent;
    if(e.cfg.postdurational_accents && receipt.flags==7 && !receipt.reason && e.temporal->failure==StreamingReason::None &&
        (!context.output.salience || receipt.ns>=context.required_attack_ready_ns))context.output.result_ready_ns=receipt.ns;
}
}
void Engine::process(const Frame& frame,std::span<const AccentSourceReceipt> sources,const EnergyPhaseInput* energy,
    const AlternateGridInput* alternate,const SampleRelativeEnergyPhaseInput* sample_energy) noexcept {
    clear_output(out);const auto reset_reason=accept_source(frame);out.reset=reset_reason;
    observe_accepted_frame(*this,frame,sources);
    const bool pre_acf=fresh_acf(*this,frame);prepare_adaptive_permission(*this,pre_acf);
    const bool attempted=refine_frame(*this,frame,pre_acf);
    const bool use_acf=fresh_acf(*this,frame);
    rank_final(*this,frame,use_acf,mode==TempoRefinementMode::RefineWhenNeeded && !attempted);
    decide(frame,use_acf,energy,alternate,sample_energy);
    if(temporal)seal_result(*this,frame,!sources.empty());
    if(cfg.adaptive_refinement)advance_adaptive_refinement(*this,*cfg.adaptive_refinement,use_acf);
    else advance_phase(*this,cfg.refinement_period_frames);
}
}
namespace dsp_kernels::rhythm {
struct Analyzer::State:detail::Engine {
    detail::TemporalOwner owned_timing;
    std::unique_ptr<const AccentSourceBindings> accent_sources;
    State()=default;
    State(const State& other):detail::Engine(other),owned_timing(other.owned_timing),
        accent_sources(other.accent_sources?std::make_unique<AccentSourceBindings>(*other.accent_sources):nullptr){
        temporal=owned_timing.state;detail::bind_temporal(*this);
    }
};
namespace {
void record_clipping(ClippingStatistics& statistics,const Frame& frame) noexcept {
    const auto* values=std::get_if<1>(&frame.features);
    if(!values)return;
    std::uint64_t clipped=0;
    for(const float value:*values){
        statistics.maximum_before_clamp=std::max(statistics.maximum_before_clamp,value);
        if(value>1.f)++clipped;
    }
    if(!clipped)return;
    constexpr auto limit=std::numeric_limits<std::uint64_t>::max();
    if(statistics.clipped_frames<limit)++statistics.clipped_frames;
    statistics.clipped_values+=std::min(clipped,limit-statistics.clipped_values);
}

bool valid_onset_view(const Config& config) noexcept {
    if(!config.onset_feature_count)return !config.onset_local_peak_seed;
    return config.onset_feature_count==48 && config.feature_count==96 && config.feature_rate_fps==60 &&
        config.feature_hop_samples==600 && config.postdurational_accents && !config.onset_channel_count && !config.spectral_role_evidence;
}
bool valid_sample_energy_profile(const Config& config) noexcept {
    using namespace signal_contracts::streaming_rhythm_profile;
    return !config.sample_relative_energy_phase || (config.feature_count==feature_bins &&
        config.feature_rate_fps==feature_rate_fps && config.feature_hop_samples==hop_samples);
}
OnsetConfig onset_config(const Config& config) noexcept {
    OnsetConfig result;result.feature_count=config.onset_feature_count?config.onset_feature_count:config.feature_count;
    result.channel_count=config.onset_channel_count;result.channels=config.onset_channels;
    result.contrast_floor=config.onset_threshold;result.refractory_s=config.onset_refractory_s;
    result.min_positive_mass=float(config.onset_min_positive_u8)/255.f;
    result.local_peak_seed=config.onset_local_peak_seed;
    result.noise_multiplier=config.onset_noise_multiplier;return result;
}

bool prepare_onset_frontend(detail::Engine& engine,const Config& config) {
    return engine.onsets.prepare(onset_config(config)) &&
        engine.onset_fusion.prepare(std::max(1U,config.onset_channel_count),config.onset_merge_s);
}

void process_accepted_observation(detail::Engine& engine,const Frame& frame,
    std::span<const AccentSourceReceipt> sources,const EnergyPhaseInput* energy,const AlternateGridInput* alternate) noexcept {
    engine.process(frame,sources,energy,alternate);
    record_clipping(engine.clipping,frame);
    engine.temporal->completion={};
}

bool valid_onset_input(const Config& config,const Frame& frame) noexcept {
    if(frame.onset_features.size()!=config.onset_feature_count)return false;
    return frame.onset_features.empty() || (!frame.accents && std::all_of(frame.onset_features.begin(),frame.onset_features.end(),
        [](float value){return std::isfinite(value) && value>=0;}));
}
bool valid_observation_input(const detail::Engine* state,const Frame& frame) noexcept {
    if(!state || !state->temporal || frame.t_ready || frame.t_pub || !detail::valid_frame(frame))return false;
    if(detail::feature_count(frame)!=state->cfg.feature_count || state->event_sequence>UINT64_MAX-256 ||
        !valid_onset_input(state->cfg,frame))return false;
    if(state->cfg.spectral_role_evidence && (frame.accents || !std::holds_alternative<std::span<const float>>(frame.features)))return false;
    if(state->cfg.feature_hop_samples && frame.sample_rate_hz!=double(std::uint64_t(state->cfg.feature_hop_samples)*state->cfg.feature_rate_fps))return false;
    return true;
}
bool valid_accent_bindings(const AccentSourceBindings& sources) noexcept {
    const auto& a=sources[0];const auto& b=sources[1];
    return a.source_id && b.source_id && a.source_id!=b.source_id && a.provenance && b.provenance && a.provenance!=b.provenance &&
        a.group && b.group && a.group!=b.group;
}
bool verified_input(const DependencyTiming& dependency,StageReceipt ready,const ClockMappingRecord& mapping) noexcept {
    return complete_dependency(dependency) && dependency.context_generation && dependency.ticket &&
        dependency.accepted_source_end && dependency.mapping_ref==mapping.mapping_ref && ready.flags==7 && !ready.reason &&
        dependency.source_offer_ns<=ready.ns && mapping_reason(mapping,dependency.source_offer_ns)==TemporalReason::None &&
        mapping_reason(mapping,ready.ns)==TemporalReason::None;
}
bool lane_matches(const AccentSourceReceipt& receipt,const AccentSourceBinding& source,const Frame& frame) noexcept {
    return receipt.source==source && std::tie(receipt.epoch,receipt.profile,receipt.sequence,receipt.sample_index)==
        std::tie(frame.epoch,frame.profile,frame.sequence,frame.sample_index) && receipt.covered_through_s==frame.t_obs;
}
bool verified_lane(const AccentSourceReceipt& receipt,const AnalysisTimingInput& timing,const ClockMappingRecord& mapping) noexcept {
    if(!verified_input(receipt.dependency,receipt.materialized,mapping) || receipt.complete.flags!=7 || receipt.complete.reason ||
        receipt.materialized.ns>receipt.complete.ns || receipt.complete.ns>timing.input_ready.ns ||
        receipt.dependency.context_generation!=timing.dependency.context_generation || receipt.dependency.ticket==timing.dependency.ticket)return false;
    const auto ready=mapped_time(mapping,receipt.complete.ns);
    const auto support=signal_contracts::point_time_bounds(receipt.covered_through_s);
    const auto bound=support?signal_contracts::widen_time_bounds(*support,mapping.coordinate_error_s):std::nullopt;
    return ready && bound && ready->bounds.lower>=bound->upper;
}
bool complete_accent_batch(const Frame& frame,std::span<const AccentSourceReceipt> sources,const detail::Engine& engine) noexcept {
    std::array<unsigned,2> counts{};
    for(const auto& event:*frame.accents){
        if(!event.t_support || (engine.initialized && !frame.discontinuity && *event.t_support<=engine.t_obs))return false;
        if(detail::accent_from_source(event,sources[0].source))++counts[0];
        else if(detail::accent_from_source(event,sources[1].source))++counts[1];
        else return false;
    }
    return counts[0]==sources[0].event_count && counts[1]==sources[1].event_count;
}
bool valid_independent_input(const detail::Engine& engine,const AccentSourceBindings& bindings,const Frame& frame,
    const AnalysisTimingInput& timing,std::span<const AccentSourceReceipt> sources) noexcept {
    const auto& mapping=engine.temporal->preparation.policy.mapping;
    if(sources.size()!=bindings.size() || !frame.accents || frame.saturated || timing.explicit_accents_share_dependency ||
        frame.epoch!=mapping.source_epoch || !verified_input(timing.dependency,timing.input_ready,mapping))return false;
    if(engine.initialized && (frame.sequence<=engine.seq || frame.sample_index<=engine.sample_index || frame.t_obs<=engine.t_obs))return false;
    for(std::size_t i=0;i<bindings.size();++i)
        if(!lane_matches(sources[i],bindings[i],frame) || !verified_lane(sources[i],timing,mapping))return false;
    return sources[0].dependency.ticket!=sources[1].dependency.ticket && complete_accent_batch(frame,sources,engine);
}
bool same_accent_bindings(const AccentSourceBindings* a,const AccentSourceBindings* b) noexcept {
    return a && b?*a==*b:a==b;
}
}
Analyzer::Analyzer()=default;
Analyzer::~Analyzer()=default;
Analyzer::Analyzer(Analyzer&&) noexcept=default;
Analyzer& Analyzer::operator=(Analyzer&&) noexcept=default;
Analyzer::Analyzer(const Analyzer& other):state_(other.state_?std::make_unique<State>(*other.state_):nullptr){}
Analyzer& Analyzer::operator=(const Analyzer& other) {
    if(this!=&other)state_=other.state_?std::make_unique<State>(*other.state_):nullptr;
    return *this;
}
bool Analyzer::prepare(const Config& config,TempoRefinementMode mode) {
    // Legacy analysis takes caller publication times in Frame, which affect
    // tempo/grid status and held Change. They cannot control adaptive permission.
    if(config.adaptive_refinement || config.postdurational_accents || config.spectral_role_evidence || !valid_sample_energy_profile(config) ||
        !valid_onset_view(config) || !detail::valid_config(config,mode))return false;
    auto prepared=std::make_unique<State>();prepared->cfg=config;prepared->mode=mode;
    if(!prepare_onset_frontend(*prepared,config))return false;
    state_=std::move(prepared);return true;
}
bool Analyzer::prepare(const Config& config,TempoRefinementMode mode,const TimingPreparation& timing) {
    if(config.sample_relative_energy_phase || !detail::valid_config(config,mode) ||
        !valid_timing_policy(timing.policy) || !valid_onset_view(config))return false;
    if(config.spectral_role_evidence && (config.feature_count!=96 || config.feature_hop_samples!=600 ||
        config.feature_rate_fps!=60 || config.onset_channel_count || config.max_provenance_groups<3))return false;
    auto prepared=std::make_unique<State>();prepared->cfg=config;prepared->mode=mode;
    if(!prepare_onset_frontend(*prepared,config))return false;
    if(!prepared->owned_timing.prepare(timing,std::max(1U,config.onset_channel_count),config.max_provenance_groups))return false;
    prepared->temporal=prepared->owned_timing.state;detail::bind_temporal(*prepared);
    state_=std::move(prepared);return true;
}
bool Analyzer::prepare(const Config& config,TempoRefinementMode mode,const TimingPreparation& timing,const AccentSourceBindings& sources) {
    if(config.postdurational_accents || config.spectral_role_evidence || config.max_provenance_groups<2 || !valid_accent_bindings(sources) ||
        timing.policy.mapping.flags!=complete_mapping_flags || !timing.clock.sample_clock)return false;
    auto bindings=std::make_unique<AccentSourceBindings>(sources);
    if(!prepare(config,mode,timing))return false;
    state_->accent_sources=std::move(bindings);return true;
}
void Analyzer::reset() noexcept {if(state_)state_->reset();}
bool Analyzer::copy_state_from(const Analyzer& other) noexcept {
    if(!state_ || !other.state_ || state_->cfg!=other.state_->cfg || state_->mode!=other.state_->mode)return false;
    if(!same_accent_bindings(state_->accent_sources.get(),other.state_->accent_sources.get()))return false;
    if(bool(state_->temporal)!=bool(other.state_->temporal))return false;
    if(state_->temporal && !state_->owned_timing.copy_fresh(other.state_->owned_timing))return false;
    static_cast<detail::Engine&>(*state_)=static_cast<const detail::Engine&>(*other.state_);
    state_->temporal=state_->owned_timing.state;detail::bind_temporal(*state_);return true;
}
bool Analyzer::process(const Frame& frame) noexcept {
    return process(frame,nullptr);
}
bool Analyzer::process(const Frame& frame,const SampleRelativeEnergyPhaseInput* sample_energy) noexcept {
    if(!state_ || state_->temporal || !frame.onset_features.empty() || !detail::valid_frame(frame) ||
        detail::feature_count(frame)!=state_->cfg.feature_count)return false;
    if(state_->cfg.feature_hop_samples && frame.sample_rate_hz!=double(std::uint64_t(state_->cfg.feature_hop_samples)*state_->cfg.feature_rate_fps))return false;
    auto observation=frame;
    if(state_->cfg.sample_relative_energy_phase){
        observation.t_ready=frame.t_obs;
        observation.t_pub.reset();
    }else if(!frame.t_ready || !frame.t_pub || sample_energy)return false;
    state_->process(observation,{},nullptr,nullptr,sample_energy);
    record_clipping(state_->clipping,frame);return true;
}
AnalysisAcceptance Analyzer::analyze_observation(const Frame& frame,const AnalysisTimingInput& timing,CompletionPort& completion) noexcept {
    return analyze_observation(frame,timing,completion,{});
}
AnalysisAcceptance Analyzer::analyze_observation(const Frame& frame,const AnalysisTimingInput& timing,CompletionPort& completion,
    std::span<const AccentSourceReceipt> sources) noexcept {
    return analyze_observation(frame,timing,completion,sources,nullptr);
}
AnalysisAcceptance Analyzer::analyze_observation(const Frame& frame,const AnalysisTimingInput& timing,CompletionPort& completion,
    std::span<const AccentSourceReceipt> sources,const EnergyPhaseInput* energy) noexcept {
    return analyze_observation(frame,timing,completion,sources,energy,nullptr);
}
AnalysisAcceptance Analyzer::analyze_observation(const Frame& frame,const AnalysisTimingInput& timing,CompletionPort& completion,
    std::span<const AccentSourceReceipt> sources,const EnergyPhaseInput* energy,const AlternateGridInput* alternate) noexcept {
    if(completion.acceptance)*completion.acceptance={};
    if(!valid_observation_input(state_.get(),frame))return {};
    const auto& bindings=state_->accent_sources;
    if(bindings?!valid_independent_input(*state_,*bindings,frame,timing,sources):!sources.empty())return {};
    if(!state_->temporal->begin(timing,completion))return {};
    const AnalysisAcceptance accepted{true,state_->temporal->analysis_version,TimingDisposition::AcceptedPending};
    if(completion.acceptance)*completion.acceptance=accepted;
    process_accepted_observation(*state_,frame,sources,energy,alternate);
    return accepted;
}
bool Analyzer::publication(const PublicationInput& input,PublicationPatch& patch) const noexcept {
    return state_ && state_->temporal && detail::publication_patch(*state_,input,patch);
}
bool Analyzer::publication(const PublicationInput& input,PublicationPatch& patch,const AlternateTempoInput* alternate,
                           SelectedTempo& selected) const noexcept {
    selected={};
    return state_ && state_->temporal && detail::publication_patch(*state_,input,patch,alternate,&selected);
}
std::uint64_t Analyzer::analysis_version() const noexcept {return state_ && state_->temporal?state_->temporal->analysis_version:0;}
StreamingReason Analyzer::timing_failure() const noexcept {return state_ && state_->temporal?state_->temporal->failure:StreamingReason::None;}
const TimingPolicy* Analyzer::timing_policy() const noexcept {return state_ && state_->temporal?&state_->temporal->preparation.policy:nullptr;}
const EnergyPhaseStatistics* Analyzer::energy_phase_statistics() const noexcept {
    return state_?&state_->energy.statistics:nullptr;
}
std::size_t Analyzer::owned_bytes() const noexcept {
    return state_?sizeof(State)+state_->owned_timing.bytes+(state_->accent_sources?sizeof(AccentSourceBindings):0):0;
}
std::size_t Analyzer::timing_workspace_bytes(const Config& config) noexcept {
    return detail::temporal_storage_size(std::max(1U,config.onset_channel_count),config.max_provenance_groups).bytes;
}
const Output& Analyzer::output() const noexcept {
    static const Output empty;
    return state_?state_->out:empty;
}
const ContextualAccent* Analyzer::contextual_accent() const noexcept {
    return state_ && state_->cfg.postdurational_accents && state_->initialized?&state_->contextual_accent.output:nullptr;
}
ClippingStatistics Analyzer::clipping_statistics() const noexcept {
    return state_?state_->clipping:ClippingStatistics{};
}

AnalysisView Analyzer::analysis() const noexcept {
    if(!state_ || !state_->initialized)return {};
    const auto& e=*state_;
    const auto first=std::min(e.flux.count,e.flux.values.size()-e.flux.start);
    const auto history=std::span(e.flux.values);
    const bool acf=e.last_heavy_obs.has_value();
    return {std::span(e.features).first(e.width),std::span(e.contributions).first(e.width),
        history.subspan(e.flux.start,first),history.first(e.flux.count-first),
        std::span(e.centered).first(acf?e.centered_count:0),std::span(e.lag_scores).first(acf?e.lag_count:0),
        acf?e.acf.span():std::span<const LagEvidence>{},acf?e.first_lag:0,e.last_heavy_obs,e.t_obs,e.cfg.feature_rate_fps};
}
std::size_t Analyzer::workspace_bytes() noexcept {return sizeof(State);}
}
