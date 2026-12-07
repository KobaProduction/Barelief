#include <dsp_kernels/onsets.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <optional>

namespace {bool count_allocations=false;unsigned allocation_count=0;}
void* operator new(std::size_t size) {
    if(count_allocations)++allocation_count;
    if(void* value=std::malloc(size?size:1))return value;
    throw std::bad_alloc{};
}
void operator delete(void* value) noexcept {std::free(value);}
void operator delete(void* value,std::size_t) noexcept {std::free(value);}
namespace {
using namespace dsp_kernels;
struct Fixture {
    PreparedOnsets detector;
    std::array<float,8> values{};
    explicit Fixture(bool split=false) {
        OnsetConfig config;config.feature_count=8;
        if(split){config.channel_count=2;config.channels[0]={0,4};config.channels[1]={4,4};}
        assert(detector.prepare(config));
    }
    void step(unsigned i){assert(detector.process(values,double(i)*.02,double(i)*.02+.001));}
    void step(unsigned i,std::optional<double> ready){assert(detector.process(values,double(i)*.02,ready));}
    const OnsetObservation& channel(unsigned i=0) const {return detector.output()[i];}
};
using NoteRow=std::array<float,48>;
struct TonalFixture {
    PreparedOnsets detector;
    explicit TonalFixture(bool local_peak_seed) {
        OnsetConfig config;config.feature_count=48;config.local_peak_seed=local_peak_seed;
        assert(detector.prepare(config));
    }
    const OnsetObservation& step(const NoteRow& row,double time) {
        assert(detector.process(row,time,time+.001));
        return detector.output().front();
    }
};
NoteRow a4_lobe(std::array<float,7> lobe,float c5=0) {
    NoteRow row{};
    std::copy(lobe.begin(),lobe.end(),row.begin()+18); // MIDI 66–72 in a vector starting at MIDI 48.
    row[24]+=c5;
    return row;
}
void tonal_attack_crosses_mass_floor_while_contrast_falls() {
    TonalFixture fixture(true);
    constexpr double attack=.47238888888888891,support=.48905555555555558;
    for(double time:{.40572222222222221,.42238888888888887,.43905555555555559})fixture.step({},time);
    const auto& below=fixture.step(a4_lobe({0,0,.001f,.00234799134f,.001f,0,0}),.45572222222222225);
    assert(below.contrast==1 && !below.pending_t_obs);
    const auto& attack_frame=fixture.step(a4_lobe({0,0,.006f,.038477879f,.006f,0,0}),attack);
    assert(attack_frame.threshold==.08f);
    assert(attack_frame.contrast<1 && attack_frame.pending_t_obs==attack && !attack_frame.peak);
    const auto& confirmed=fixture.step(a4_lobe({0,0,.008f,.136303008f,.008f,0,0}),support);
    assert(confirmed.peak && confirmed.peak->t_obs==attack && confirmed.peak->t_support==support);
    assert(confirmed.peak->t_ready==support+.001);
}
void tonal_seed_distinguishes_overlap_from_release() {
    TonalFixture full_band(false),sustained(true),overlap(true);
    // Central bins from the captured A4 release windows W104400, W105000, W105600.
    constexpr std::array<float,7> held{.00315336f,.00469898f,.00736465f,.478051692f,.00737645f,.00445649f,.00234552f};
    constexpr std::array<float,7> release{.01071295f,.01645542f,.03643593f,.428355753f,.03660747f,.01468497f,.00850456f};
    constexpr std::array<float,7> later{.01693957f,.02701021f,.06122125f,.317965806f,.05177008f,.02317518f,.01363746f};
    constexpr double note=1.9890555555555556,confirmed=2.0057222222222222;
    constexpr double release_start=2.9723888888888887,release_confirm=2.9890555555555558;
    for(auto* fixture:{&full_band,&sustained,&overlap})fixture->step(a4_lobe(held),1.9723888888888889);
    assert(!sustained.step(a4_lobe(held),note).pending_t_obs);
    assert(overlap.step(a4_lobe(held,.068f),note).pending_t_obs==note);
    assert(!sustained.step(a4_lobe(held),confirmed).peak);
    const auto& c5=overlap.step(a4_lobe(held,.075f),confirmed).peak;
    assert(c5 && c5->t_obs==note && c5->t_support==confirmed && c5->t_ready==confirmed+.001);
    assert(std::abs(c5->positive_mass-.068f)<1e-6f);
    full_band.step(a4_lobe(held),2.9557222222222221);
    sustained.step(a4_lobe(held),2.9557222222222221);
    overlap.step(a4_lobe(held,.075f),2.9557222222222221);
    const auto& baseline=full_band.step(a4_lobe(release),release_start);
    const auto& tonal=sustained.step(a4_lobe(release),release_start);
    assert(baseline.pending_t_obs==release_start && !tonal.pending_t_obs);
    assert(baseline.contrast==tonal.contrast && baseline.flux==tonal.flux && baseline.threshold==tonal.threshold);
    assert(!overlap.step(a4_lobe(release,.040f),release_start).pending_t_obs);
    const auto& false_peak=full_band.step(a4_lobe(later),release_confirm).peak;
    assert(false_peak && false_peak->t_obs==release_start && false_peak->t_support==release_confirm);
    assert(!sustained.step(a4_lobe(later),release_confirm).peak);
    assert(!overlap.step(a4_lobe(later,.020f),release_confirm).peak);
}
void causal_peak_and_plateau() {
    Fixture f;f.step(0);
    for(unsigned i=1;i<=3;++i){
        f.values.fill(0);f.values[i-1]=1;f.step(i);assert(!f.channel().peak);
    }
    f.step(4);assert(f.channel().peak);
    const auto peak=*f.channel().peak;
    assert(peak.t_obs==.02 && peak.t_ready==.081 && peak.strength==1);
    assert(peak.t_support==.08);
    for(unsigned i=5;i<20;++i){f.step(i);assert(!f.channel().peak);}
}
void separate_refractory_and_simultaneous_peaks() {
    Fixture f(true);f.step(0);f.values[0]=1;f.step(1);f.values.fill(0);f.step(2);
    assert(f.channel().peak && !f.channel(1).peak);
    f.values[0]=1;f.values[4]=1;f.step(3);f.values.fill(0);f.step(4);
    assert(!f.channel().peak && f.channel(1).peak && f.channel(1).peak->t_obs==.06);
    f.step(5);f.step(6);f.step(7);f.values[0]=1;f.values[4]=1;f.step(8);f.values.fill(0);f.step(9);
    assert(f.channel().peak && f.channel(1).peak);
    assert(f.channel().peak->t_obs==f.channel(1).peak->t_obs);
}
void learns_background_without_clipping_input() {
    Fixture f;f.values.fill(1);f.step(0);
    for(unsigned i=1;i<140;++i){
        f.values.fill(i%2?1.2f:1.f);f.step(i);
        if(i>96)assert(!f.channel().peak);
    }
    assert(f.channel().threshold>.08);
    f.values.fill(4);f.step(140);
    assert(f.channel().above_unit_values==8 && f.channel().mean_level==4 && !f.channel().peak);
    f.step(141);assert(f.channel().peak && f.channel().peak->strength>.65);
}
void normalized_uint8_matches_float() {
    OnsetConfig config;config.feature_count=8;
    PreparedOnsets bytes,floats;assert(bytes.prepare(config) && floats.prepare(config));
    std::array<std::uint8_t,8> packed{};std::array<float,8> normalized{};
    for(unsigned i=0;i<200;++i){
        for(unsigned k=0;k<8;++k){packed[k]=std::uint8_t((i*17+k*31)%256);normalized[k]=float(packed[k])/255.f;}
        const double time=double(i)/60;
        assert(bytes.process(packed,time,time+.002) && floats.process(normalized,time,time+.002));
        const auto a=bytes.output()[0],b=floats.output()[0];
        assert(a.flux==b.flux && a.contrast==b.contrast && a.threshold==b.threshold);
        assert(a.peak.has_value()==b.peak.has_value());
        if(a.peak) {
            assert(a.peak->t_obs==b.peak->t_obs && a.peak->strength==b.peak->strength);
            assert(a.peak->t_ready==b.peak->t_ready && a.peak->t_support==b.peak->t_support);
        }
    }
}
void invalid_inputs_preserve_pending_peak() {
    Fixture f;f.step(0);f.values[0]=1;f.step(1);
    const auto before=f.channel();
    f.values[0]=-1;assert(!f.detector.process(f.values,.04,.041));
    f.values[0]=std::numeric_limits<float>::quiet_NaN();assert(!f.detector.process(f.values,.04,.041));
    f.values.fill(0);assert(!f.detector.process(f.values,.04,.039));
    assert(!f.detector.process(std::span{f.values}.first(7),.04,.041));
    OnsetConfig bad=f.detector.config();bad.channel_count=1;bad.channels[0]={7,2};
    assert(!f.detector.prepare(bad));
    assert(f.channel().contrast==before.contrast && f.channel().threshold==before.threshold);
    f.step(2);assert(f.channel().peak && f.channel().peak->t_obs==.02);
    assert(!f.detector.process(f.values,.04,.041));assert(f.channel().peak);
}
void priming_reset_and_absolute_floor() {
    Fixture f;f.values.fill(2);f.step(0);
    assert(f.channel().mean_level==2 && f.channel().above_unit_values==8 && !f.channel().contrast);
    f.values.fill(0);f.step(1);assert(!f.channel().peak);
    f.values[0]=1.f/255;f.step(2);f.values.fill(0);f.step(3);assert(!f.channel().peak);
    f.values[0]=1;f.step(4);f.detector.reset();f.values.fill(0);f.step(0);assert(!f.channel().peak);
    PreparedOnsets empty;assert(!empty.process(f.values,0,0));
}
void enters_mass_gate_without_replacing_an_eligible_peak() {
    Fixture crossing,control;
    for(unsigned i=0;i<65;++i){crossing.step(i);control.step(i);}
    crossing.values[0]=1.f/64;control.values[0]=1.f/16;
    crossing.step(65);control.step(65);
    assert(crossing.channel().contrast==1 && !crossing.channel().pending_t_obs);
    assert(control.channel().pending_t_obs==65*.02);
    crossing.values[0]=7.f/128;control.values[0]=1.f/8;
    crossing.step(66);control.step(66);
    assert(crossing.channel().contrast<1 && crossing.channel().pending_t_obs==66*.02 && !crossing.channel().peak);
    assert(control.channel().peak && control.channel().peak->t_obs==65*.02 && control.channel().peak->t_ready==66*.02+.001);
    assert(!control.channel().pending_t_obs);
    crossing.values[0]=1.f/16;control.values[0]=3.f/16;
    crossing.step(67);control.step(67);
    const auto peak=crossing.channel().peak;
    assert(peak && peak->t_obs==66*.02 && peak->t_support==67*.02 && peak->t_ready==67*.02+.001);
    assert(!control.channel().peak && !control.channel().pending_t_obs);
    crossing.values[0]=0;crossing.step(68);
    crossing.values[0]=1.f/64;crossing.step(69);
    crossing.values[0]=7.f/128;crossing.step(70);
    assert(crossing.channel().pending_t_obs==70*.02 && !crossing.channel().peak);
    crossing.values[0]=1.f/16;crossing.step(71);
    assert(!crossing.channel().peak && !crossing.channel().pending_t_obs);
}
void same_observation(const OnsetObservation& actual,const OnsetObservation& expected) {
    assert(actual.flux==expected.flux && actual.contrast==expected.contrast && actual.threshold==expected.threshold);
    assert(actual.mean_level==expected.mean_level && actual.above_unit_values==expected.above_unit_values);
    assert(actual.pending_t_obs==expected.pending_t_obs && actual.peak.has_value()==expected.peak.has_value());
    if(!actual.peak)return;
    assert(actual.peak->t_obs==expected.peak->t_obs && actual.peak->t_ready==expected.peak->t_ready);
    assert(actual.peak->strength==expected.peak->strength && actual.peak->positive_mass==expected.peak->positive_mass);
    assert(actual.peak->t_support==expected.peak->t_support);
}
void missing_ready_keeps_original_attack_and_confirming_support() {
    Fixture f;f.step(0,0.);
    f.values[0]=1;
    assert(!f.detector.process(f.values,.02,0.)); // Known zero is causally invalid here; None is not zero.
    f.step(1,std::nullopt);assert(f.channel().pending_t_obs==.02 && !f.channel().peak);
    f.values.fill(0);f.step(2,std::nullopt);
    assert(f.channel().peak && f.channel().peak->t_obs==.02);
    assert(!f.channel().peak->t_ready && f.channel().peak->t_support==.04);
    assert(f.channel().peak->strength==1);
}
void invalid_known_readiness_preserves_output_and_continuation() {
    Fixture subject,control;
    subject.step(0,std::nullopt);control.step(0,std::nullopt);
    subject.values[0]=control.values[0]=1;
    subject.step(1,std::nullopt);control.step(1,std::nullopt);
    const auto before=subject.channel();subject.values.fill(0);control.values.fill(0);
    for(const auto ready:{0.,.039,std::numeric_limits<double>::infinity(),
                         -std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        assert(!subject.detector.process(subject.values,.04,ready));
        same_observation(subject.channel(),before);
    }
    subject.step(2,std::nullopt);control.step(2,std::nullopt);
    same_observation(subject.channel(),control.channel());
    assert(subject.channel().peak && !subject.channel().peak->t_ready && subject.channel().peak->t_support==.04);
    subject.step(3,.061);control.step(3,.061);
    same_observation(subject.channel(),control.channel());
}
void bounded_hot_path() {
    Fixture f(true);allocation_count=0;count_allocations=true;
    for(unsigned i=0;i<4000;++i){f.values.fill(i%9==0?1.f:0.f);f.step(i);}
    for(unsigned i=4000;i<8000;++i){f.values.fill(i%9==0?1.f:0.f);f.step(i,std::nullopt);}
    count_allocations=false;assert(!allocation_count);
    assert(PreparedOnsets::workspace_bytes()==sizeof(PreparedOnsets));
}
}
int main() {
    causal_peak_and_plateau();separate_refractory_and_simultaneous_peaks();
    learns_background_without_clipping_input();normalized_uint8_matches_float();
    invalid_inputs_preserve_pending_peak();priming_reset_and_absolute_floor();bounded_hot_path();
    enters_mass_gate_without_replacing_an_eligible_peak();
    tonal_attack_crosses_mass_floor_while_contrast_falls();
    tonal_seed_distinguishes_overlap_from_release();
    missing_ready_keeps_original_attack_and_confirming_support();
    invalid_known_readiness_preserves_output_and_continuation();
    std::cout<<"causal onset contract passed; workspace="<<dsp_kernels::PreparedOnsets::workspace_bytes()<<'\n';
}
