#pragma once
#include <dsp_kernels/rhythm.h>
#include <dsp_kernels/energy_phase.h>
#include <dsp_kernels/onset_fusion.h>
#include <dsp_kernels/correlation.h>
#include <dsp_kernels/sequence_statistics.h>
#include <dsp_kernels/onset_strength.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include "temporal_state.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <tuple>

namespace dsp_kernels::rhythm::detail {
inline bool accent_from_source(const Accent& event,const AccentSourceBinding& source) noexcept {
    return event.provenance==source.provenance && event.group==source.group;
}
template<class T,std::size_t N> struct Ring {
    std::array<T,N> values{};
    std::size_t start=0, count=0;
    std::span<Lineage> temporal;
    const T& operator[](std::size_t i) const noexcept {return values[(start+i)%N];}
    T& operator[](std::size_t i) noexcept {return values[(start+i)%N];}
    void clear() noexcept {start=0;count=0;}
    void pop() noexcept {if(count){start=(start+1)%N;--count;}}
    const Lineage& lineage(std::size_t i) const noexcept {
        static const Lineage unknown;
        return temporal.size()==N?temporal[(start+i)%N]:unknown;
    }
    void push(const T& value,Lineage lineage={}) noexcept {
        if(count==N)pop();
        const auto index=(start+count)%N;values[index]=value;
        if(temporal.size()==N)temporal[index]=lineage;
        ++count;
    }
    const T& back() const noexcept {return (*this)[count-1];}
};
template<class T,std::size_t N> struct List {
    std::array<T,N> values{};
    std::size_t count=0;
    void clear() noexcept {count=0;}
    void push(const T& value) noexcept {if(count<N)values[count++]=value;}
    auto span() noexcept {return std::span<T>{values.data(),count};}
    auto span() const noexcept {return std::span<const T>{values.data(),count};}
};
struct Group {
    std::uint32_t id=0;
    Ring<double,96> times;
    Ring<double,24> strong;
    std::optional<double> stable_period;
};
template<class T,std::size_t N> Lineage ring_lineage(const Ring<T,N>& values,std::size_t first=0) noexcept {
    if(first>=values.count)return {};
    auto result=values.lineage(first);
    for(std::size_t i=first+1;i<values.count;++i)result=join_lineage(result,values.lineage(i));
    return result;
}
using Acf=LagEvidence;
// Ascending cached lags produce non-increasing BPM, including rounded ties.
template<class Difference>
float acf_support(std::span<const Acf> cache,float support,const Difference& difference) noexcept {
    const auto first=std::partition_point(cache.begin(),cache.end(),[&](const Acf& lag){return difference(lag)>=1.05;});
    for(auto lag=first;lag!=cache.end() && difference(*lag)>-1.05;++lag) support=std::max(support,lag->score);
    return support;
}
double rounded(double value,unsigned digits) noexcept;
float rounded(float value,unsigned digits) noexcept;
struct PeriodProposal {
    // Periods are positive. The sign preserves the source without another slot.
    double signed_seconds=0;
    static PeriodProposal from_acf(double seconds) noexcept {return {-seconds};}
    bool acf_based() const noexcept {return signed_seconds<0;}
    double seconds() const noexcept {return std::abs(signed_seconds);}
    double canonical() const noexcept {return rounded(seconds(),6);}
};
struct Family {PeriodProposal period;float bpm=0,score=0,accent_score=0;bool accented=false;};
static_assert(sizeof(PeriodProposal)==sizeof(double) && sizeof(Family)==24);
struct Phase {std::optional<double> value;float fit=0;};
double modulo(double value,double period) noexcept;
bool strong(Kind kind) noexcept;
bool octave(float a,float b) noexcept;
bool equivalent(double a,double b,unsigned fps) noexcept;
bool equivalent(PeriodProposal a,PeriodProposal b,unsigned fps) noexcept;
Phase phase_fit(std::span<const double> times,double period) noexcept;
Phase phase_fit(const Ring<double,96>& times,double period) noexcept;
Phase hierarchy_phase_fit(std::span<const double> times,double period) noexcept;
float ioi_support(const Ring<double,96>& times,double period) noexcept;
Estimate estimate(Status status,std::optional<float> score,std::optional<double> observed,
                  const Frame& frame,Reason reason=Reason::None) noexcept;
bool valid_config(const Config& config,TempoRefinementMode mode) noexcept;
bool valid_frame(const Frame& frame) noexcept;
std::size_t feature_count(const Frame& frame) noexcept;
float feature_value(const Frame& frame,std::size_t index) noexcept;
void clear_output(Output& output) noexcept;
struct AdaptiveRefinementState {
    unsigned stable_frames=0;
    std::uint8_t period=1;
    bool recovering=true;
};
struct ContextualAccentAnchor {
    std::uint64_t sample=0;
    double observed=0;
};
struct ContextualAccentEvidence {
    ContextualAccentAnchor anchor;
    std::uint64_t sequence=0;
    double support=0;
    Lineage lineage;
};
struct ContextualAccentState {
    ContextualAccent output;
    std::optional<ContextualAccentAnchor> pending;
    Ring<ContextualAccentEvidence,4> history;
    std::uint64_t required_attack_ready_ns=0;
    void update_pending(const Frame&,const OnsetObservation&) noexcept;
    void accept(const Event&,const ContextualAccentAnchor&,const Lineage&,double horizon) noexcept;
    void assess(const ContextualAccentEvidence&,double horizon) noexcept;
};
struct SpectralRoleApex {
    std::optional<double> observed;
    Kind role=Kind::Unknown;
};
struct HeldEnergyPhase {
    Candidate candidate;
    PersistentTemporalProof proof;
    std::uint64_t raw_begin=0,raw_end=0,positive_raw_end=0;
};
struct EnergyPhaseTracking {
    EnergyPhaseStatistics statistics;
    std::optional<HeldEnergyPhase> held,pending;
    std::uint64_t last_eligible_raw_end=0,last_positive_raw_end=0;
    std::uint64_t context_generation=0,mapping_ref=0;
    std::uint64_t sample_accepted_source_end=0;
    bool reused=false;
    void reset() noexcept {
        held.reset();pending.reset();
        last_eligible_raw_end=last_positive_raw_end=sample_accepted_source_end=0;reused=false;
    }
    void begin_scope(const DependencyTiming& dependency) noexcept {
        if(context_generation==dependency.context_generation && mapping_ref==dependency.mapping_ref)return;
        reset();context_generation=dependency.context_generation;mapping_ref=dependency.mapping_ref;
    }
    void begin_sample_segment(std::uint64_t continuity_id) noexcept {
        if(context_generation==continuity_id)return;
        reset();context_generation=continuity_id;
    }
};
struct AlternateGridSamples {
    std::uint64_t anchor,period;
};
struct Engine {
    TemporalState* temporal=nullptr;
    Config cfg;
    PreparedOnsets onsets;
    PreparedOnsetFusion onset_fusion;
    TempoRefinementMode mode=TempoRefinementMode::RefineWhenNeeded;
    Output out;
    ClippingStatistics clipping;
    bool initialized=false,onset_observer_dirty=false;
    std::uint64_t epoch=0,profile=0,seq=0,sample_index=0,event_sequence=0;
    double sample_rate=0,t_obs=0;
    std::array<float,96> features{},current_features{};
    std::size_t feature_format=0;
    unsigned width=0,history_count=0,overflow=0,recovery=0;
    // Next accepted raw update uses this phase; resets/copies with this state.
    unsigned refinement_phase=0;
    AdaptiveRefinementState adaptive_refinement;
    EnergyPhaseTracking energy;
    std::optional<AlternateGridSamples> alternate_grid_samples;
    ContextualAccentState contextual_accent;
    SpectralRoleApex spectral_role_apex;
    Ring<float,511> flux;
    Ring<double,96> times;
    Ring<Accent,256> typed,seen;
    List<Group,8> groups;
    List<Acf,512> acf;
    std::optional<double> last_onset,last_heavy_obs,stable_period,tracking_start;
    std::optional<double> primary_conflict,subdivision_conflict;
    std::optional<std::uint64_t> last_heavy_seq;
    std::optional<std::uint32_t> anchor;
    std::optional<std::pair<float,double>> last_determined;
    std::optional<double> spectral_last,spectral_stable;
    Ring<double,23> spectral_initial,spectral_pending;
    Change change,spectral_change;
    // At most 8*95*3 IOI proposals, 512 ACF proposals and their two shadows.
    List<PeriodProposal,8376> periods;
    // With max/min BPM <= 10, the bounded 1.5% family clustering needs < 312.
    List<Family,512> families;
    std::array<std::uint16_t,42> candidate_families{};
    List<double,256> salient,weak;
    std::array<float,96> contributions{};
    std::array<float,512> centered{},lag_scores{};
    std::size_t centered_count=0,lag_count=0,first_lag=0;
    // Tick indices are time coordinates, separate from analytical ACF scratch.
    std::array<double,256> occupied_ticks{};

