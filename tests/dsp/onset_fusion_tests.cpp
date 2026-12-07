#include <dsp_kernels/onset_fusion.h>
#include <array>
#include <cassert>
#include <cstdlib>
#include <limits>
#include <new>
#include <optional>

namespace {bool count_allocations=false;unsigned allocations=0;}
void* operator new(std::size_t size){if(count_allocations)++allocations;if(auto* p=std::malloc(size?size:1))return p;throw std::bad_alloc{};}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
namespace {
using namespace dsp_kernels;
OnsetObservation peak(double observed,std::optional<double> ready,float strength=.8f,
                      std::optional<double> support=std::nullopt) {
    OnsetObservation value;value.peak=OnsetPeak{observed,ready,strength,.2f,support};return value;
}
void waits_for_pending_peak_and_keeps_readiness() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(2));
    std::array<OnsetObservation,2> values{peak(.1,.12,.5),{}};values[1].pending_t_obs=.115;
    assert(fusion.process(values,.12,.125) && fusion.output().empty());
    values={OnsetObservation{},peak(.115,.128,.9)};
    assert(fusion.process(values,.128,.13) && fusion.output().empty());
    values={};assert(fusion.process(values,.14,.145));
    assert(fusion.output().size()==1);const auto& event=fusion.output()[0];
    assert(event.channels==3 && event.peak.t_obs==.1 && event.peak.t_ready==.145 && event.peak.strength==.9f);
    assert(fusion.process(values,.2,.2) && fusion.output().empty());
}
void late_confirmation_remains_chronological() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(2));
    std::array<OnsetObservation,2> values{OnsetObservation{},peak(.14,.16)};values[0].pending_t_obs=.1;
    assert(fusion.process(values,.16,.16) && fusion.output().empty());
    values[1]=peak(.24,.26);assert(fusion.process(values,.26,.26) && fusion.output().empty());
    values={peak(.1,.3),OnsetObservation{}};assert(fusion.process(values,.3,.31));
    const auto result=fusion.output();assert(result.size()==3);
    assert(result[0].peak.t_obs==.1 && result[1].peak.t_obs==.14 && result[2].peak.t_obs==.24);
    assert(result[0].peak.t_ready==.31 && result[1].peak.t_ready==.31 && result[2].peak.t_ready==.31);
}
void same_channel_repetition_is_not_a_duplicate() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(2));
    std::array<OnsetObservation,2> values{peak(.1,.11),{}};values[1].pending_t_obs=.09;
    assert(fusion.process(values,.11,.11));
    values[0]=peak(.12,.13);assert(fusion.process(values,.13,.13));
    values={OnsetObservation{},peak(.09,.2)};assert(fusion.process(values,.2,.2));
    assert(fusion.output().size()==2);
    assert(fusion.output()[0].channels==3 && fusion.output()[0].peak.t_obs==.09);
    assert(fusion.output()[1].channels==1 && fusion.output()[1].peak.t_obs==.12);
}
void one_channel_is_immediate_and_invalid_input_is_atomic() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(1));
    std::array values{peak(.1,.12)};assert(fusion.process(values,.12,.125));
    assert(fusion.output().size()==1 && fusion.output()[0].peak.t_ready==.125);
    assert(!fusion.prepare(9) && fusion.output().size()==1);
    values[0]=peak(.11,.14);assert(!fusion.process(values,.14,.14));
    assert(fusion.output().size()==1 && fusion.output()[0].peak.t_obs==.1);
    values[0]=peak(.2,.22);values[0].peak->strength=std::numeric_limits<double>::quiet_NaN();
    assert(!fusion.process(values,.22,.22) && fusion.output().size()==1);
    values[0]=peak(.2,.22);assert(fusion.process(values,.22,.23) && fusion.output().size()==1);
    fusion.reset();assert(fusion.output().empty());
}
void bounded_overflow_is_explicit_and_allocation_free() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(2));
    std::array<OnsetObservation,2> values{};values[0].pending_t_obs=0;
    allocations=0;count_allocations=true;
    for(unsigned i=0;i<=max_pending_onsets;++i){
        const double observed=(i+1)*.1;values[1]=peak(observed-.05,observed);
        assert(fusion.process(values,observed,observed));
        assert(fusion.output().empty());
    }
    count_allocations=false;assert(allocations==0);
    assert(fusion.dropped()==max_pending_onsets+1);
    fusion.reset();assert(!fusion.dropped());
}
void same_event(const ConsolidatedOnset& actual,const ConsolidatedOnset& expected) {
    assert(actual.channels==expected.channels && actual.peak.t_obs==expected.peak.t_obs);
    assert(actual.peak.t_ready==expected.peak.t_ready && actual.peak.t_support==expected.peak.t_support);
    assert(actual.peak.strength==expected.peak.strength && actual.peak.positive_mass==expected.peak.positive_mass);
}
void missing_fusion_readiness_does_not_reuse_member_ready() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(1));
    std::array values{peak(.1,.12,.8f,.12)};
    assert(fusion.process(values,.12,std::nullopt) && fusion.output().size()==1);
    const auto event=fusion.output()[0];
    assert(event.peak.t_obs==.1 && !event.peak.t_ready && event.peak.t_support==.12);
    fusion.reset();values={peak(0,0.,.8f,0.)};
    assert(fusion.process(values,0,0.) && fusion.output().empty());
    values={};assert(fusion.process(values,.02,std::nullopt) && fusion.output().size()==1);
    assert(fusion.output()[0].peak.t_obs==0 && !fusion.output()[0].peak.t_ready);
    assert(fusion.output()[0].peak.t_support==.02);
}
void merged_support_includes_current_confirmation() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(2));
    std::array values{peak(.1,.12,.5f,.12),peak(.115,.12,.9f,.12)};
    assert(fusion.process(values,.12,.125) && fusion.output().empty());
    values={};assert(fusion.process(values,.14,.145) && fusion.output().size()==1);
    const auto event=fusion.output()[0];
    assert(event.channels==3 && event.peak.t_obs==.1 && event.peak.strength==.9f);
    assert(event.peak.t_support==.14 && event.peak.t_ready==.145);
}
void missing_member_support_is_not_healed_by_confirmation() {
    for(unsigned missing=0;missing<2;++missing) {
        PreparedOnsetFusion fusion;assert(fusion.prepare(2));
        std::array values{peak(.1,.12,.9f,.12),peak(.115,.12,.5f,.12)};
        values[missing].peak->t_support.reset();
        assert(fusion.process(values,.12,.125) && fusion.output().empty());
        values={};assert(fusion.process(values,.14,.145) && fusion.output().size()==1);
        const auto event=fusion.output()[0];
        assert(event.channels==3 && event.peak.t_obs==.1 && event.peak.t_ready==.145);
        assert(!event.peak.t_support);
    }
}
void invalid_known_times_preserve_public_event() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(1));
    std::array values{peak(.1,.12,.8f,.12)};
    assert(fusion.process(values,.12,.125));const auto before=fusion.output()[0];
    values={peak(.2,.22,.8f,.2)};
    for(const auto ready:{0.,.21,std::numeric_limits<double>::infinity(),
                         -std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        assert(!fusion.process(values,.22,ready) && fusion.output().size()==1);
        same_event(fusion.output()[0],before);
    }
    for(const auto ready:{.19,.24,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        values[0].peak->t_ready=ready;
        assert(!fusion.process(values,.22,.23) && fusion.output().size()==1);
        same_event(fusion.output()[0],before);
    }
    values={peak(.2,.22,.8f,.2)};
    for(const auto support:{.19,.24,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        values[0].peak->t_support=support;
        assert(!fusion.process(values,.22,.23) && fusion.output().size()==1);
        same_event(fusion.output()[0],before);
    }
    values={peak(.2,std::nullopt,.8f,std::nullopt)};
    assert(fusion.process(values,.22,std::nullopt) && fusion.output().size()==1);
    assert(fusion.output()[0].peak.t_obs==.2 && !fusion.output()[0].peak.t_ready && !fusion.output()[0].peak.t_support);
}
void optional_time_hot_path_is_allocation_free() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(1));
    std::array<OnsetObservation,1> values{};
    allocations=0;count_allocations=true;
    for(unsigned i=1;i<=4000;++i) {
        const auto observed=double(i)*.1;
        values[0]=peak(observed-.05,std::nullopt,.8f,observed);
        assert(fusion.process(values,observed,std::nullopt) && fusion.output().size()==1);
        assert(!fusion.output()[0].peak.t_ready && fusion.output()[0].peak.t_support==observed);
    }
    count_allocations=false;assert(allocations==0);
}
void member_ready_before_known_support_is_atomic() {
    PreparedOnsetFusion fusion;assert(fusion.prepare(1));
    std::array values{peak(.1,.12,.8f,.12)};
    assert(fusion.process(values,.12,.125));const auto before=fusion.output()[0];
    values={peak(.2,.205,.8f,.21)};
    assert(!fusion.process(values,.22,.23) && fusion.output().size()==1);
    same_event(fusion.output()[0],before);
    values={peak(.2,.215,.8f,.21)};
    assert(fusion.process(values,.22,.23) && fusion.output().size()==1);
    assert(fusion.output()[0].peak.t_obs==.2 && fusion.output()[0].peak.t_support==.22);
    assert(fusion.output()[0].peak.t_ready==.23);
}
}
int main() {
    waits_for_pending_peak_and_keeps_readiness();late_confirmation_remains_chronological();
    same_channel_repetition_is_not_a_duplicate();one_channel_is_immediate_and_invalid_input_is_atomic();
    bounded_overflow_is_explicit_and_allocation_free();
    missing_fusion_readiness_does_not_reuse_member_ready();merged_support_includes_current_confirmation();
    missing_member_support_is_not_healed_by_confirmation();invalid_known_times_preserve_public_event();
    optional_time_hot_path_is_allocation_free();
    member_ready_before_known_support_is_atomic();
}
