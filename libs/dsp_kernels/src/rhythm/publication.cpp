#include "state.h"
#include <dsp_kernels/detail/float_publication.h>

namespace dsp_kernels::rhythm::detail {
namespace {
float margin(const Engine& engine,bool use_acf) noexcept {
    const auto& out=engine.out;
    const auto& top=out.candidates[0];float best=-1;
    for(std::size_t i=1;i<out.candidate_count;++i){
        const auto& c=out.candidates[i];
        if(use_acf && engine.equivalent_candidates(0,i))continue;
        best=std::max(best,c.score);
    }
    return best<0?1:top.score-best;
}
void use_conflict_proofs(const Engine& e) noexcept {
    if(e.temporal){
        const auto& primary=e.temporal->endpoint(unsigned(TemporalEndpoint::PrimaryConflict));
        const auto& subdivision=e.temporal->endpoint(unsigned(TemporalEndpoint::SubdivisionConflict));
        if(primary.lineage.flags)e.temporal->use_decision(primary);
        if(subdivision.lineage.flags)e.temporal->use_decision(subdivision);
    }
}
Reason suspend(const Engine& e,const Frame& frame,const Candidate& candidate) noexcept {
    use_conflict_proofs(e);
    if(e.primary_conflict)return Reason::PrimaryConflict;
    if(e.subdivision_conflict)return Reason::SubdivisionConflict;
    if(!e.stable_period || !e.anchor)return Reason::None;
    for(const auto& g:e.groups.span()){
        if(g.id!=e.anchor || !g.strong.count || frame.t_obs-g.strong.back()>e.cfg.max_age_s)continue;
        if(std::abs(candidate.period_s-*e.stable_period)/ *e.stable_period>e.cfg.change_separation_relative)return Reason::PrimaryConflict;
    }
    return Reason::None;
}
bool held(const Change& change,const Frame& frame,const Config& cfg) noexcept {
    const auto now=frame.t_pub.value_or(frame.t_obs);
    return change.present && now>=change.confirm_s && now-change.confirm_s<=cfg.change_hold_s;
}
enum class TickConvention {DiagnosticBoundary,StrictFuture};
struct TickNeighbor {double ordinal,nominal,previous;};
TickNeighbor tick_neighbor(double now,double phase,double period,TickConvention convention) noexcept {
    const double ratio=(now-phase)/period;
    double ordinal=convention==TickConvention::StrictFuture?std::floor(ratio)+1:std::max(0.,std::ceil(ratio-1e-10));
    double tick=phase+ordinal*period;
    if(convention==TickConvention::DiagnosticBoundary && tick<now-1e-8){++ordinal;tick+=period;}
    return {ordinal,tick,phase+(ordinal-1)*period};
}
double next_tick(double now,double phase,double period) noexcept {
    return rounded(tick_neighbor(now,phase,period,TickConvention::DiagnosticBoundary).nominal,8);
}
std::optional<TickNeighbor> strict_future_grid_tick(double now,double phase,double period) noexcept;
void publish_grid_value(Engine& e,const Frame& frame,const Candidate& c,bool energy) noexcept {
    const bool anchored=e.out.tempo.status==Status::Determined && (energy || e.out.octave.status==Status::Determined) && c.tactus_phase;
    const bool fresh=c.tactus_t_obs && (!frame.t_pub || *frame.t_pub-*c.tactus_t_obs<=e.cfg.max_age_s);
    const auto observed=c.tactus_t_obs?c.tactus_t_obs:c.t_obs;
    const auto fallback=e.out.tempo.status==Status::Unknown?Status::Unknown:Status::Ambiguous;
    e.out.rhythm_grid=estimate(anchored && fresh?Status::Determined:fallback,c.tactus_support,observed,frame,Reason::NoAnchor);
    if(!observed){e.out.rhythm_grid=estimate(Status::Unknown,{},{},frame,Reason::NoAnchor);return;}
    e.out.grid_period_s=c.period_s;
    if(!anchored || !fresh)return;
    e.out.grid_phase_s=c.tactus_phase;
    if(frame.t_pub)e.out.next_beat_s=next_tick(*frame.t_pub,*c.tactus_phase,c.period_s);
    e.out.rhythm_grid.reason=energy?(e.energy.reused?Reason::EnergyPhaseHeld:Reason::EnergyPhase):Reason::TypedPhase;
}
std::pair<Status,Reason> tempo_status(const Engine& e,const Frame& frame,bool use_acf,const Candidate* energy) noexcept {
    const auto& top=energy?*energy:e.out.candidates[0];
    if(!top.t_obs || (frame.t_pub && *frame.t_pub-*top.t_obs>e.cfg.max_age_s))return {Status::Unknown,Reason::Stale};
    if(!energy && e.out.octave.status==Status::Ambiguous)return {Status::Ambiguous,Reason::Octave};
    const bool distinct=energy || e.out.octave.status==Status::Determined || margin(e,use_acf)>=e.cfg.score_margin;
    if(e.times.count<e.cfg.min_events || top.score<e.cfg.score_threshold || !distinct)return {Status::Ambiguous,Reason::Weak};
    const auto conflict=suspend(e,frame,top);
    if(conflict!=Reason::None)return {Status::Ambiguous,conflict};
    return {Status::Determined,energy?(e.energy.reused?Reason::EnergyPhaseHeld:Reason::EnergyPhase):Reason::None};
}
void publish_diagnostics(Engine& e) noexcept {
    auto& out=e.out;
    out.history_frames=e.history_count;out.positive_changes=unsigned(e.flux.count);out.evidence_group_overflow=e.overflow;
    out.last_acf_t_obs=e.last_heavy_obs;out.tracking_start_s=e.tracking_start;out.confirmed_strong_ioi_s=e.stable_period;
    out.tempo_anchor_group=e.anchor;out.pending_primary_since=e.primary_conflict;out.pending_subdivision_since=e.subdivision_conflict;
    out.subdivision_recovery_count=e.recovery;
}
}
void Engine::publish_tempo(const Frame& frame,bool use_acf,const Candidate* energy) noexcept {
    if(!out.candidate_count){out.tempo=estimate(Status::Unknown,{},{},frame,times.count?Reason::InsufficientEvidence:Reason::NoEvents);return;}
    const auto& top=energy?*energy:out.candidates[0];
    const auto [status,reason]=tempo_status(*this,frame,use_acf,energy);
    const bool capped=(!energy && out.octave.status==Status::Ambiguous) || reason==Reason::PrimaryConflict || reason==Reason::SubdivisionConflict;
    out.raw_support=top.score;
    out.tempo=estimate(status,capped?std::min(top.score,.49f):top.score,top.t_obs,frame,reason);
    if(status==Status::Determined){out.bpm=top.bpm;out.period_s=top.period_s;}
    if(held(change,frame,cfg))out.previous_episode=change;
}
void Engine::publish_grid(const Frame& frame,const Candidate* energy) noexcept {
    if(!out.candidate_count){out.rhythm_grid=estimate(Status::Unknown,{},{},frame,Reason::NoAnchor);return;}
    publish_grid_value(*this,frame,energy?*energy:out.candidates[0],energy!=nullptr);
}
void Engine::publish_sample_grid(std::uint64_t accepted_source_end) noexcept {
    if(out.rhythm_grid.status!=Status::Determined || !out.grid_phase_s || !out.grid_period_s || *out.grid_period_s<=0)return;
    const auto frontier=signal_contracts::unsigned_ratio_seconds(accepted_source_end,
        signal_contracts::streaming_rhythm_profile::source_rate_hz);
    if(!frontier)return;
    out.sample_grid_frontier_s=frontier->value;
    const auto tick=strict_future_grid_tick(frontier->value,*out.grid_phase_s,*out.grid_period_s);
    if(tick && tick->nominal>frontier->value && tick->previous<=frontier->value)out.next_beat_s=tick->nominal;
}
namespace {
PersistentTemporalProof derived_tempo_proof(TemporalState& timing) noexcept {
    const auto dependencies=join_proof(timing.decision,timing.endpoint(unsigned(TemporalEndpoint::PreviousSupportedTempo)));
    const auto generated=timing.primitive(dependencies.lineage,Primitive::DerivedTempo);
    // Both endpoints are actual inputs of this NEW rate. Retain their full
    // proof, including current-evidence expiry and dependency-ready witness;
    // only the derived result receives the newly minted identity/own lease.
    auto result=join_proof(dependencies,generated);
    result.lineage=generated.lineage;
    return result;
}
void derived_dynamics(Engine& e,const Frame& frame) noexcept {
    if(e.out.tempo.status!=Status::Determined || !e.out.tempo.t_obs)return;
    const double observed=*e.out.tempo.t_obs;
    if(e.last_determined && observed>e.last_determined->second+1e-9){
        const auto rate=rounded(float((*e.out.bpm-e.last_determined->first)/(observed-e.last_determined->second)),6);
        const auto assessment=estimate(Status::Ambiguous,e.out.raw_support,observed,frame,Reason::Weak);
        if(e.out.tempo_dynamics.status!=Status::Determined){e.out.bpm_per_s=rate;e.out.tempo_dynamics=assessment;}
        if(e.temporal){
            e.temporal->dynamics[3]={assessment,rate,{}};
            e.temporal->sealed()[8]=derived_tempo_proof(*e.temporal);
        }
    }
    e.last_determined=std::pair{*e.out.bpm,observed};
    if(e.temporal)e.temporal->previous_supported_updated=true;
}
}
namespace {
void snapshot_dynamics(Engine& e,const Frame& frame) noexcept {
    if(e.temporal){
        if(e.change.present){
            const auto& change=e.change;
            const auto rate=rounded(float((change.to_bpm-change.from_bpm)/std::max(1e-9,change.confirm_s-change.point_s)),6);
            const auto assessment=estimate(Status::Determined,std::max(0.f,1.f-change.spread),change.confirm_s,frame);
            e.temporal->dynamics[0]={assessment,rate,change};e.temporal->dynamics[1]=e.temporal->dynamics[0];
        }
        if(e.spectral_change.present)e.temporal->dynamics[2]={
            estimate(Status::Ambiguous,std::min(.49f,std::max(0.f,1.f-e.spectral_change.spread)),e.spectral_change.confirm_s,frame,Reason::Octave),{},e.spectral_change};
    }
}
}
void Engine::publish_dynamics(const Frame& frame) noexcept {
    out.tempo_dynamics=estimate(Status::Unknown,{},{},frame,Reason::InsufficientEvidence);
    snapshot_dynamics(*this,frame);
    if(held(change,frame,cfg)){
        out.change=change;out.bpm_per_s=rounded(float((change.to_bpm-change.from_bpm)/std::max(1e-9,change.confirm_s-change.point_s)),6);
        out.tempo_dynamics=estimate(Status::Determined,std::max(0.f,1.f-change.spread),change.confirm_s,frame);
    }else if(held(spectral_change,frame,cfg)){
        out.change=spectral_change;
        out.tempo_dynamics=estimate(Status::Ambiguous,std::min(.49f,std::max(0.f,1.f-spectral_change.spread)),spectral_change.confirm_s,frame,Reason::Octave);
    }
    derived_dynamics(*this,frame);
}
void Engine::publish_observations(const Frame& frame) noexcept {
    std::optional<float> strength;std::optional<double> observed;Status status=out.event_count?Status::Determined:Status::Unknown;
    for(std::size_t i=0;i<out.event_count;++i){
        const auto& e=out.events[i].observation;
        strength=std::max(strength.value_or(0),e.strength);observed=std::max(observed.value_or(e.t_obs),e.t_obs);
        if(e.kind==Kind::Unknown)status=Status::Ambiguous;
    }
    out.accent_events=estimate(status,strength,observed,frame,out.event_count?Reason::None:Reason::NoEvents);
    out.evidence=estimate(Status::Determined,{},frame.t_obs,frame);out.diagnostics=out.evidence;
    publish_diagnostics(*this);
}
}

