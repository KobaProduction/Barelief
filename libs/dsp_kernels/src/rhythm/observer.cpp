#include "state.h"

namespace dsp_kernels::rhythm::detail {
namespace {
bool same_event(const Accent& a,const Accent& b) noexcept {
    return rounded(a.t_obs,6)==rounded(b.t_obs,6) && a.provenance==b.provenance && a.kind==b.kind;
}
unsigned kind_order(Kind kind) noexcept {
    constexpr std::array<unsigned,5> order{0,3,1,2,4};
    return order[unsigned(kind)];
}
bool event_order(const Event& a,const Event& b) noexcept {
    const auto& x=a.observation;const auto& y=b.observation;
    return std::tuple{x.t_obs,x.provenance,kind_order(x.kind)}<std::tuple{y.t_obs,y.provenance,kind_order(y.kind)};
}
template<class T,std::size_t N,class Time> void expire_ring(Ring<T,N>& ring,double oldest,Time time) noexcept {
    while(ring.count && time(ring[0])<oldest)ring.pop();
}
void clear_analysis(Engine& e) noexcept {
    e.flux.clear();e.acf.clear();
    e.centered_count=0;e.lag_count=0;e.first_lag=0;
    e.contributions.fill(0);
}
void clear_onset_observer(Engine& e) noexcept {
    e.onsets.reset();e.onset_fusion.reset();e.onset_observer_dirty=false;
}
void clear_observations(Engine& e) noexcept {
    clear_analysis(e);e.times.clear();e.typed.clear();e.seen.clear();e.groups.clear();
    clear_onset_observer(e);
}
void reset_observation_progress(Engine& e) noexcept {
    e.initialized=false;
    e.width=0;
    e.history_count=0;
    e.overflow=0;
    e.recovery=0;
    e.refinement_phase=0;
}
void reset_tracking(Engine& e) noexcept {
    e.last_onset.reset();e.last_heavy_obs.reset();e.last_heavy_seq.reset();e.last_determined.reset();
    e.stable_period.reset();e.anchor.reset();e.tracking_start.reset();e.primary_conflict.reset();e.subdivision_conflict.reset();
    e.spectral_last.reset();e.spectral_stable.reset();e.spectral_initial.clear();e.spectral_pending.clear();
    e.change={};e.spectral_change={};
}
bool cadence_gap(const Engine& e,const Frame& f) noexcept {
    if(f.discontinuity)return true;
    if(e.seq==UINT64_MAX || f.sequence!=e.seq+1 || f.sample_index<=e.sample_index || f.t_obs<=e.t_obs)return true;
    const auto samples=f.sample_index-e.sample_index;
    if(e.cfg.feature_hop_samples && samples!=e.cfg.feature_hop_samples)return true;
    return std::abs(double(samples)/f.sample_rate_hz-(f.t_obs-e.t_obs))>2/f.sample_rate_hz;
}
Reset source_issue(const Engine& e,const Frame& f) noexcept {
    if(f.saturated)return Reset::Saturated;
    if(!e.initialized)return Reset::None;
    if(f.epoch!=e.epoch)return Reset::Epoch;
    if(f.profile!=e.profile || f.sample_rate_hz!=e.sample_rate || feature_count(f)!=e.width || f.features.index()!=e.feature_format)return Reset::Profile;
    return cadence_gap(e,f)?Reset::Gap:Reset::None;
}
void ingest_evidence(Engine& e,const Accent& item,Group* group) noexcept {
    if(!group){++e.overflow;return;}
    auto& values=group->times;
    const auto proof=e.temporal?e.temporal->events[e.out.event_count-1]:Lineage{};
    if(!values.count || item.t_obs-values.back()>1e-6)values.push(item.t_obs,proof);
    e.typed.push(item,proof);
}
void feature_flux(Engine& e,const Frame& f) noexcept {
    const auto count=feature_count(f);
    auto current=std::span(e.current_features).first(count);
    auto differences=std::span(e.contributions).first(count);
    for(std::size_t i=0;i<count;++i)current[i]=feature_value(f,i);
    if(!e.width){std::fill(differences.begin(),differences.end(),0.f);return;}
    float positive=0,level=0,previous=0;
    if(!spectral_difference_values(current,std::span(e.features).first(count),differences) ||
       !sum_float32(differences,positive) || !sum_float32(current,level) || !sum_float32(std::span(e.features).first(count),previous))return;
    e.out.activity=positive/float(count);
    e.out.onset_contrast=positive/std::max({1.f/255.f,level,previous});
}
Lineage source_lineage(TemporalState& timing,const AccentSourceReceipt& receipt,double support) noexcept {
    const auto& policy=timing.preparation.policy;
    const auto point=signal_contracts::point_time_bounds(support);
    const auto bounds=point?signal_contracts::widen_time_bounds(*point,policy.mapping.coordinate_error_s):std::nullopt;
    auto leaf=input_lineage(policy,{receipt.dependency,receipt.materialized},support,bounds);
    finish_lineage(leaf,receipt.complete,policy.mapping);
    return timing.mint(leaf);
}
PersistentTemporalProof accent_source_coverage(TemporalState& timing,std::span<const AccentSourceReceipt> sources) noexcept {
    const auto first=source_lineage(timing,sources[0],sources[0].covered_through_s);
    const auto second=source_lineage(timing,sources[1],sources[1].covered_through_s);
    return join_proof(timing.primitive(first,Primitive::OnsetFusion),timing.primitive(second,Primitive::OnsetFusion));
}
void ingest_independent_events(Engine& e,const Frame& f,std::size_t count,std::span<const AccentSourceReceipt> sources) noexcept {
    auto& timing=*e.temporal;
    auto coverage=accent_source_coverage(timing,sources);
    for(std::size_t i=0;i<count;++i){
        const auto event=e.out.events[i].observation;
        const auto& source=sources[accent_from_source(event,sources[0].source)?0:1];
        const auto leaf=source_lineage(timing,source,*event.t_support);
        coverage=join_proof(coverage,timing.primitive(leaf,Primitive::OnsetFusion));
        e.ingest(f,event,&leaf);
    }
    timing.sealed()[0]=coverage;
}
void explicit_events(Engine& e,const Frame& f,std::span<const AccentSourceReceipt> sources) noexcept {
    for(const auto& event:*f.accents)e.out.events[e.out.event_count++].observation=event;
    std::sort(e.out.events.begin(),e.out.events.begin()+std::ptrdiff_t(e.out.event_count),event_order);
    const auto count=e.out.event_count;e.out.event_count=0;
    if(!sources.empty()){ingest_independent_events(e,f,count,sources);return;}
    for(std::size_t i=0;i<count;++i)e.ingest(f,e.out.events[i].observation);
}

std::optional<signal_contracts::TimeBounds> accent_support_bounds(const Accent& item,
    const TimingPolicy& policy) noexcept {
    auto bounds=item.t_support?signal_contracts::point_time_bounds(*item.t_support):std::nullopt;
    if(bounds && (policy.mapping.flags&std::uint32_t(MappingFlag::CoordinateError)))
        return signal_contracts::widen_time_bounds(*bounds,policy.mapping.coordinate_error_s);
    return {};
}
Lineage accent_lineage(Engine& e,const Accent& item,const Lineage* supplied) noexcept {
    if(!e.temporal)return {};
    if(supplied)return *supplied;
    const auto& policy=e.temporal->preparation.policy;
    if(!e.temporal->input.explicit_accents_share_dependency){
        const auto nominal=item.t_support?input_lineage(policy,{},*item.t_support,{}):Lineage{};
        return e.temporal->mint(nominal);
    }
    const auto bounds=accent_support_bounds(item,policy);
    auto proof=e.temporal->mint(input_lineage(policy,e.temporal->input,item.t_support.value_or(item.t_obs),bounds));
    if(!item.t_support)proof.flags&=~std::uint16_t(LineageFlag::SupportNominal);
    return proof;
}
void publish_ingested_event(Engine& e,Event event,const Lineage& proof) noexcept {
    if(e.temporal && (proof.flags&std::uint16_t(LineageFlag::Result))){
        const auto ready=mapped_time(e.temporal->preparation.policy.mapping,proof.result_ns);
        if(ready)event.t_ready=ready->value;
    }
    e.out.events[e.out.event_count++]=event;
    if(e.temporal)e.temporal->events[e.out.event_count-1]=proof;
}
void remember_ingested_time(Engine& e,const Accent& item,const Lineage& proof) noexcept {
    if(!e.times.count || item.t_obs-e.times.back()>1e-6){
        e.times.push(item.t_obs,proof);e.last_onset=item.t_obs;
        if(e.temporal)e.temporal->endpoint(unsigned(TemporalEndpoint::LastOnset))=
            primitive_proof(proof,e.temporal->preparation.policy.leases[unsigned(Primitive::OnsetFusion)]);
    }
}
}
void Engine::reset(bool preserve_sequence) noexcept {
    if(!preserve_sequence && !temporal)event_sequence=0;
    reset_observation_progress(*this);
    adaptive_refinement={};
    energy.reset();
    spectral_role_apex={};
    if(cfg.postdurational_accents)contextual_accent={};
    clear_observations(*this);
    reset_tracking(*this);clear_output(out);
    if(temporal)temporal->reset_values();
}
Reset Engine::accept_source(const Frame& f) noexcept {
    const auto reason=source_issue(*this,f);
    if(reason!=Reset::None)reset(initialized && f.epoch==epoch);
    epoch=f.epoch;return reason;
}
Group* Engine::group(std::uint32_t id,bool create) noexcept {
    for(auto& value:groups.span())if(value.id==id)return &value;
    if(!create || groups.count>=cfg.max_provenance_groups)return nullptr;
    auto& value=groups.values[groups.count++];value={};value.id=id;bind_temporal(*this);return &value;
}
void Engine::ingest(const Frame& frame,Accent item,const Lineage* supplied,Kind spectral_role) noexcept {
    for(std::size_t i=0;i<seen.count;++i)if(same_event(item,seen[i]))return;
    const auto proof=accent_lineage(*this,item,supplied);
    seen.push(item,proof);
    Event event{item,event_sequence++,false,frame.t_ready,0,spectral_role};
    const auto evidence=event.effective_observation();
    auto* provenance_group=group(evidence.group,true);
    event.evidence_omitted=provenance_group==nullptr;
    publish_ingested_event(*this,event,proof);
    ingest_evidence(*this,evidence,provenance_group);
    remember_ingested_time(*this,item,proof);
}
void Engine::expire(double now) noexcept {
    const auto time=[](double t){return t;};
    expire_ring(times,now-cfg.max_event_age_s,time);
    for(auto& g:groups.span())expire_ring(g.times,now-cfg.max_event_age_s,time);
    expire_ring(typed,now-cfg.accent_horizon_s,[](const Accent& a){return a.t_obs;});
}
namespace {
void ingest_fused_events(Engine& e,const Frame& f,const SpectralRoleApex& apex) noexcept {
    if(e.onset_fusion.dropped()){
        const auto dropped=e.onset_fusion.dropped();e.reset(true);
        e.out.reset=Reset::Gap;e.out.onset_fusion_dropped=dropped;return;
    }
    const auto values=e.onset_fusion.output();
    for(std::size_t i=0;i<values.size();++i){
        const auto& event=values[i];
        const auto count=e.out.event_count;
        const auto* proof=e.temporal?&e.temporal->fusion_output[i]:nullptr;
        const auto role=apex.observed==event.peak.t_obs && proof && complete_lineage(*proof)?apex.role:Kind::Unknown;
        e.ingest(f,{event.peak.t_obs,event.peak.strength,Kind::Unknown,1,0,event.peak.t_support},
            proof,role);
        if(e.out.event_count>count)e.out.events[count].source_channels=event.channels;
    }
}

void publish_observed_onsets(Engine& e,std::span<const OnsetObservation> values) noexcept {
    e.out.onset_channel_count=unsigned(values.size());
    std::copy(values.begin(),values.end(),e.out.onset_channels.begin());
    if(e.temporal)for(unsigned i=0;i<e.temporal->channel_count;++i)
        e.temporal->onset_values[i*70+68]=e.temporal->onset_values[i*70+67];
}
void publish_fused_observations(Engine& e,const Frame& f,const SpectralRoleApex& apex) noexcept {
    if(!e.cfg.spectral_role_evidence)ingest_fused_events(e,f,{});
    if(!e.temporal)return;
    const auto receipt=e.temporal->complete(StreamingStage::Fusion);
    e.temporal->finish_fusion(e.onset_fusion,receipt);
    if(e.cfg.spectral_role_evidence)ingest_fused_events(e,f,apex);
    finish_temporal_events(e,receipt);
}
void lose_contextual_accent(Engine& e) noexcept {
    if(!e.cfg.postdurational_accents)return;
    e.contextual_accent={};e.contextual_accent.output.status=ContextualAccentStatus::ContextUnavailable;
}
void assess_fused_accent(Engine& e,const Frame& f,const OnsetObservation& onset) noexcept {
    if(e.out.onset_fusion_dropped){lose_contextual_accent(e);return;}
    auto& context=e.contextual_accent;
    const auto apex=context.pending;
    context.update_pending(f,onset);
    if(!onset.peak && !e.out.event_count)return;
    if(!apex || !onset.peak || e.out.event_count!=1 || onset.peak->t_obs!=apex->observed){
        lose_contextual_accent(e);return;
    }
    const auto& event=e.out.events[0];
    context.accept(event,*apex,event_lineage(e,event),e.cfg.accent_horizon_s);
}
bool clipped_role_input(std::span<const float> input) noexcept {
    return std::any_of(input.begin(),input.end(),[](float band){return band>=1.f;});
}
Kind spectral_role_at_apex(const Engine& e) noexcept {
    if(!e.width || clipped_role_input(e.features) || clipped_role_input(e.current_features))return Kind::Unknown;
    const auto mass=std::span(e.contributions);
    float total=0,upper=0;
    if(!sum_float32(mass,total) || !sum_float32(mass.subspan(32),upper))return Kind::Unknown;
    const bool bass=mass.front()>total*.5f,hat=upper>total*.5f;
    if(bass==hat)return Kind::Unknown;
    return bass?Kind::Bass:Kind::Hat;
}
SpectralRoleApex capture_spectral_role(Engine& e,const Frame& f,const OnsetObservation& onset) noexcept {
    if(!e.cfg.spectral_role_evidence)return {};
    const auto prior=e.spectral_role_apex;
    if(onset.pending_t_obs==f.t_obs)e.spectral_role_apex={f.t_obs,spectral_role_at_apex(e)};
    else if(onset.pending_t_obs!=prior.observed)e.spectral_role_apex={};
    return prior;
}
bool process_onset_observations(Engine& e,const Frame& f) noexcept {
    // Rejected measurements may already have written detector scratch.
    e.onset_observer_dirty=true;
    if(e.cfg.onset_feature_count)return e.onsets.process(f.onset_features,f.t_obs,f.t_ready);
    const auto* bytes=std::get_if<0>(&f.features);
    const auto features=std::span(e.current_features).first(feature_count(f));
    return bytes?e.onsets.process(*bytes,f.t_obs,f.t_ready):e.onsets.process(features,f.t_obs,f.t_ready);
}
void observed_events(Engine& e,const Frame& f) noexcept {
    if(!process_onset_observations(e,f)){lose_contextual_accent(e);return;}
    const auto values=e.onsets.output();
    const auto role_apex=capture_spectral_role(e,f,values.front());
    if(e.temporal)finish_temporal_observer(e,e.temporal->complete(StreamingStage::ObserverEvents),false);
    publish_observed_onsets(e,values);
    if(!e.onset_fusion.process(values,f.t_obs,f.t_ready)){lose_contextual_accent(e);return;}
    publish_fused_observations(e,f,role_apex);
    if(e.cfg.postdurational_accents)assess_fused_accent(e,f,values.front());
}
}
void Engine::observe(const Frame& f,std::span<const AccentSourceReceipt> sources) noexcept {
    feature_flux(*this,f);
    if(cfg.postdurational_accents)contextual_accent.output={};
    if(f.saturated){lose_contextual_accent(*this);return;}
    if(f.accents){
        lose_contextual_accent(*this);
        if(onset_observer_dirty)clear_onset_observer(*this);
        explicit_events(*this,f,sources);
        if(temporal)finish_temporal_observer(*this,temporal->complete(StreamingStage::ObserverEvents),true);
    }
    else observed_events(*this,f);
    expire(f.t_obs);
}
}