    void reset(bool preserve_sequence=false) noexcept;
    Reset accept_source(const Frame& frame) noexcept;
    void observe(const Frame& frame,std::span<const AccentSourceReceipt> sources={}) noexcept;
    void ingest(const Frame& frame,Accent item,const Lineage* supplied=nullptr,Kind spectral_role=Kind::Unknown) noexcept;
    void expire(double now) noexcept;
    Group* group(std::uint32_t id,bool create=false) noexcept;
    void strong_change(const Event& event) noexcept;
    void confirm_change(Group& group,double period,double start,double now,float spread) noexcept;
    void spectral_rate(const Event& event) noexcept;
    void subdivision(const Event& event) noexcept;
    void track_changes() noexcept;
    bool recent_intervals(const Ring<double,24>& values,double& period,float& spread) const noexcept;
    void trim_episode(double start) noexcept;
    unsigned possible_ops() const noexcept;
    bool plan_refinement(const Frame& frame,bool ambiguous) noexcept;
    void refine(const Frame& frame) noexcept;
    bool calculate_acf(unsigned length) noexcept;
    void propose(double period) noexcept;
    void proposals(bool use_acf) noexcept;
    Hierarchy hierarchy(double period,double now) noexcept;
    void hierarchy_times(double now,std::uint8_t& strong_groups,std::uint8_t& weak_groups) noexcept;
    Candidate candidate(double period,double now,bool use_acf) noexcept;
    void candidate_phases(Candidate& value) noexcept;
    void candidate_support(Candidate& value,double now,bool use_acf) noexcept;
    void cluster(double now,bool use_acf) noexcept;
    void rank(double now,bool use_acf) noexcept;
    void keep_candidate(const Family& family,double now,bool use_acf) noexcept;
    bool equivalent_candidates(std::size_t a,std::size_t b) const noexcept;
    Octave octave_decision() const noexcept;
    std::optional<std::size_t> relock(double now) const noexcept;
    void decide(const Frame& frame,bool use_acf,const EnergyPhaseInput*,const AlternateGridInput*,
        const SampleRelativeEnergyPhaseInput* = nullptr) noexcept;
    void publish_tempo(const Frame& frame,bool use_acf,const Candidate* energy) noexcept;
    void publish_grid(const Frame& frame,const Candidate* energy) noexcept;
    void publish_sample_grid(std::uint64_t accepted_source_end) noexcept;
    void publish_dynamics(const Frame& frame) noexcept;
    void publish_observations(const Frame& frame) noexcept;
    void process(const Frame& frame,std::span<const AccentSourceReceipt> sources={},const EnergyPhaseInput* energy=nullptr,
        const AlternateGridInput* alternate=nullptr,const SampleRelativeEnergyPhaseInput* sample_energy=nullptr) noexcept;
};
}
