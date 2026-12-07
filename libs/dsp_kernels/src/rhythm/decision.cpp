#include "state.h"
#include <dsp_kernels/energy_phase.h>
#include <utility>

namespace dsp_kernels::rhythm::detail {
namespace {
auto ranked(const Output& out) noexcept {return std::span{out.candidates}.first(out.candidate_count);}
bool accent_order(const Candidate* a,const Candidate* b) noexcept {
    return std::tuple{-a->accent.score,-a->score,a->bpm}<std::tuple{-b->accent.score,-b->score,b->bpm};
}
bool any_octave(std::span<const Candidate> values) noexcept {
    for(std::size_t i=0;i<values.size();++i)for(std::size_t j=i+1;j<values.size();++j)if(octave(values[i].bpm,values[j].bpm))return true;
    return false;
}
Octave ambiguous(Reason reason) noexcept {return {Status::Ambiguous,reason,{},{},0};}
struct Rivals {
    bool relevant=false,comparable=false,acf=false;
    float octave_score=0,other_score=0;
};
void compare_rival(Rivals& result,const Engine& engine,std::size_t index,std::size_t selected) noexcept {
    if(index==selected)return;
    const auto& c=engine.out.candidates[index];
    const auto& winner=engine.out.candidates[selected];
    if(octave(c.bpm,winner.bpm)){
        result.relevant=true;
        if(c.accent.available){result.comparable=true;result.octave_score=std::max(result.octave_score,c.accent.score);}
    }else if(!result.acf || !engine.equivalent_candidates(index,selected))result.other_score=std::max(result.other_score,c.score);
}
Rivals rivals(const Engine& engine,std::span<const Candidate> values,std::size_t selected) noexcept {
    Rivals result;
    for(const auto& c:values)result.acf=result.acf || c.acf>0;
    for(std::size_t i=0;i<values.size();++i)compare_rival(result,engine,i,selected);
    return result;
}
bool relock_qualified(const Candidate& c,double period,const Config& cfg) noexcept {
    return std::abs(c.period_s-period)/period<=cfg.relock_primary_period_tolerance
        && c.accent.available && c.accent.coverage>=.9 && c.accent.score>=cfg.octave_accent_min && c.tactus_phase;
}
bool blocked_relock(const Output& out,const Candidate& chosen,const Config& cfg) noexcept {
    for(const auto& c:ranked(out))if(octave(c.bpm,chosen.bpm) && c.accent.available && chosen.accent.score-c.accent.score<cfg.octave_accent_margin)return true;
    return false;
}
bool pending_change(const Engine& e,double now) noexcept {
    if(e.temporal && e.change.present){
        e.temporal->use_decision(e.temporal->confirmed());
        e.temporal->use_decision(e.temporal->endpoint(unsigned(TemporalEndpoint::Anchor)));
        e.temporal->use_decision(e.temporal->endpoint(unsigned(TemporalEndpoint::StablePeriod)));
    }
    return e.change.present && e.anchor && e.stable_period && now>=e.change.confirm_s
        && now-e.change.confirm_s<=e.cfg.change_hold_s && !e.primary_conflict && !e.subdivision_conflict;
}
const Group* find_group(const Engine& e,std::uint32_t id) noexcept {
    for(const auto& value:e.groups.span())if(value.id==id)return &value;
    return nullptr;
}
Octave arbitrate(const Candidate& winner,const Candidate& second,const Rivals& other,const Config& cfg) noexcept {
    const float gap=winner.accent.score-other.octave_score;
    const float other_gap=other.acf?winner.score-other.other_score:winner.accent.score-second.accent.score;
    const bool ok=winner.accent.score>=cfg.octave_accent_min && gap>=cfg.octave_accent_margin && other_gap>=(other.acf?cfg.score_margin:cfg.octave_accent_margin);
    return {ok?Status::Determined:Status::Ambiguous,ok?Reason::TypedPhase:Reason::AccentContrast,
        ok?std::optional{winner.bpm}:std::nullopt,rounded(std::min(gap,other_gap),6),winner.accent.groups};
}
Octave qualified_octave(std::span<const Candidate* const> scores,const Rivals& other,const Config& cfg) noexcept {
    if(scores.size()<2)return ambiguous(Reason::NoIndependentAccents);
    if(!other.comparable)return ambiguous(Reason::NoComparableOctave);
    return arbitrate(*scores[0],*scores[1],other,cfg);
}
List<const Candidate*,42> accent_candidates(const Output& out) noexcept {
    List<const Candidate*,42> result;
    for(const auto& c:ranked(out))if(c.accent.available)result.push(&c);
    auto values=result.span();std::sort(values.begin(),values.end(),accent_order);return result;
}
std::optional<std::size_t> closest_relock(const Engine& e,double empirical) noexcept {
    std::optional<std::size_t> chosen;
    for(std::size_t i=0;i<e.out.candidate_count;++i){
        const auto& c=e.out.candidates[i];
        if(!relock_qualified(c,empirical,e.cfg))continue;
        if(!chosen || std::tuple{std::abs(c.period_s-empirical),-c.score}<std::tuple{std::abs(e.out.candidates[*chosen].period_s-empirical),-e.out.candidates[*chosen].score})chosen=i;
    }
    return chosen;
}

void promote_octave_candidate(Engine& engine) noexcept {
    auto& out=engine.out;
    if(!out.octave.chosen_bpm)return;
    const auto target=*out.octave.chosen_bpm;
    auto values=std::span{out.candidates}.first(out.candidate_count);
    const auto chosen=std::find_if(values.begin(),values.end(),[&](const Candidate& c){return c.bpm==target;});
    if(chosen==values.end())return;
    const auto index=chosen-values.begin();
    std::rotate(values.begin(),chosen,chosen+1);
    auto& families=engine.candidate_families;
    std::rotate(families.begin(),families.begin()+index,families.begin()+index+1);
}
namespace profile=signal_contracts::streaming_rhythm_profile;
constexpr std::uint64_t energy_block=profile::rms_block_samples,energy_raw_rate=profile::source_rate_hz;
constexpr auto energy_rate=profile::feature_rate_fps;
bool valid_energy_window(const TemporalState& timing,const Frame& frame,const EnergyPhaseInput& energy) noexcept {
    const auto& trigger=timing.input.dependency;
    const auto& mapping=timing.preparation.policy.mapping;
    if(frame.saturated || frame.discontinuity || energy.energies.size()<4 || energy.energies.size()>profile::rms_history_blocks ||
        energy.source_epoch!=frame.epoch || frame.epoch!=mapping.source_epoch || !energy.producer_invocation ||
        !complete_dependency(trigger) || energy.raw_begin%energy_block || energy.raw_end<energy.raw_begin ||
        energy.raw_end-energy.raw_begin!=energy.energies.size()*energy_block ||
        energy.raw_end!=trigger.accepted_source_end/energy_block*energy_block)return false;
    const auto& block=energy.dependency;
    if(!complete_dependency(block) || block.context_generation!=trigger.context_generation || !block.ticket ||
        block.ticket>trigger.ticket || block.mapping_ref!=mapping.mapping_ref || block.accepted_source_end>trigger.accepted_source_end ||
        block.source_offer_ns>trigger.source_offer_ns || energy.rms_ready.flags!=7 || energy.rms_ready.reason ||
        timing.input.input_ready.flags!=7 || timing.input.input_ready.reason || energy.rms_ready.ns>timing.input.input_ready.ns ||
        energy.rms_ready.ns<block.source_offer_ns)return false;
    const auto complete=signal_contracts::unsigned_ratio_seconds(energy.raw_end,energy_raw_rate);
    const auto ready=mapped_time(mapping,energy.rms_ready.ns);
    return complete && ready && ready->bounds.lower>=complete->bounds.upper && exact_source_mapping(mapping);
}
struct EnergyProposals {
    List<double,42> periods;
    List<const Candidate*,42> candidates;
};
struct ContinuingEnergyWindow {
    std::span<const double> energies;
    std::uint64_t raw_begin,raw_end,accepted_source_end;
    BeatPhaseUpdate policy;
    const EnergyPhaseInput* timed=nullptr;
};
EnergyProposals energy_proposals(const Engine& e,double raw_end) noexcept {
    EnergyProposals result;
    for(const auto& candidate:ranked(e.out)){
        if(!candidate.t_obs || *candidate.t_obs<0 || *candidate.t_obs>raw_end ||
            raw_end-*candidate.t_obs>e.cfg.max_age_s || !(candidate.ioi>0 || candidate.acf>0))continue;
        result.periods.push(candidate.period_s);
        result.candidates.push(&candidate);
    }
    return result;
}
bool add_energy_dependency(Engine& e,const EnergyPhaseInput& energy,const signal_contracts::BoundedSeconds& support) noexcept {
    const AnalysisTimingInput input{energy.dependency,energy.rms_ready};
    const auto& policy=e.temporal->preparation.policy;
    const auto lineage=input_lineage(policy,input,support.value,support.bounds);
    auto lease=policy.leases[unsigned(Primitive::AnchorSubdivision)];
    if(lease && energy.policy!=BeatPhaseUpdate::OneShot)lease=std::min(*lease,e.cfg.max_age_s);
    const auto proof=primitive_proof(e.temporal->mint(lineage),lease);
    if(!complete_lineage(proof.lineage))return false;
    e.temporal->use_decision(proof);
    return true;
}
std::optional<Candidate> qualify_energy_candidate(Engine& e,const ContinuingEnergyWindow& energy,Candidate candidate,
    const EnergyPhase& phase) noexcept {
    const auto center=energy.raw_begin+phase.last_change_index*energy_block+energy_block/2;
    const auto support=energy.timed?signal_contracts::unsigned_ratio_seconds(
        2*(energy.raw_begin/energy_block+phase.last_change_index)+1,2*energy_rate):
        signal_contracts::unsigned_ratio_seconds(center,energy_raw_rate);
    const auto trigger=double(energy.accepted_source_end)/energy_raw_rate;
    if(!support || trigger-support->value>e.cfg.max_age_s || candidate.score<e.cfg.score_threshold ||
        (energy.timed && !add_energy_dependency(e,*energy.timed,*support)))return {};
    candidate.tactus_phase=phase.phase_s;
    candidate.tactus_t_obs=support->value;
    candidate.tactus_support=float(phase.coherence[1]);
    return candidate;
}
bool compatible_energy_proposal(const Engine& e,const EnergyProposals& proposals,double period) noexcept {
    return std::ranges::any_of(proposals.candidates.span(),[&](const Candidate* candidate){
        return candidate->period_s==period && candidate->score>=e.cfg.score_threshold;
    });
}
bool preserves_energy_segment(const HeldEnergyPhase& held,const ContinuingEnergyWindow& energy) noexcept {
    const auto ring_begin=energy.raw_end-std::min<std::uint64_t>(energy.raw_end,profile::rms_history_blocks*energy_block);
    return energy.raw_end>=held.raw_end && energy.raw_begin<held.raw_end &&
        energy.raw_begin<=std::max(held.raw_begin,ring_begin);
}
bool sample_energy_fresh(std::uint64_t accepted,std::uint64_t support,double maximum_age) noexcept {
    if(support>accepted)return false;
    const auto age=signal_contracts::unsigned_ratio_seconds(accepted-support,energy_raw_rate);
    return age && age->bounds.upper<=maximum_age;
}
bool can_reuse_energy(const Engine& e,const ContinuingEnergyWindow& energy,const EnergyProposals& proposals) noexcept {
    const auto& held=e.energy.held;
    if(!held || !preserves_energy_segment(*held,energy) ||
        e.primary_conflict || e.subdivision_conflict || !held->candidate.tactus_t_obs ||
        !compatible_energy_proposal(e,proposals,held->candidate.period_s))return false;
    if(!energy.timed)return sample_energy_fresh(energy.accepted_source_end,held->positive_raw_end-energy_block/2,e.cfg.max_age_s);
    const auto materialized=mapped_time(e.temporal->preparation.policy.mapping,e.temporal->input.input_ready.ns);
    return materialized && materialized->bounds.upper-*held->candidate.tactus_t_obs<=e.cfg.max_age_s &&
        temporal_verdict(held->proof,materialized->bounds).status==TemporalStatus::CertifiedFresh;
}
std::optional<Candidate> reuse_energy(Engine& e) noexcept {
    e.energy.reused=true;
    if(e.temporal)e.temporal->use_decision(e.energy.held->proof);
    return e.energy.held->candidate;
}
double first_energy_center(const ContinuingEnergyWindow& energy) noexcept {
    return energy.timed?(double(energy.raw_begin/energy_block)+.5)/energy_rate:
        double(energy.raw_begin+energy_block/2)/energy_raw_rate;
}
std::optional<Candidate> fit_continuing_energy(Engine& e,const ContinuingEnergyWindow& energy,const EnergyProposals& proposals) noexcept {
    auto& tracker=e.energy;
    ++tracker.statistics.fits;
    tracker.statistics.offered_periods+=proposals.periods.count;
    tracker.statistics.fit_blocks+=energy.energies.size();
    const auto selection=select_energy_phase(energy.energies,proposals.periods.span(),first_energy_center(energy),
        energy_rate,.65,&tracker.statistics.measured_periods);
    if(!selection)return {};
    const auto positive_end=energy.raw_begin+(selection->phase.last_change_index+1)*energy_block;
    if(positive_end<=tracker.last_positive_raw_end || (!energy.timed &&
        !sample_energy_fresh(energy.accepted_source_end,positive_end-energy_block/2,e.cfg.max_age_s)))return {};
    auto candidate=qualify_energy_candidate(e,energy,*proposals.candidates.span()[selection->proposal_index],
        selection->phase);
    if(candidate){
        tracker.pending=HeldEnergyPhase{*candidate,{},energy.raw_begin,energy.raw_end,positive_end};
    }
    return candidate;
}
bool held_phase_refit_due(const HeldEnergyPhase& held,std::uint64_t raw_end) noexcept {
    return double(raw_end-held.raw_end)/energy_raw_rate>=held.candidate.period_s;
}
std::optional<Candidate> eligible_energy(Engine& e,const ContinuingEnergyWindow& energy,const EnergyProposals& proposals) noexcept {
    auto& tracker=e.energy;
    ++tracker.statistics.eligible;
    if(!can_reuse_energy(e,energy,proposals))tracker.held.reset();
    if(energy.raw_end==std::exchange(tracker.last_eligible_raw_end,energy.raw_end)){
        ++tracker.statistics.no_new_block;
        return tracker.held?reuse_energy(e):std::nullopt;
    }
    if(energy.policy==BeatPhaseUpdate::HoldAndRecalculate && tracker.held && !held_phase_refit_due(*tracker.held,energy.raw_end))
        return reuse_energy(e);
    tracker.held.reset();
    auto fitted=fit_continuing_energy(e,energy,proposals);
    if(!fitted)++tracker.statistics.rejected;
    return fitted;
}
std::optional<Candidate> unavailable_energy(EnergyPhaseTracking& tracker) noexcept {
    tracker.held.reset();++tracker.statistics.unavailable;return {};
}
std::optional<Candidate> supported_energy(Engine& e,const ContinuingEnergyWindow& energy) noexcept {
    const auto proposals=energy_proposals(e,double(energy.accepted_source_end)/energy_raw_rate);
    if(!proposals.periods.count || e.primary_conflict || e.subdivision_conflict)return unavailable_energy(e.energy);
    return eligible_energy(e,energy,proposals);
}
ContinuingEnergyWindow timed_energy_window(const Engine& e,const EnergyPhaseInput& energy) noexcept {
    return {energy.energies,energy.raw_begin,energy.raw_end,e.temporal->input.dependency.accepted_source_end,energy.policy,&energy};
}
std::optional<Candidate> continuing_energy(Engine& e,const Frame& frame,const EnergyPhaseInput& energy) noexcept {
    auto& tracker=e.energy;
    tracker.begin_scope(e.temporal->input.dependency);
    ++tracker.statistics.observations;
    tracker.statistics.materialized_blocks=energy.materialized_blocks;
    if(!valid_energy_window(*e.temporal,frame,energy) || !complete_lineage(e.temporal->decision.lineage))
        return unavailable_energy(tracker);
    return supported_energy(e,timed_energy_window(e,energy));
}
std::optional<Candidate> select_energy_candidate(Engine& e,const Frame& frame,const EnergyPhaseInput* energy) noexcept {
    if(!energy || !e.temporal){e.energy.held.reset();return {};}
    if(energy->policy!=BeatPhaseUpdate::OneShot)return continuing_energy(e,frame,*energy);
    if(!complete_lineage(e.temporal->decision.lineage) ||
        !valid_energy_window(*e.temporal,frame,*energy))return {};
    const auto window=timed_energy_window(e,*energy);
    const auto trigger=double(window.accepted_source_end)/energy_raw_rate;
    const auto proposals=energy_proposals(e,trigger);
    const auto selection=select_energy_phase(energy->energies,proposals.periods.span(),first_energy_center(window),energy_rate,.65);
    if(!selection)return {};
    return qualify_energy_candidate(e,window,*proposals.candidates.span()[selection->proposal_index],selection->phase);
}
bool covers_sample_feature(const Frame& frame,const SampleRelativeEnergyPhaseInput& energy) noexcept {
    constexpr auto rate=profile::analysis_rate_hz;
    constexpr auto divisor=std::gcd(profile::source_rate_hz,rate);
    constexpr auto raw_step=profile::source_rate_hz/divisor,analysis_step=rate/divisor;
    const auto start=energy.segment_begin/raw_step*analysis_step+
        (energy.segment_begin%raw_step*analysis_step+raw_step-1)/raw_step;
    const auto end=energy.accepted_source_end/raw_step*analysis_step+
        energy.accepted_source_end%raw_step*analysis_step/raw_step;
    return frame.sample_index>=start && frame.sample_index<=end && end-frame.sample_index>=profile::fft_size &&
        std::abs(frame.t_obs-double(frame.sample_index)/rate)<=2./rate;
}
bool valid_sample_window(const Frame& frame,const SampleRelativeEnergyPhaseInput& energy) noexcept {
    if(frame.saturated || frame.discontinuity || frame.accents || frame.sample_rate_hz!=profile::analysis_rate_hz ||
        !energy.continuity_id || !energy.producer_invocation || energy.source_epoch!=frame.epoch ||
        (energy.policy!=BeatPhaseUpdate::PerBlock && energy.policy!=BeatPhaseUpdate::HoldAndRecalculate))return false;
    if(energy.energies.size()<4 || energy.energies.size()>profile::rms_history_blocks || energy.raw_begin<energy.segment_begin ||
        energy.raw_end<energy.raw_begin || energy.raw_end>energy.accepted_source_end ||
        (energy.raw_begin-energy.segment_begin)%energy_block || energy.raw_end-energy.raw_begin!=energy.energies.size()*energy_block)
        return false;
    // The following complete block can still be in the ready queue. The
    // committed prefix may lag by one block, and cannot use later PCM.
    return (energy.accepted_source_end-energy.raw_end)/energy_block<=1 && covers_sample_feature(frame,energy);
}
const SampleRelativeEnergyPhaseInput* current_sample_window(Engine& e,const Frame& frame,
    const SampleRelativeEnergyPhaseInput* energy) noexcept {
    if(!e.cfg.sample_relative_energy_phase || !energy || !valid_sample_window(frame,*energy))return nullptr;
    auto& tracker=e.energy;
    tracker.begin_sample_segment(energy->continuity_id);
    if(energy->accepted_source_end<tracker.sample_accepted_source_end)return nullptr;
    tracker.sample_accepted_source_end=energy->accepted_source_end;
    return energy;
}
std::optional<Candidate> select_sample_energy(Engine& e,const SampleRelativeEnergyPhaseInput* energy) noexcept {
    auto& tracker=e.energy;
    ++tracker.statistics.observations;
    if(!energy)return unavailable_energy(tracker);
    tracker.statistics.materialized_blocks=energy->materialized_blocks;
    return supported_energy(e,{energy->energies,energy->raw_begin,energy->raw_end,energy->accepted_source_end,energy->policy});
}
void commit_sample_energy(Engine& e) noexcept {
    auto& tracker=e.energy;
    if(tracker.reused){
        if(e.out.rhythm_grid.reason==Reason::EnergyPhaseHeld)++tracker.statistics.holds;
        else tracker.held.reset();
    }
    if(!tracker.pending)return;
    if(e.out.rhythm_grid.reason==Reason::EnergyPhase){
        tracker.last_positive_raw_end=tracker.pending->positive_raw_end;
        tracker.held=tracker.pending;
    }else ++tracker.statistics.rejected;
    tracker.pending.reset();
}
void publish_musical_roles(Engine& e,const Frame& frame,bool use_acf,const Candidate* phase) noexcept {
    e.publish_tempo(frame,use_acf,phase);e.publish_grid(frame,phase);
    e.publish_dynamics(frame);e.publish_observations(frame);
}
bool alternate_context(const Engine& e,const Frame& frame,const AlternateGridInput& input) noexcept {
    if(!e.temporal || frame.discontinuity || frame.saturated || e.out.reset!=Reset::None ||
        e.out.rhythm_grid.reason!=Reason::NoAnchor || e.primary_conflict || e.subdivision_conflict)return false;
    if(e.out.octave.status==Status::Ambiguous && e.out.octave.reason!=Reason::NoIndependentAccents)return false;
    const auto& timing=*e.temporal;
    const auto& map=timing.preparation.policy.mapping;
    const auto now=mapped_time(map,timing.last_sample.ns);
    const auto age=now?signal_contracts::subtract_time_bounds(now->bounds,
        {timing.current.support_lower,timing.current.support_upper}):std::nullopt;
    return input.sample_rate_hz==profile::analysis_rate_hz && frame.sample_rate_hz==profile::analysis_rate_hz &&
        e.cfg.feature_hop_samples==profile::hop_samples &&
        input.source_epoch==frame.epoch && frame.epoch==map.source_epoch && input.anchors.back().sample<=frame.sample_index &&
        exact_source_mapping(map) &&
        timing.last_sample.flags==7 && !timing.last_sample.reason &&
        complete_lineage(timing.current) && age && age->lower>=0 && age->upper<=e.cfg.max_age_s;
}
bool regular_alternate_intervals(const std::array<std::uint64_t,4>& samples,std::uint64_t median,double tolerance) noexcept {
    for(std::size_t i=1;i<samples.size();++i){
        const auto interval=double(samples[i]-samples[i-1]);
        if(std::abs(interval-double(median))>tolerance*double(median))return false;
    }
    return true;
}
std::optional<std::uint64_t> alternate_period(const Engine& e,const AlternateGridInput& input) noexcept {
    const auto& anchors=input.anchors;
    const std::array samples{anchors[0].sample,anchors[1].sample,anchors[2].sample,anchors[3].sample};
    const auto median=median_beat_interval_samples(samples);
    if(!median || *median>UINT64_MAX-samples.back())return {};
    const double period=double(*median)/input.sample_rate_hz;
    if(60/period<e.cfg.min_bpm || 60/period>e.cfg.max_bpm ||
        (e.out.period_s && !equivalent(*e.out.period_s,period,e.cfg.feature_rate_fps)))return {};
    if(e.out.octave.chosen_bpm && !equivalent(60/ *e.out.octave.chosen_bpm,period,e.cfg.feature_rate_fps))return {};
    if(!regular_alternate_intervals(samples,*median,e.cfg.change_stability_relative))return {};
    return median;
}
bool valid_alternate_anchor(const TemporalState& timing,const AlternateGridAnchor& anchor) noexcept {
    const auto& current=timing.input.dependency;
    const auto& source=anchor.dependency;
    // The runtime verifies the full producer window against the RAW receipt.
    // Here, the phase coordinate must still lie inside that accepted prefix.
    const auto phase=signal_contracts::unsigned_ratio_seconds(anchor.sample,profile::analysis_rate_hz);
    const auto prefix=signal_contracts::unsigned_ratio_seconds(source.accepted_source_end,profile::source_rate_hz);
    return phase && prefix && phase->bounds.upper<prefix->bounds.lower && anchor.sample%profile::hop_samples==0 &&
        source.context_generation==current.context_generation && source.ticket && source.ticket<=current.ticket &&
        source.accepted_source_end<=current.accepted_source_end && source.source_offer_ns<=current.source_offer_ns &&
        complete_dependency(source) && anchor.ready.flags==7 && !anchor.ready.reason &&
        anchor.ready.ns>=source.source_offer_ns && anchor.ready.ns<=timing.input.input_ready.ns;
}
PersistentTemporalProof alternate_anchor_proof(TemporalState& timing,const AlternateGridAnchor& anchor,double lease) noexcept {
    const auto phase=signal_contracts::unsigned_ratio_seconds(anchor.sample,profile::analysis_rate_hz);
    if(!phase || !valid_alternate_anchor(timing,anchor))return {};
    const auto value=input_lineage(timing.preparation.policy,{anchor.dependency,anchor.ready},phase->value,phase->bounds);
    return primitive_proof(timing.mint(value),lease);
}
PersistentTemporalProof alternate_grid_proof(TemporalState& timing,const AlternateGridInput& input,double cap) noexcept {
    const auto lease=timing.preparation.policy.leases[unsigned(Primitive::AnchorSubdivision)];
    if(!lease || *lease<=0)return {};
    auto result=alternate_anchor_proof(timing,input.anchors.front(),*lease);
    for(std::size_t i=1;i<input.anchors.size();++i){
        const auto& previous=input.anchors[i-1];const auto& current=input.anchors[i];
        if(current.dependency.ticket<previous.dependency.ticket || current.ready.ns<previous.ready.ns ||
            current.dependency.accepted_source_end<previous.dependency.accepted_source_end)return {};
        const auto duration=i+1==input.anchors.size()?std::min(*lease,cap):*lease;
        result=join_proof(result,alternate_anchor_proof(timing,current,duration));
    }
    result.lineage=timing.mint(result.lineage);
    return result;
}
void publish_alternate_grid(Engine& e,const Frame& frame,AlternateGridSamples samples,double period,
                            const PersistentTemporalProof& proof) noexcept {
    const auto phase=proof.lineage.support_nominal;
    if(!(phase+period>phase))return;
    e.temporal->sealed()[2]=proof;
    e.alternate_grid_samples=samples;
    e.out.rhythm_grid=estimate(Status::Determined,{},phase,frame,Reason::BTrackPhase);
    e.out.grid_period_s=period;
    e.out.grid_phase_s=phase;
}
void choose_alternate_grid(Engine& e,const Frame& frame,const AlternateGridInput* input) noexcept {
    if(!input || !alternate_context(e,frame,*input))return;
    const auto samples=alternate_period(e,*input);
    const auto period=samples?signal_contracts::unsigned_ratio_seconds(*samples,profile::analysis_rate_hz):std::nullopt;
    if(!period)return;
    auto& timing=*e.temporal;
    const auto proof=alternate_grid_proof(timing,*input,std::min(period->bounds.lower,e.cfg.max_age_s));
    const auto now=mapped_time(timing.preparation.policy.mapping,timing.last_sample.ns);
    if(!now || temporal_verdict(proof,now->bounds).status!=TemporalStatus::CertifiedFresh)return;
    publish_alternate_grid(e,frame,{input->anchors.back().sample,*samples},period->value,proof);
}
}
Octave Engine::octave_decision() const noexcept {
    const auto values=ranked(out);
    if(!any_octave(values))return {};
    const auto scored=accent_candidates(out);const auto scores=scored.span();
    if(scores.empty())return ambiguous(Reason::NoIndependentAccents);
    const auto& winner=*scores[0];const auto other=rivals(*this,values,std::size_t(&winner-values.data()));
    if(!other.relevant && &winner==&values[0])return {Status::Unknown,Reason::UnrelatedOctave,{},{},0};
    return qualified_octave(scores,other,cfg);
}
std::optional<std::size_t> Engine::relock(double now) const noexcept {
    if(!pending_change(*this,now))return {};
    const auto* g=find_group(*this,*anchor);
    if(!g || !g->strong.count || now-g->strong.back()>cfg.max_age_s)return {};
    if(temporal)temporal->use_decision(temporal->primitive(ring_lineage(g->strong),Primitive::IOIGroup));
    double empirical=0;float relative=0;
    if(!recent_intervals(g->strong,empirical,relative))return {};
    const auto chosen=closest_relock(*this,empirical);
    if(chosen && blocked_relock(out,out.candidates[*chosen],cfg))return {};
    return chosen;
}
namespace {
void resolve_octave(Engine& engine,double observed) noexcept {
    engine.out.octave=engine.octave_decision();
    if(const auto chosen=engine.relock(observed)){
        const auto& candidate=engine.out.candidates[*chosen];
        engine.out.octave={Status::Determined,Reason::Relocked,candidate.bpm,{},candidate.accent.groups};
    }
    promote_octave_candidate(engine);
}
}
void Engine::decide(const Frame& frame,bool use_acf,const EnergyPhaseInput* energy,const AlternateGridInput* alternate,
    const SampleRelativeEnergyPhaseInput* sample_energy) noexcept {
    this->energy.pending.reset();this->energy.reused=false;
    alternate_grid_samples.reset();
    if(temporal)temporal->begin_decision();
    resolve_octave(*this,frame.t_obs);
    const auto* sample_window=current_sample_window(*this,frame,sample_energy);
    const auto selected=cfg.sample_relative_energy_phase?select_sample_energy(*this,sample_window):
        select_energy_candidate(*this,frame,energy);
    publish_musical_roles(*this,frame,use_acf,selected?&*selected:nullptr);
    if(sample_window)publish_sample_grid(sample_window->accepted_source_end);
    choose_alternate_grid(*this,frame,alternate);
    if(cfg.sample_relative_energy_phase)commit_sample_energy(*this);
}
}
