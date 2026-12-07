#include "state.h"

namespace dsp_kernels::rhythm::detail {
namespace {
template<class T> bool rank_order(const T& a,const T& b) noexcept {return std::tuple{-a.score,a.bpm}<std::tuple{-b.score,b.bpm};}
Family family(const Candidate& c,PeriodProposal period) noexcept {return {period,c.bpm,c.score,c.accent.score,c.accent.available};}
bool family_preference(const Family& a,const Family& b) noexcept {
    return std::tuple{a.accented,a.accent_score,a.score,-a.bpm}>std::tuple{b.accented,b.accent_score,b.score,-b.bpm};
}
void latest(std::optional<double>& value,double time) noexcept {value=std::max(value.value_or(time),time);}
bool better_phase(Phase phase,std::uint32_t group,const Candidate& candidate) noexcept {
    return std::tuple{phase.fit,phase.value,group}>=std::tuple{candidate.phase_support,candidate.phase,candidate.phase_group.value_or(0)};
}
void add_shadows(Engine& e) noexcept {
    const auto count=e.periods.count;
    for(std::size_t i=0;i<count;++i){const double period=e.periods.values[i].canonical();e.propose(period/2);e.propose(period*2);}
}
void support_group(Candidate& c,const Group& g,std::size_t slot) noexcept {
    const float io=ioi_support(g.times,c.period_s);
    c.ioi=std::max(c.ioi,io);c.group_support[slot]=g.id==0?std::max(io,c.acf):io;
    const auto phase=phase_fit(g.times,c.period_s);
    if(better_phase(phase,g.id,c)){c.phase=phase.value;c.phase_support=phase.fit;c.phase_group=g.id;c.phase_t_obs=g.times.back();}
    if(c.group_support[slot]>0)latest(c.t_obs,g.times.back());
}
void fallback_phase(const Engine& e,Candidate& c) noexcept {
    if(e.temporal && e.times.count)e.temporal->use_group(8,ring_lineage(e.times));
    const auto phase=phase_fit(e.times,c.period_s);c.phase=phase.value;c.phase_support=phase.fit;
    if(e.times.count)c.phase_t_obs=e.times.back();
}
float event_support(const Engine& e,Candidate& c) noexcept {
    unsigned active=0;float support=0;
    for(std::size_t i=0;i<e.groups.count;++i){
        const auto& g=e.groups.values[i];
        if(g.times.count<3)continue;
        support_group(c,g,i);support+=c.group_support[i];++active;
    }
    if(active)return support/float(active);
    fallback_phase(e,c);
    return 0;
}
float temporal_penalty(const Engine& e,const Candidate& c,double now) noexcept {
    if(!e.last_determined || now-e.last_determined->second>e.cfg.max_age_s)return 0;
    if(e.temporal)e.temporal->use(e.temporal->endpoint(unsigned(TemporalEndpoint::PreviousSupportedTempo)));
    const float relative=float(std::abs(60/c.period_s-e.last_determined->first))/std::max(1.f,e.last_determined->first);
    return std::min(.1f,.1f*relative);
}
void group_proposals(Engine& e,const Group& g) noexcept {
    if(g.times.count<3)return;
    for(std::size_t i=1;i<g.times.count;++i){
        const double delta=g.times[i]-g.times[i-1];
        if(delta>0){e.propose(delta*.5);e.propose(delta);e.propose(delta*2);}
    }
}
bool keep_period(PeriodProposal retained,PeriodProposal proposed,double canonical) noexcept {
    if(retained.acf_based()!=proposed.acf_based())return !proposed.acf_based();
    return std::abs(proposed.seconds()-canonical)<std::abs(retained.seconds()-canonical);
}
void unique_periods(Engine& e,bool descending) noexcept {
    auto values=e.periods.span();
    std::sort(values.begin(),values.end(),[descending](PeriodProposal a,PeriodProposal b){
        return descending?a.seconds()>b.seconds():a.seconds()<b.seconds();
    });
    std::size_t count=0;double previous=0;
    for(const auto period:values){
        const auto canonical=period.canonical();
        if(!count || canonical!=previous){values[count++]=period;previous=canonical;}
        // A coincident ACF shadow cannot relabel independent IOI evidence.
        else if(keep_period(values[count-1],period,canonical))values[count-1]=period;
    }
    e.periods.count=count;
}
struct FamilyCluster {
    Family best;
    float first=0,previous=0;
    void append(Engine& e,const Candidate& value,PeriodProposal period) noexcept {
        const auto proposed=family(value,period);
        const bool joined=first>0 && value.bpm-previous<=.015f*value.bpm && value.bpm-first<=.03f*value.bpm;
        if(!joined){
            if(first>0)e.families.push(best);
            first=value.bpm;
        }
        if(!joined || family_preference(proposed,best))best=proposed;
        previous=value.bpm;
    }
};

void collect_group_proposals(Engine& e) noexcept {
    for(std::size_t i=0;i<e.groups.count;++i){
        const auto& g=e.groups.values[i];group_proposals(e,g);
        if(e.temporal && g.times.count>=3)e.temporal->use_group(unsigned(i),ring_lineage(g.times));
    }
}
bool proposal_in_range(const Config& cfg,double period) noexcept {
    return period>=60.0/static_cast<double>(cfg.max_bpm) && period<=60.0/static_cast<double>(cfg.min_bpm);
}
void append_proposal(Engine& e,PeriodProposal period) noexcept {
    if(proposal_in_range(e.cfg,period.seconds()))e.periods.push(period);
}
void propose_acf_lag(Engine& e,std::size_t lag) noexcept {
    const double period=static_cast<double>(lag)/e.cfg.feature_rate_fps;
    if(!proposal_in_range(e.cfg,period))return;
    // Scale the integer-lag period before quantizing each hypothesis.
    // A rounded parent would shift its shadow across a half-hop boundary.
    append_proposal(e,PeriodProposal::from_acf(period));
    append_proposal(e,PeriodProposal::from_acf(period/2));
    append_proposal(e,PeriodProposal::from_acf(period*2));
}
void collect_acf_proposals(Engine& e,bool use_acf) noexcept {
    if(e.temporal && use_acf)e.temporal->use(e.temporal->acf());
    if(use_acf)for(const auto& value:e.acf.span())if(value.score>0)propose_acf_lag(e,value.lag);
}
void round_candidate(Candidate& value) noexcept {
    value.ioi=rounded(value.ioi,6);value.acf=rounded(value.acf,6);
    if(value.phase)value.phase=rounded(*value.phase,8);
    value.phase_support=rounded(value.phase_support,6);value.phase_penalty=rounded(value.phase_penalty,6);
    for(auto& score:value.group_support)score=rounded(score,6);
}
}
void Engine::propose(double period) noexcept {
    if(proposal_in_range(cfg,period))periods.push({period});
}
void Engine::proposals(bool use_acf) noexcept {
    periods.clear();collect_group_proposals(*this);
    unique_periods(*this,false);add_shadows(*this);
    collect_acf_proposals(*this,use_acf);unique_periods(*this,true);
}
void Engine::candidate_support(Candidate& c,double now,bool use_acf) noexcept {
    if(use_acf){
        const double bpm=60/c.period_s;
        c.acf=acf_support(acf.span(),c.acf,[bpm](const Acf& lag){return lag.bpm-bpm;});
    }
    const float support=event_support(*this,c);
    if(c.acf>0 && last_heavy_obs)latest(c.t_obs,*last_heavy_obs);
    const float temporal=temporal_penalty(*this,c,now);
    c.phase_penalty=c.phase?.1f*(1.f-c.phase_support):0;
    c.score=rounded(std::max(0.f,support-temporal-c.phase_penalty),6);
}
Candidate Engine::candidate(double period,double now,bool use_acf) noexcept {
    if(temporal)temporal->begin_candidate();
    Candidate value;value.period_s=period;value.bpm=rounded(float(60/period),4);
    candidate_support(value,now,use_acf);
    value.accent=hierarchy(period,now);candidate_phases(value);
    round_candidate(value);
    if(temporal)temporal->finish_candidate();
    return value;
}
void Engine::cluster(double now,bool use_acf) noexcept {
    families.clear();FamilyCluster cluster;
    for(const auto period:periods.span())cluster.append(*this,candidate(period.canonical(),now,use_acf),period);
    if(cluster.first>0)families.push(cluster.best);
    auto values=families.span();std::sort(values.begin(),values.end(),rank_order<Family>);
}
void Engine::keep_candidate(const Family& family,double now,bool use_acf) noexcept {
    const auto period=family.period.canonical();
    const auto value=candidate(period,now,use_acf);
    const auto index=std::uint16_t(&family-families.values.data());
    for(std::size_t i=0;i<out.candidate_count;++i)if(candidate_families[i]==index)return;
    if(out.candidate_count>=out.candidates.size())return;
    candidate_families[out.candidate_count]=index;
    out.candidates[out.candidate_count++]=value;
}
namespace {
void keep_salient(Engine& e,double now,bool use_acf) noexcept {
    std::array<const Family*,2> best{};
    for(const auto& value:e.families.span()){
        if(!value.accented)continue;
        if(!best[0] || value.accent_score>best[0]->accent_score){best[1]=best[0];best[0]=&value;}
        else if(!best[1] || value.accent_score>best[1]->accent_score)best[1]=&value;
    }
    for(const auto* value:best)if(value)e.keep_candidate(*value,now,use_acf);
}
void keep_octave(Engine& e,float aim,double now,bool use_acf) noexcept {
    if(aim<e.cfg.min_bpm || aim>e.cfg.max_bpm)return;
    const Family* closest=nullptr;
    for(const auto& value:e.families.span()){
        const float distance=std::abs(value.bpm-aim);
        if(distance>.015f*aim)continue;
        if(!closest || std::tuple{distance,-value.score}<std::tuple{std::abs(closest->bpm-aim),-closest->score})closest=&value;
    }
    if(closest)e.keep_candidate(*closest,now,use_acf);
}
void move_candidate_cycle(Engine& e,std::span<std::uint8_t> order,std::uint8_t start) noexcept {
    const auto candidate=e.out.candidates[start];
    const auto family=e.candidate_families[start];
    auto index=start;
    while(order[index]!=start){
        const auto from=order[index];
        e.out.candidates[index]=e.out.candidates[from];
        e.candidate_families[index]=e.candidate_families[from];
        order[index]=index;
        index=from;
    }
    e.out.candidates[index]=candidate;
    e.candidate_families[index]=family;
    order[index]=index;
}
void order_candidates(Engine& e) noexcept {
    std::array<std::uint8_t,42> indices{};
    const auto order=std::span(indices).first(e.out.candidate_count);
    std::iota(order.begin(),order.end(),std::uint8_t{0});
    std::sort(order.begin(),order.end(),[&e](auto a,auto b){return rank_order(e.out.candidates[a],e.out.candidates[b]);});
    for(std::uint8_t i=0;i<order.size();++i)if(order[i]!=i)move_candidate_cycle(e,order,i);
}
}
void Engine::rank(double now,bool use_acf) noexcept {
    proposals(use_acf);cluster(now,use_acf);out.candidate_count=0;
    for(std::size_t i=0;i<std::min(std::size_t{12},families.count);++i)keep_candidate(families.values[i],now,use_acf);
    keep_salient(*this,now,use_acf);const auto count=out.candidate_count;
    for(std::size_t i=0;i<count;++i){const float bpm=out.candidates[i].bpm;keep_octave(*this,bpm*.5f,now,use_acf);keep_octave(*this,bpm*2,now,use_acf);}
    order_candidates(*this);
}
}