namespace dsp_kernels::rhythm::detail {
namespace {
using signal_contracts::TimeBounds;
using signal_contracts::BoundedSeconds;
bool lineage_has(const Lineage& value,LineageFlag flag) noexcept {return (value.flags&std::uint16_t(flag))!=0;}
struct PublicationView {
    const Engine& engine;
    const PublicationInput& input;
    PublicationPatch& patch;
    std::optional<BoundedSeconds> publication;
    std::optional<TimeBounds> visibility;
    TemporalReason clock_reason=TemporalReason::None;
    PublicationView(const Engine& source,const PublicationInput& request,PublicationPatch& target) noexcept:
        engine(source),input(request),patch(target){}
};
TemporalReason publication_clock_reason(const TemporalState& timing,const PublicationInput& input) noexcept {
    if((input.publication.flags&7)!=7 || (input.publication.flags&~7U) || input.publication.reason)
        return TemporalReason::ClockUnavailable;
    const auto& mapping=timing.preparation.policy.mapping;
    if(!(mapping.flags&std::uint32_t(MappingFlag::ProviderEpoch)))return TemporalReason::MappingInvalid;
    if(input.publication.observed_provider_epoch!=mapping.provider_epoch)return TemporalReason::IncompatibleClockEpoch;
    return mapping_reason(mapping,input.publication.ns);
}
bool publication_sample_known(const TemporalState& timing,const PublicationInput& input) noexcept {
    const auto& mapping=timing.preparation.policy.mapping;
    return input.publication.flags==7 && !input.publication.reason &&
        (mapping.flags&std::uint32_t(MappingFlag::ProviderEpoch)) && input.publication.observed_provider_epoch==mapping.provider_epoch;
}
std::optional<TimeBounds> visible_publication(const TimingPolicy& policy,const std::optional<BoundedSeconds>& publication) noexcept {
    if(!publication || !policy.visibility_lag_bound_s || policy.visibility_boundary==PublicationBoundary::Unknown)return {};
    return signal_contracts::add_time_bounds(publication->bounds,{0,*policy.visibility_lag_bound_s});
}
bool publication_key(const Engine& engine,const PublicationInput& input) noexcept {
    if(input.key_presence_mask!=15 || input.analysis_version!=engine.temporal->analysis_version || input.kernel_profile!=engine.profile)return false;
    if(input.boundary!=PublicationBoundary::OwnerCohortLinearization)return false;
    const auto& dependency=engine.temporal->input.dependency;
    return !(dependency.flags&std::uint32_t(DependencyFlag::Context)) || dependency.context_generation==input.context_generation;
}
bool publication_order(const TemporalState& timing,const PublicationInput& input) noexcept {
    if(!publication_sample_known(timing,input))return true;
    for(const auto& receipt:timing.stages)if(receipt.flags==7 && !receipt.reason && input.publication.ns<receipt.ns)return false;
    return true;
}
bool usable_age(const PublicationView& view,const PersistentTemporalProof& proof,TimeBounds publication) noexcept {
    const auto& lineage=proof.lineage;
    const auto nominal=signal_contracts::subtract_time_bounds({view.publication->value,view.publication->value},
        {lineage.support_nominal,lineage.support_nominal});
    const auto bounds=signal_contracts::subtract_time_bounds(publication,{lineage.support_lower,lineage.support_upper});
    return nominal && bounds;
}
TemporalReason missing_role_reason(const PersistentTemporalProof& proof) noexcept {
    if(!lineage_has(proof.lineage,LineageFlag::SupportNominal))return TemporalReason::NoSupport;
    if(!lineage_has(proof.lineage,LineageFlag::Result))return TemporalReason::CompletionUnavailable;
    return proof.reason?TemporalReason::DependencyUnavailable:TemporalReason::None;
}
TemporalVerdict role_verdict_at(const PublicationView& view,const PersistentTemporalProof& proof,TimeBounds publication,bool no_expiry=false) noexcept {
    if(view.clock_reason!=TemporalReason::None)return {TemporalStatus::Unavailable,view.clock_reason};
    auto verdict=temporal_verdict(proof,publication);
    if(verdict.status==TemporalStatus::ProvedStale)return verdict;
    const auto missing=missing_role_reason(proof);
    if(missing!=TemporalReason::None)return {TemporalStatus::Unavailable,missing};
    if(no_expiry && complete_lineage(proof.lineage))verdict={TemporalStatus::NoFreshnessRequirement,TemporalReason::None};
    if((verdict.status==TemporalStatus::CertifiedFresh || verdict.status==TemporalStatus::NoFreshnessRequirement) && !usable_age(view,proof,publication))
        return {TemporalStatus::Unavailable,TemporalReason::InvalidBounds};
    return verdict;
}
TemporalVerdict role_verdict(const PublicationView& view,const PersistentTemporalProof& proof,bool no_expiry=false) noexcept {
    if(!view.publication)return {TemporalStatus::Unavailable,view.clock_reason==TemporalReason::None?TemporalReason::InvalidBounds:view.clock_reason};
    return role_verdict_at(view,proof,view.publication->bounds,no_expiry);
}
TemporalVerdict required_grid_verdict(TemporalVerdict tempo,TemporalVerdict grid,bool alternate) noexcept {
    if(alternate)return grid;
    if(grid.status==TemporalStatus::ProvedStale)return grid;
    if(tempo.status==TemporalStatus::ProvedStale)return tempo;
    if(grid.status==TemporalStatus::Unavailable)return grid;
    if(tempo.status==TemporalStatus::Unavailable)return tempo;
    if(grid.status==TemporalStatus::Uncertified)return grid;
    return tempo.status==TemporalStatus::Uncertified?tempo:grid;
}
PersistentTemporalProof required_grid_proof(const TemporalState& state,bool alternate) noexcept {
    const auto proofs=state.sealed();auto result=proofs[2];
    // Current Tempo is also a public eligibility gate. It can tighten expiry;
    // it cannot replace the cached Grid's actual data/own-ready provenance.
    if(!alternate)result.expiry=join_proof(proofs[1],proofs[2]).expiry;
    return result;
}
TemporalVerdict visible_grid_verdict(const PublicationView& view,TemporalVerdict current) noexcept {
    if(!view.visibility || !view.publication || view.clock_reason!=TemporalReason::None)return current;
    const bool alternate=view.engine.out.rhythm_grid.reason==Reason::BTrackPhase;
    const auto proofs=view.engine.temporal->sealed();const auto grid=required_grid_proof(*view.engine.temporal,alternate);
    return required_grid_verdict(role_verdict_at(view,proofs[1],*view.visibility),role_verdict_at(view,grid,*view.visibility),alternate);
}
void optional_field(std::span<double> values,std::size_t column,unsigned bit,std::optional<double> value) noexcept {
    if(!value)return;
    values[column]=*value;values[0]=double(std::uint32_t(values[0])|(1U<<bit));
}
void bounds_field(std::span<double> values,std::size_t column,unsigned bit,std::optional<TimeBounds> bounds) noexcept {
    if(!bounds)return;
    optional_field(values,column,bit,bounds->lower);optional_field(values,column+1,bit+1,bounds->upper);
}
std::pair<Status,Reason> public_assessment(const Estimate& raw,TemporalVerdict timing) noexcept {
    if(raw.status==Status::Unknown){
        if(raw.reason!=Reason::Stale || timing.status==TemporalStatus::ProvedStale)return {raw.status,raw.reason};
        if(timing.status==TemporalStatus::Unavailable)return {Status::Unknown,Reason::TimingUnavailable};
        return {Status::Unknown,timing.status==TemporalStatus::Uncertified?Reason::TimingUncertified:Reason::InsufficientEvidence};
    }
    if(timing.status==TemporalStatus::CertifiedFresh || timing.status==TemporalStatus::NoFreshnessRequirement)return {raw.status,raw.reason};
    if(timing.status==TemporalStatus::ProvedStale)return {Status::Unknown,Reason::Stale};
    return {Status::Unknown,timing.status==TemporalStatus::Unavailable?Reason::TimingUnavailable:Reason::TimingUncertified};
}
std::optional<BoundedSeconds> lineage_time(const PublicationView& view,const Lineage& lineage,LineageFlag present,
    LineageFlag mapped,std::uint64_t ns) noexcept {
    if(!lineage_has(lineage,present) || !lineage_has(lineage,mapped))return {};
    return mapped_time(view.engine.temporal->preparation.policy.mapping,ns);
}
void write_role_clocks(PublicationView& view,std::span<double> row,const Lineage& lineage) noexcept {
    const auto source=lineage_time(view,lineage,LineageFlag::SourceData,LineageFlag::SourceMappingValid,lineage.source_data_ns);
    const auto input=lineage_time(view,lineage,LineageFlag::Input,LineageFlag::InputMappingValid,lineage.input_ns);
    const auto result=lineage_time(view,lineage,LineageFlag::Result,LineageFlag::ResultMappingValid,lineage.result_ns);
    if(source)optional_field(row,10,7,source->value);
    if(input)optional_field(row,11,8,input->value);
    if(result){optional_field(row,5,2,result->value);bounds_field(row,12,9,result->bounds);}
}
void write_expiry_bounds(std::span<double> row,const ExpiryEnvelope& expiry) noexcept {
    if(expiry.scope==ExpiryScope::AllRequired && (expiry.presence&3)==3)
        bounds_field(row,16,13,TimeBounds{expiry.lower,expiry.upper});
    else if(expiry.scope==ExpiryScope::KnownWitnessesOnly && (expiry.presence&6)==6)
        optional_field(row,17,14,expiry.upper);
}
void write_role_bounds(PublicationView& view,std::span<double> row,const PersistentTemporalProof& proof) noexcept {
    const auto& lineage=proof.lineage;
    if(lineage_has(lineage,LineageFlag::SupportBounds))bounds_field(row,8,5,TimeBounds{lineage.support_lower,lineage.support_upper});
    write_role_clocks(view,row,lineage);
    if(view.publication && lineage_has(lineage,LineageFlag::SupportBounds))
        bounds_field(row,14,11,signal_contracts::subtract_time_bounds(view.publication->bounds,{lineage.support_lower,lineage.support_upper}));
    write_expiry_bounds(row,proof.expiry);
}
void write_role_publication(const PublicationView& view,std::span<double> row,const Lineage& lineage) noexcept {
    if(view.publication){
        optional_field(row,7,4,view.publication->value);
        if(lineage_has(lineage,LineageFlag::SupportNominal)){
            const auto nominal=signal_contracts::subtract_time_bounds({view.publication->value,view.publication->value},
                {lineage.support_nominal,lineage.support_nominal});
            if(nominal)optional_field(row,6,3,view.publication->value-lineage.support_nominal);
        }
    }
}
void write_role(PublicationView& view,unsigned index,const Estimate& raw,const PersistentTemporalProof& proof,TemporalVerdict timing) noexcept {
    auto row=std::span(view.patch.estimates).subspan(index*21,21);
    const auto assessment=public_assessment(raw,timing);row[1]=double(assessment.first);row[2]=double(assessment.second);
    if(raw.score)optional_field(row,3,0,*raw.score);
    if(lineage_has(proof.lineage,LineageFlag::SupportNominal))optional_field(row,4,1,proof.lineage.support_nominal);
    write_role_publication(view,row,proof.lineage);
    write_role_bounds(view,row,proof);
    row[18]=double(timing.status);row[19]=double(timing.reason);row[20]=double(proof.expiry.scope);
}
std::uint64_t role_receipt_counters(const PublicationView& view,std::span<std::uint64_t> row,const Lineage& leaf) noexcept {
    std::uint64_t flags=0;
    if(lineage_has(leaf,LineageFlag::Identity)){row[0]=leaf.analysis_version;flags|=1;}
    constexpr std::array present{LineageFlag::SourceData,LineageFlag::Input,LineageFlag::Result};
    const std::array counters{leaf.source_data_ns,leaf.input_ns,leaf.result_ns};
    const auto& mapping=view.engine.temporal->preparation.policy.mapping;
    for(unsigned i=0;i<3;++i)if(lineage_has(leaf,present[i]) && (mapping.flags&std::uint32_t(MappingFlag::Reference))){
        row[1+i]=counters[i];row[4+i]=mapping.mapping_ref;flags|=(1ULL<<(1+i))|(1ULL<<(4+i));
    }
    return flags;
}
std::uint64_t role_receipt_flags(const PersistentTemporalProof& proof,bool no_expiry) noexcept {
    std::uint64_t flags=0;const auto& leaf=proof.lineage;
    if(proof.expiry.flags&1)flags|=1ULL<<8;
    constexpr std::array complete{LineageFlag::CompleteSupport,LineageFlag::CompleteSource,LineageFlag::CompleteInput,LineageFlag::CompletionChecked};
    for(unsigned i=0;i<complete.size();++i)if(lineage_has(leaf,complete[i]))flags|=1ULL<<(9+i);
    if(no_expiry)flags|=1ULL<<13;
    return flags;
}
void write_role_receipts(PublicationView& view,unsigned index,const PersistentTemporalProof& proof,bool no_expiry) noexcept {
    auto row=std::span(view.patch.diagnostics).subspan(35+10*index,10);
    auto flags=role_receipt_counters(view,row,proof.lineage);
    if((proof.expiry.presence&6)==6){row[8]=proof.expiry.witness_id;row[9]=proof.expiry.witness_version;flags|=1ULL<<7;}
    row[7]=flags|role_receipt_flags(proof,no_expiry);
}
enum class Hold {Absent,Held,Expired,Uncertain};
Hold episode_hold(const PublicationView& view,const DynamicsSnapshot& episode) noexcept {
    if(!episode.change.present)return Hold::Absent;
    const auto& mapping=view.engine.temporal->preparation.policy.mapping;
    if(!view.publication || !(mapping.flags&std::uint32_t(MappingFlag::CoordinateError)))return Hold::Uncertain;
    const auto point=signal_contracts::point_time_bounds(episode.change.confirm_s);
    const auto confirm=point?signal_contracts::widen_time_bounds(*point,mapping.coordinate_error_s):std::nullopt;
    const auto expiry=confirm?signal_contracts::add_time_bounds(*confirm,{view.engine.cfg.change_hold_s,view.engine.cfg.change_hold_s}):std::nullopt;
    if(!confirm || !expiry)return Hold::Uncertain;
    const auto publication=view.publication->bounds;
    if(publication.lower>expiry->upper)return Hold::Expired;
    return publication.lower>=confirm->upper && publication.upper<=expiry->lower?Hold::Held:Hold::Uncertain;
}
struct DynamicsChoice {
    const DynamicsSnapshot* value=nullptr;
    const PersistentTemporalProof* proof=nullptr;
    TemporalVerdict timing;
    bool held=false;
};
DynamicsChoice select_episode(const PublicationView& view,unsigned index) noexcept {
    const auto& temporal=*view.engine.temporal;const auto proofs=temporal.sealed();
    const auto& value=temporal.dynamics[index];const auto hold=episode_hold(view,value);
    if(hold==Hold::Absent || hold==Hold::Expired)return {};
    const auto* proof=&proofs[5+index];auto timing=role_verdict(view,*proof);
    if(timing.status==TemporalStatus::ProvedStale)return {};
    if(hold==Hold::Uncertain)timing={TemporalStatus::Uncertified,TemporalReason::HoldBoundUncertain};
    return {&value,proof,timing,hold==Hold::Held && timing.status==TemporalStatus::CertifiedFresh};
}
DynamicsChoice select_dynamics(const PublicationView& view) noexcept {
    const auto& temporal=*view.engine.temporal;const auto proofs=temporal.sealed();
    for(const unsigned index:std::array{0U,2U}){
        const auto choice=select_episode(view,index);if(choice.value)return choice;
    }
    if(temporal.dynamics[3].rate)return {&temporal.dynamics[3],&proofs[8],role_verdict(view,proofs[8]),false};
    return {};
}
void change_row(std::span<double> row,const Change& change) noexcept {
    row[0]=1;row[1]=double(change.acoustic_only);row[2]=change.from_bpm;row[3]=change.to_bpm;
    row[4]=change.point_s;row[5]=change.confirm_s;row[6]=change.spread;row[7]=change.group;row[8]=change.intervals;
}
void write_changes(PublicationView& view,const DynamicsChoice& selected) noexcept {
    if(selected.value && selected.held)change_row(std::span(view.patch.changes).first(9),selected.value->change);
    const auto& temporal=*view.engine.temporal;const auto& previous=temporal.dynamics[1];
    if(episode_hold(view,previous)==Hold::Held && role_verdict(view,temporal.sealed()[6]).status==TemporalStatus::CertifiedFresh)
        change_row(std::span(view.patch.changes).subspan(9,9),previous.change);
}
void raw_diagnostics(PublicationView& view) noexcept {
    auto& d=view.patch.diagnostics;const auto& raw=view.engine.out;
    d[0]=raw.history_frames;d[1]=raw.positive_changes;d[2]=raw.cost_units;d[3]=raw.possible_cost_units;
    d[4]=raw.evidence_group_overflow;d[5]=raw.subdivision_recovery_count;d[6]=raw.heavy_executed;d[7]=std::uint64_t(raw.schedule);
    d[8]=std::uint64_t(raw.reset);d[9]=raw.onset_channel_count;d[10]=raw.onset_fusion_dropped;
    d[11]=raw.candidate_count;d[12]=raw.event_count;
}

void global_diagnostics(PublicationView& view) noexcept {
    raw_diagnostics(view);
    auto& d=view.patch.diagnostics;const auto& input=view.input;
    d[13]=2;d[14]=2;d[15]=input.context_generation;d[16]=input.producer_invocation;
    d[17]=input.analysis_version;d[18]=input.kernel_profile;d[19]=15;
}
void mapping_identity(std::span<std::uint64_t> d,const ClockMappingRecord& mapping) noexcept {
    constexpr std::array fields{MappingFlag::Provider,MappingFlag::ProviderEpoch,MappingFlag::SourceDomain,MappingFlag::SourceEpoch};
    const std::array values{mapping.provider_id,mapping.provider_epoch,mapping.source_domain_id,mapping.source_epoch};
    for(unsigned i=0;i<4;++i)if(mapping.flags&std::uint32_t(fields[i])){d[20+i]=values[i];d[19]|=1ULL<<(4+i);}
}
void mapping_diagnostics(PublicationView& view) noexcept {
    auto& d=view.patch.diagnostics;const auto& policy=view.engine.temporal->preparation.policy;const auto& mapping=policy.mapping;
    mapping_identity(d,mapping);
    if(publication_sample_known(*view.engine.temporal,view.input)){d[24]=view.input.publication.ns;d[19]|=1ULL<<8;}
    if(view.publication && (d[19]&0x1f0)==0x1f0 && (mapping.flags&std::uint32_t(MappingFlag::Reference))){d[25]=mapping.mapping_ref;d[19]|=1ULL<<9;}
    d[26]=std::uint64_t(view.input.boundary);d[27]=std::uint64_t(policy.visibility_boundary);d[28]=std::uint64_t(policy.source_boundary);
    d[29]=1;d[30]=1;
}
void state_diagnostics(PublicationView& view) noexcept {
    auto state=std::span(view.patch.state);const auto& raw=view.engine.out;const auto& policy=view.engine.temporal->preparation.policy;
    optional_field(state,7,6,raw.raw_support?std::optional<double>{*raw.raw_support}:std::nullopt);
    optional_field(state,8,7,raw.periodicity?std::optional<double>{*raw.periodicity}:std::nullopt);
    if(lineage_has(view.engine.temporal->acf().lineage,LineageFlag::ContentBoundsValid))optional_field(state,9,8,raw.last_acf_t_obs);
    state[10]=raw.activity;state[11]=raw.onset_contrast;
    optional_field(state,20,17,policy.required_lead_s);optional_field(state,24,21,policy.visibility_lag_bound_s);
    bounds_field(state,14,11,view.visibility);
    if(view.publication){
        const auto offset=signal_contracts::subtract_time_bounds(view.publication->bounds,{view.publication->value,view.publication->value});
        if(offset)optional_field(state,25,22,std::max(-offset->lower,offset->upper));
    }
}
struct ForecastTarget {
    double nominal=0,previous=0;
    TimeBounds target,prior;
};
std::optional<TimeBounds> grid_tick_bounds(TimeBounds phase,TimeBounds period,double ordinal,double error) noexcept {
    const auto offset=signal_contracts::multiply_time_bounds(period,{ordinal,ordinal});
    const auto target=offset?signal_contracts::add_time_bounds(phase,*offset):std::nullopt;
    return target?signal_contracts::widen_time_bounds(*target,error):std::nullopt;
}

std::optional<ForecastTarget> bounded_forecast_target(const PublicationView& view,const TickNeighbor& tick,double decision_time) noexcept {
    const auto& raw=view.engine.out;
    const auto& mapping=view.engine.temporal->preparation.policy.mapping;
    const auto phase=signal_contracts::point_time_bounds(*raw.grid_phase_s),period=signal_contracts::point_time_bounds(*raw.grid_period_s);
    if(!phase || !period)return {};
    const auto target=grid_tick_bounds(*phase,*period,tick.ordinal,mapping.coordinate_error_s);
    const auto prior=grid_tick_bounds(*phase,*period,tick.ordinal-1,mapping.coordinate_error_s);
    if(!target || !prior)return {};
    if(tick.nominal<=decision_time || tick.previous>decision_time || tick.nominal<target->lower || tick.nominal>target->upper ||
        tick.previous<prior->lower || tick.previous>prior->upper)return {};
    return ForecastTarget{tick.nominal,tick.previous,*target,*prior};
}
std::optional<double> forecast_decision_time(const PublicationView& view) noexcept {
    if(view.engine.out.rhythm_grid.reason!=Reason::EnergyPhase)return view.publication->value;
    const auto& timing=*view.engine.temporal;
    const auto& grid=timing.sealed()[2].lineage;
    if(!complete_lineage(grid))return {};
    const auto ready=mapped_time(timing.preparation.policy.mapping,grid.result_ns);
    return ready?std::optional{ready->value}:std::nullopt;
}
std::optional<TickNeighbor> strict_future_grid_tick(double now,double phase,double period) noexcept {
    constexpr double maximum_ordinal=9007199254740991.;
    auto tick=tick_neighbor(now,phase,period,TickConvention::StrictFuture);
    if(!std::isfinite(tick.ordinal) || std::abs(tick.ordinal)>maximum_ordinal)return {};
    // The quotient can round to the wrong side of an integer grid boundary.
    if(tick.nominal<=now || tick.previous>now){
        const auto adjacent=tick.ordinal+(tick.nominal<=now?1.:-1.);
        if(std::abs(adjacent)>maximum_ordinal)return {};
        tick={adjacent,phase+adjacent*period,phase+(adjacent-1)*period};
    }
    return tick;
}
std::optional<ForecastTarget> alternate_forecast_target(const Engine& engine) noexcept {
    if(!engine.alternate_grid_samples)return {};
    const auto [anchor,period]=*engine.alternate_grid_samples;
    constexpr auto rate=signal_contracts::streaming_rhythm_profile::analysis_rate_hz;
    const auto previous=signal_contracts::unsigned_ratio_seconds(anchor,rate);
    const auto target=signal_contracts::unsigned_ratio_seconds(anchor+period,rate);
    if(!previous || !target)return {};
    return ForecastTarget{target->value,previous->value,target->bounds,previous->bounds};
}
std::optional<ForecastTarget> forecast_target(const PublicationView& view) noexcept {
    const auto& raw=view.engine.out;
    if(!view.publication || !raw.grid_phase_s || !raw.grid_period_s || *raw.grid_period_s<=0)return {};
    if(raw.rhythm_grid.reason==Reason::BTrackPhase)return alternate_forecast_target(view.engine);
    const auto selected_time=forecast_decision_time(view);
    if(!selected_time)return {};
    const auto tick=strict_future_grid_tick(*selected_time,*raw.grid_phase_s,*raw.grid_period_s);
    if(!tick)return {};
    return bounded_forecast_target(view,*tick,*selected_time);
}
ForecastReason forecast_clock_reason(TemporalReason reason) noexcept {
    if(reason==TemporalReason::ClockUnavailable)return ForecastReason::ClockUnavailable;
    if(reason==TemporalReason::MappingExpired)return ForecastReason::MappingExpired;
    if(reason==TemporalReason::IncompatibleClockEpoch)return ForecastReason::IncompatibleClockEpoch;
    if(reason==TemporalReason::InvalidBounds)return ForecastReason::InvalidBounds;
    if(reason==TemporalReason::NoSupport || reason==TemporalReason::ProvenanceUnknown || reason==TemporalReason::DependencyUnavailable ||
        reason==TemporalReason::CompletionUnavailable)return ForecastReason::ProvenanceUnknown;
    return ForecastReason::MappingInvalid;
}
void forecast_status(PublicationView& view,ForecastDisposition disposition,ForecastReason reason,
    ForecastHorizonCertificate horizon=ForecastHorizonCertificate::Unavailable) noexcept {
    view.patch.diagnostics[31]=std::uint64_t(disposition);view.patch.diagnostics[32]=std::uint64_t(reason);
    view.patch.diagnostics[34]=std::uint64_t(horizon);
}
void forecast_target_fields(PublicationView& view,const ForecastTarget& target) noexcept {
    auto state=std::span(view.patch.state);
    optional_field(state,12,9,target.nominal);optional_field(state,13,10,target.previous);
    bounds_field(state,16,13,target.target);bounds_field(state,18,15,target.prior);
    view.patch.diagnostics[33]=std::uint64_t(ForecastHorizonKind::NominalStrictFuture);
    if(signal_contracts::subtract_time_bounds({target.nominal,target.nominal},{view.publication->value,view.publication->value}))
        optional_field(state,23,20,target.nominal-view.publication->value);
}
void certify_forecast(PublicationView& view,const ForecastTarget& target,TimeBounds lead) noexcept {
    const auto& policy=view.engine.temporal->preparation.policy;
    const bool horizon=target.prior.upper<=view.visibility->lower && view.visibility->upper<target.target.lower;
    if(!horizon){forecast_status(view,ForecastDisposition::Uncertified,ForecastReason::HorizonUncertain,ForecastHorizonCertificate::Uncertified);return;}
    if(!policy.required_lead_s || lead.lower<*policy.required_lead_s){
        forecast_status(view,ForecastDisposition::Uncertified,ForecastReason::InsufficientLeadBound,ForecastHorizonCertificate::CertifiedPredictedGrid);return;
    }
    forecast_status(view,ForecastDisposition::Timely,ForecastReason::None,ForecastHorizonCertificate::CertifiedPredictedGrid);
    optional_field(std::span(view.patch.state),5,4,target.nominal);
}
void qualify_forecast(PublicationView& view,TemporalVerdict grid,const std::optional<ForecastTarget>& target,
    std::optional<TimeBounds> lead) noexcept {
    if(view.clock_reason!=TemporalReason::None){forecast_status(view,ForecastDisposition::Uncertified,forecast_clock_reason(view.clock_reason));return;}
    if(!view.visibility){forecast_status(view,ForecastDisposition::Uncertified,ForecastReason::VisibilityUnbounded);return;}
    if(grid.status!=TemporalStatus::CertifiedFresh || view.patch.estimates[43]!=double(Status::Determined)){
        forecast_status(view,ForecastDisposition::Uncertified,ForecastReason::FreshnessBoundUncertain);return;
    }
    if(!target || !lead){forecast_status(view,ForecastDisposition::Unavailable,ForecastReason::InvalidTarget);return;}
    certify_forecast(view,*target,*lead);
}
bool proved_late(const PublicationView& view,const std::optional<ForecastTarget>& target,std::optional<TimeBounds> lead) noexcept {
    const auto required=view.engine.temporal->preparation.policy.required_lead_s;
    return target && view.visibility && required &&
        (target->target.upper<=view.visibility->lower || (lead && lead->upper<*required));
}

bool forecast_role_available(PublicationView& view,TemporalVerdict grid) noexcept {
    if(view.engine.out.rhythm_grid.status!=Status::Determined){forecast_status(view,ForecastDisposition::Unavailable,ForecastReason::GridUnavailable);return false;}
    if(grid.status==TemporalStatus::ProvedStale){forecast_status(view,ForecastDisposition::Unavailable,ForecastReason::StaleSupport);return false;}
    if(grid.status==TemporalStatus::Unavailable){forecast_status(view,ForecastDisposition::Unavailable,forecast_clock_reason(grid.reason));return false;}
    return true;
}
void write_forecast(PublicationView& view,TemporalVerdict grid) noexcept {
    grid=visible_grid_verdict(view,grid);
    if(!forecast_role_available(view,grid))return;
    const auto target=forecast_target(view);
    if(target)forecast_target_fields(view,*target);
    const auto lead=target && view.visibility?signal_contracts::subtract_time_bounds(target->target,*view.visibility):std::nullopt;
    bounds_field(std::span(view.patch.state),21,18,lead);
    if(proved_late(view,target,lead)){forecast_status(view,ForecastDisposition::Late,ForecastReason::ProvedLeadViolation);return;}
    qualify_forecast(view,grid,target,lead);
}
void scalar_value(PublicationPatch& patch,unsigned port,std::optional<double> value) noexcept {
    if(!value || !dsp_kernels::detail::finite_float_range(*value))return;
    patch.legacy[port]=float(*value);patch.legacy_present|=std::uint16_t(1U<<port);
}
void write_legacy_diagnostics(PublicationView& view) noexcept {
    auto& patch=view.patch;const auto& raw=view.engine.out;
    scalar_value(patch,7,raw.activity);if(raw.periodicity)scalar_value(patch,8,*raw.periodicity);
    scalar_value(patch,9,raw.cost_units);if(raw.accent_events.score)scalar_value(patch,10,*raw.accent_events.score);
}
void write_legacy_grid(PublicationView& view,std::uint32_t state_mask) noexcept {
    auto& patch=view.patch;const auto& state=patch.state;
    if((state_mask&12)==12 && view.publication)scalar_value(patch,4,normalized_grid_phase(view.publication->value,state[4],state[3]));
    if(state_mask&16)scalar_value(patch,5,state[5]);
    if(state_mask&32)scalar_value(patch,6,state[6]);
}

void write_legacy(PublicationView& view) noexcept {
    auto& patch=view.patch;const auto& raw=view.engine.out;const auto& state=patch.state;
    if(raw.candidate_count)scalar_value(patch,0,raw.candidates[0].bpm);
    const auto state_mask=std::uint32_t(state[0]);
    if(state_mask&1)scalar_value(patch,1,state[1]);
    if(raw.tempo.score)scalar_value(patch,2,*raw.tempo.score);
    scalar_value(patch,3,patch.estimates[22]);scalar_value(patch,11,patch.estimates[43]);
    write_legacy_grid(view,state_mask);
    write_legacy_diagnostics(view);
}
void write_octave(PublicationPatch& patch,const Octave& octave) noexcept {
    patch.octave={double((octave.chosen_bpm?1:0)|(octave.gap?2:0)),double(octave.status),double(octave.reason),
        octave.chosen_bpm.value_or(0),octave.gap.value_or(0),double(octave.groups)};
}
void qualified_state(PublicationView& view,const DynamicsChoice& dynamics) noexcept {
    const auto& raw=view.engine.out;auto state=std::span(view.patch.state);
    if(view.patch.estimates[22]==double(Status::Determined)){
        optional_field(state,1,0,raw.bpm?std::optional<double>{*raw.bpm}:std::nullopt);optional_field(state,2,1,raw.period_s);
    }
    if(view.patch.estimates[43]==double(Status::Determined)){
        optional_field(state,3,2,raw.grid_period_s);optional_field(state,4,3,raw.grid_phase_s);
    }
    if(dynamics.value && dynamics.timing.status==TemporalStatus::CertifiedFresh && dynamics.value->assessment.status!=Status::Unknown)
        optional_field(state,6,5,dynamics.value->rate?std::optional<double>{*dynamics.value->rate}:std::nullopt);
}
const PersistentTemporalProof& receipt_proof(unsigned index,const PersistentTemporalProof& grid,
    const DynamicsChoice& dynamics,const PersistentTemporalProof& empty,std::span<const PersistentTemporalProof> proofs) noexcept {
    if(index==2)return grid;
    if(index==3)return dynamics.proof?*dynamics.proof:empty;
    return proofs[index>3?index-1:index];
}
void auxiliary_roles(PublicationView& view,const DynamicsChoice& dynamics) noexcept {
    const auto& raw=view.engine.out;const auto proofs=view.engine.temporal->sealed();
    Estimate empty;empty.status=Status::Unknown;empty.reason=Reason::InsufficientEvidence;const PersistentTemporalProof no_proof;
    write_role(view,3,dynamics.value?dynamics.value->assessment:empty,dynamics.proof?*dynamics.proof:no_proof,dynamics.timing);
    write_role(view,4,raw.evidence,proofs[3],role_verdict(view,proofs[3],true));
    write_role(view,5,raw.diagnostics,proofs[4],role_verdict(view,proofs[4],true));
    const auto grid=required_grid_proof(*view.engine.temporal,raw.rhythm_grid.reason==Reason::BTrackPhase);
    for(unsigned i=0;i<6;++i){
        const auto& proof=receipt_proof(i,grid,dynamics,no_proof,proofs);
        write_role_receipts(view,i,proof,i>=4);
    }
}

void project_roles(PublicationView& view) noexcept {
    const auto& raw=view.engine.out;const auto proofs=view.engine.temporal->sealed();const auto dynamics=select_dynamics(view);
    const bool alternate=raw.rhythm_grid.reason==Reason::BTrackPhase;
    const auto grid_proof=required_grid_proof(*view.engine.temporal,alternate);
    const auto tempo=role_verdict(view,proofs[1]);const auto grid=required_grid_verdict(tempo,role_verdict(view,grid_proof),alternate);
    write_role(view,0,raw.accent_events,proofs[0],role_verdict(view,proofs[0]));
    write_role(view,1,raw.tempo,proofs[1],tempo);write_role(view,2,raw.rhythm_grid,grid_proof,grid);
    auxiliary_roles(view,dynamics);qualified_state(view,dynamics);write_changes(view,dynamics);write_forecast(view,grid);
}
void project_publication(PublicationView& view) noexcept {
    global_diagnostics(view);mapping_diagnostics(view);state_diagnostics(view);project_roles(view);
    write_octave(view.patch,view.engine.out.octave);write_legacy(view);
}
bool select_streaming_tempo(const PublicationView& view,SelectedTempo& selected) noexcept {
    const auto& output=view.engine.out;
    if(output.tempo.status!=Status::Determined || !output.bpm)return false;
    const auto& proof=view.engine.temporal->sealed()[1];
    const auto verdict=role_verdict_at(view,proof,*view.visibility);
    selected.timing_status=verdict.status;selected.timing_reason=verdict.reason;
    if(verdict.status!=TemporalStatus::CertifiedFresh)return false;
    selected.method=SelectedTempoMethod::StreamingRhythm;
    selected.bpm=*output.bpm;selected.t_obs_s=proof.lineage.support_nominal;
    selected.ready_ns=proof.lineage.result_ns;
    selected.expiry_s=TimeBounds{proof.expiry.lower,proof.expiry.upper};
    return true;
}
TemporalReason alternate_tempo_context(const Engine& e,const AlternateTempoInput& candidate) noexcept {
    const auto& timing=*e.temporal;
    const auto& map=timing.preparation.policy.mapping;
    if(candidate.source_epoch!=e.epoch || candidate.source_epoch!=map.source_epoch)return TemporalReason::IncompatibleClockEpoch;
    if(!exact_source_mapping(map))return TemporalReason::MappingInvalid;
    if(e.out.reset!=Reset::None)return TemporalReason::DependencyUnavailable;
    return complete_lineage(timing.current)?TemporalReason::None:TemporalReason::ProvenanceUnknown;
}
bool admit_alternate_tempo(const Engine& e,const AlternateTempoInput& candidate,SelectedTempo& selected) noexcept {
    if(!std::isfinite(candidate.bpm) || candidate.bpm<e.cfg.min_bpm || candidate.bpm>e.cfg.max_bpm ||
        e.sample_rate!=signal_contracts::streaming_rhythm_profile::analysis_rate_hz ||
        e.cfg.feature_hop_samples!=signal_contracts::streaming_rhythm_profile::hop_samples){
        selected.timing_status=TemporalStatus::Unavailable;selected.timing_reason=TemporalReason::NoSupport;
        selected.rejection=SelectedTempoRejection::IncompatibleCandidate;
        return false;
    }
    const auto reason=alternate_tempo_context(e,candidate);
    if(reason==TemporalReason::None)return true;
    selected.timing_status=TemporalStatus::Unavailable;selected.timing_reason=reason;
    return false;
}
bool streaming_tempo_conflict(const Engine& e,const AlternateTempoInput& candidate) noexcept {
    if(e.primary_conflict || e.subdivision_conflict)return true;
    if(e.out.octave.status==Status::Ambiguous && e.out.octave.reason!=Reason::NoIndependentAccents)return true;
    const double period=60/candidate.bpm;
    if(e.out.period_s && !equivalent(*e.out.period_s,period,e.cfg.feature_rate_fps))return true;
    return e.out.octave.chosen_bpm && !equivalent(60/ *e.out.octave.chosen_bpm,period,e.cfg.feature_rate_fps);
}
std::optional<BoundedSeconds> tempo_witness_support(const Engine& e,const TempoUpdateWitness& witness) noexcept {
    const auto& timing=*e.temporal;
    const auto& map=timing.preparation.policy.mapping;
    const auto& current=timing.input.dependency;
    const auto& source=witness.dependency;
    if(!source.ticket || !complete_dependency(source) || source.mapping_ref!=map.mapping_ref ||
        source.context_generation!=current.context_generation || source.ticket>current.ticket ||
        source.accepted_source_end>current.accepted_source_end || source.source_offer_ns>current.source_offer_ns)return {};
    if(witness.sample>e.sample_index || witness.sample%600 || witness.ready.flags!=7 || witness.ready.reason ||
        witness.ready.ns<source.source_offer_ns || witness.ready.ns>timing.input.input_ready.ns ||
        mapping_reason(map,source.source_offer_ns)!=TemporalReason::None)return {};
    const auto support=signal_contracts::unsigned_ratio_seconds(witness.sample,36000);
    const auto prefix=signal_contracts::unsigned_ratio_seconds(source.accepted_source_end,48000);
    const auto ready=mapped_time(map,witness.ready.ns);
    if(!support || !prefix || !ready || support->bounds.upper>=prefix->bounds.lower || support->bounds.upper>ready->bounds.lower)return {};
    return support;
}
bool ordered_tempo_witnesses(const AlternateTempoInput& candidate) noexcept {
    const auto& comb=candidate.comb;const auto& update=candidate.update;
    return comb.sample<=update.sample && comb.ready.ns<=update.ready.ns &&
        comb.dependency.ticket<=update.dependency.ticket && comb.dependency.accepted_source_end<=update.dependency.accepted_source_end &&
        comb.dependency.source_offer_ns<=update.dependency.source_offer_ns;
}
std::optional<TimeBounds> alternate_tempo_expiry(const Engine& e,TimeBounds comb,TimeBounds update) noexcept {
    const auto& leases=e.temporal->preparation.policy.leases;
    const auto observation=leases[unsigned(Primitive::CachedACF)],estimate=leases[unsigned(Primitive::PreviousSupportedTempo)];
    if(!observation || !estimate || *observation<=0 || *estimate<=0)return {};
    const auto maximum_age=e.cfg.max_age_s;
    const auto comb_lease=std::min(*observation,maximum_age),update_lease=std::min(*estimate,maximum_age);
    const auto first=signal_contracts::add_time_bounds(comb,{comb_lease,comb_lease});
    const auto last=signal_contracts::add_time_bounds(update,{update_lease,update_lease});
    if(!first || !last)return {};
    return TimeBounds{std::min(first->lower,last->lower),std::min(first->upper,last->upper)};
}
TemporalVerdict tempo_expiry_verdict(TimeBounds visibility,const std::optional<TimeBounds>& expiry) noexcept {
    if(!expiry)return {TemporalStatus::Uncertified,TemporalReason::FreshnessBoundUncertain};
    if(visibility.lower>expiry->upper)return {TemporalStatus::ProvedStale,TemporalReason::KnownComponentExpired};
    if(visibility.upper>expiry->lower)return {TemporalStatus::Uncertified,TemporalReason::FreshnessBoundUncertain};
    return {TemporalStatus::CertifiedFresh,TemporalReason::None};
}
struct QualifiedAlternateTempo {double t_obs_s;TimeBounds expiry;};
std::optional<QualifiedAlternateTempo> certify_alternate_tempo(const PublicationView& view,const AlternateTempoInput& candidate,
                                                               SelectedTempo& selected) noexcept {
    const auto& engine=view.engine;
    const auto comb=tempo_witness_support(engine,candidate.comb),update=tempo_witness_support(engine,candidate.update);
    if(!comb || !update || !ordered_tempo_witnesses(candidate)){
        selected.timing_status=TemporalStatus::Unavailable;selected.timing_reason=TemporalReason::DependencyUnavailable;
        return {};
    }
    const auto expiry=alternate_tempo_expiry(engine,comb->bounds,update->bounds);
    const auto verdict=tempo_expiry_verdict(*view.visibility,expiry);
    selected.timing_status=verdict.status;selected.timing_reason=verdict.reason;
    if(verdict.status!=TemporalStatus::CertifiedFresh)return {};
    return QualifiedAlternateTempo{comb->value,*expiry};
}
void select_alternate_tempo(const PublicationView& view,const AlternateTempoInput& candidate,SelectedTempo& selected) noexcept {
    if(!admit_alternate_tempo(view.engine,candidate,selected))return;
    const auto qualified=certify_alternate_tempo(view,candidate,selected);
    if(!qualified)return;
    if(streaming_tempo_conflict(view.engine,candidate)){
        selected.rejection=SelectedTempoRejection::StreamingConflict;
        return;
    }
    selected.method=SelectedTempoMethod::BTrack;
    selected.bpm=candidate.bpm;selected.t_obs_s=qualified->t_obs_s;
    selected.ready_ns=candidate.update.ready.ns;selected.expiry_s=qualified->expiry;
}
void select_tempo(const PublicationView& view,const AlternateTempoInput* alternate,SelectedTempo& selected) noexcept {
    if(!view.patch.available || !view.visibility || view.clock_reason!=TemporalReason::None){
        selected.timing_reason=view.clock_reason!=TemporalReason::None?view.clock_reason:TemporalReason::FreshnessBoundUncertain;
        return;
    }
    if(!select_streaming_tempo(view,selected) && alternate)select_alternate_tempo(view,*alternate,selected);
}
bool publication_available(const Engine& engine,const PublicationInput& input) noexcept {
    if(engine.temporal->failure!=StreamingReason::None || !publication_sample_known(*engine.temporal,input))return false;
    for(std::size_t i=0;i<engine.out.event_count;++i)if(!engine.out.events[i].t_ready)return false;
    return true;
}
}
bool publication_patch(const Engine& engine,const PublicationInput& input,PublicationPatch& patch,
                       const AlternateTempoInput* alternate,SelectedTempo* selected) noexcept {
    if(!engine.temporal || !engine.temporal->processed || !publication_key(engine,input) || !publication_order(*engine.temporal,input))return false;
    patch={};PublicationView view{engine,input,patch};view.clock_reason=publication_clock_reason(*engine.temporal,input);
    if(view.clock_reason==TemporalReason::None)view.publication=mapped_time(engine.temporal->preparation.policy.mapping,input.publication.ns);
    view.visibility=visible_publication(engine.temporal->preparation.policy,view.publication);
    project_publication(view);
    patch.available=publication_available(engine,input);
    if(selected)select_tempo(view,alternate,*selected);
    return true;
}
}
