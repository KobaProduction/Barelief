#include <dsp_kernels/rhythm.h>
#include <dsp_kernels/controlled_accents.h>
#include "../../libs/dsp_kernels/src/correlation_internal.h"
#include "../../libs/dsp_kernels/src/rhythm/state.h"
#include <algorithm>
#include "../support/test_aligned_allocation.h"
#include <atomic>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <tuple>

namespace {bool observe_allocations=false;std::size_t allocations=0;}
void* operator new(std::size_t size) {
    if(observe_allocations)++allocations;
    if(auto* result=std::malloc(size?size:1))return result;
    throw std::bad_alloc{};
}
void operator delete(void* value) noexcept {std::free(value);}
void operator delete(void* value,std::size_t) noexcept {std::free(value);}
void* operator new(std::size_t size,std::align_val_t alignment) {
    if(observe_allocations)++allocations;
    if(auto* result=test_allocation::allocate_aligned(size,static_cast<std::size_t>(alignment)))return result;
    throw std::bad_alloc{};
}
void operator delete(void* value,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}
void operator delete(void* value,std::size_t,std::align_val_t) noexcept {test_allocation::deallocate_aligned(value);}

namespace {
namespace r=dsp_kernels::rhythm;
struct Fixture {
    r::Analyzer analyzer;
    std::array<std::uint8_t,64> features{};
    r::Frame frame;
    explicit Fixture(const r::Config& config={}){assert(analyzer.prepare(config));frame.features=features;frame.sample_rate_hz=32768;}
    void step(unsigned index) {
        frame.sequence=index;frame.t_obs=double(index)/60;frame.t_ready=frame.t_obs;frame.t_pub=frame.t_obs;
        frame.sample_index=std::uint64_t(std::llround(frame.t_obs*32768));assert(analyzer.process(frame));
    }
};
void bounded_processing() {
    Fixture fixture;allocations=0;observe_allocations=true;
    for(unsigned i=0;i<800;++i){fixture.features.fill(i%30==0?200:0);fixture.step(i);}
    observe_allocations=false;
    assert(allocations==0);assert(fixture.analyzer.output().history_frames==512);
    assert(fixture.analyzer.output().tempo.status!=r::Status::Determined);
    assert(fixture.analyzer.output().rhythm_grid.status!=r::Status::Determined);
}
void invalid_is_atomic() {
    Fixture fixture;fixture.step(0);fixture.step(1);
    const auto history=fixture.analyzer.output().history_frames;
    fixture.frame.t_pub=-1;assert(!fixture.analyzer.process(fixture.frame));
    assert(fixture.analyzer.output().history_frames==history);
    fixture.frame.t_pub=fixture.frame.t_obs;fixture.frame.features=std::span{fixture.features}.first(63);
    assert(!fixture.analyzer.process(fixture.frame));assert(fixture.analyzer.output().history_frames==history);
    r::Config invalid;invalid.acf_window=513;assert(!fixture.analyzer.prepare(invalid));
    assert(fixture.analyzer.output().history_frames==history);
}
void acf_support_preserves_open_boundaries_and_ties() {
    constexpr double limit=1.05;
    // Probe exact signed differences even where Float32 BPM cannot land on the edge.
    const std::array differences{std::nextafter(limit,2.),limit,std::nextafter(limit,0.),0.,0.,
        std::nextafter(-limit,0.),-limit,std::nextafter(-limit,-2.)};
    const std::array<r::LagEvidence,8> rows{{{122.f,.95f,1},{121.05f,.99f,2},{121.04f,.4212372f,3},{120.f,0.f,4},
        {120.f,-0.f,5},{118.96f,.3823513f,6},{118.95f,.99f,7},{118.f,.95f,8}}};
    const std::span cache{rows};
    const auto difference=[&](const r::LagEvidence& value){return differences[value.lag-1];};
    assert(r::detail::acf_support(cache,0.f,difference)==.4212372f);
    assert(r::detail::acf_support(cache.subspan(3),0.f,difference)==.3823513f);
    assert(r::detail::acf_support(cache.first(2),0.f,difference)==0.f);
    assert(r::detail::acf_support(cache.last(2),0.f,difference)==0.f);
    assert(std::signbit(r::detail::acf_support(cache.subspan(3,2),-0.f,difference)));
    assert(std::signbit(r::detail::acf_support(cache.first(0),-0.f,difference)));
}
float full_acf_support(std::span<const r::LagEvidence> cache,double period) {
    float support=0;
    for(const auto& value:cache)if(std::abs(value.bpm-60/period)<1.05)support=std::max(support,value.score);
    return support;
}
void acf_half_lag_preserves_the_equivalence_boundary() {
    auto engine=std::make_unique<r::detail::Engine>();
    engine->acf.push({61.017f,1.f,59});
    engine->proposals(true);
    const auto proposals=engine->periods.span();
    const auto at=std::find_if(proposals.begin(),proposals.end(),[](auto period){return period.canonical()==.491667;});
    assert(at!=proposals.end() && at->acf_based());
    assert(std::none_of(proposals.begin(),proposals.end(),[](auto period){return period.canonical()==.491666;}));
    assert(r::detail::equivalent(.5,.491667,60));
    assert(!r::detail::equivalent(.5,.491666,60));
}
void acf_half_hop_exact_bounds() {
    using r::detail::PeriodProposal;
    for(const unsigned fps:{30,45,60}){
        const auto boundary=PeriodProposal::from_acf(double(2*fps-1)/(2*fps));
        const auto exact=PeriodProposal::from_acf(1);
        assert(r::detail::equivalent(exact,boundary,fps));
        assert(r::detail::equivalent(PeriodProposal{1},boundary,fps));
        assert(!r::detail::equivalent(PeriodProposal{std::nextafter(1.,2.)},boundary,fps));
        assert(!r::detail::equivalent(exact,PeriodProposal::from_acf(double(2*fps-2)/(2*fps)),fps));
    }
    assert(!r::detail::equivalent(PeriodProposal{.5},PeriodProposal::from_acf(29./60),30));
}
void acf_half_hop_collision_keeps_independent_ioi() {
    using r::detail::PeriodProposal;
    auto engine=std::make_unique<r::detail::Engine>();
    engine->cfg.feature_rate_fps=30;
    engine->cfg.min_bpm=30;
    const auto distinct=std::nextafter(59./60,0.);
    auto& group=*engine->group(1,true);
    for(const double time:{0.,distinct,2*distinct})group.times.push(time);
    engine->acf.push({30.508f,1.f,59});
    engine->proposals(true);
    const auto proposals=engine->periods.span();
    const auto found=std::find_if(proposals.begin(),proposals.end(),[](auto period){return period.canonical()==.983333;});
    assert(found!=proposals.end() && !found->acf_based());
    assert(found->seconds()==distinct && !r::detail::equivalent(*found,PeriodProposal{1},30));
    assert(!r::detail::equivalent(*found,PeriodProposal::from_acf(1),30));
}
struct HalfHopFixture {
    r::Analyzer analyzer;
    std::array<float,64> features{};
    r::Frame frame;
    explicit HalfHopFixture() {
        r::Config cfg;cfg.feature_rate_fps=30;cfg.feature_hop_samples=1000;cfg.min_bpm=30;
        assert(analyzer.prepare(cfg,r::TempoRefinementMode::RefineWhenReady));
        frame.epoch=1;frame.sample_rate_hz=30000;frame.features=features;
    }
    void step(unsigned sequence,bool independent) {
        const auto phase=sequence%30;
        features.fill(phase<4?.20f*float(phase+1):0);
        frame.sequence=sequence;
        frame.sample_index=sequence*1000;
        frame.t_obs=double(sequence)/30;
        frame.t_ready=frame.t_pub=frame.t_obs;
        const std::array accents{r::Accent{frame.t_obs,.9f,phase==0?r::Kind::Bass:r::Kind::Hat,
            phase==0?101u:201u,phase==0 || !independent?1u:2u,frame.t_obs}};
        frame.accents=std::span{accents}.first(phase==0 || phase==15 ? 1 : 0);
        assert(analyzer.process(frame));
    }
};
void prepared_30fps_half_hop_anchors_with_independent_evidence() {
    HalfHopFixture positive,same_source;
    unsigned anchors=0;
    for(unsigned sequence=0;sequence<360;++sequence){
        positive.step(sequence,true);same_source.step(sequence,false);
        const auto& output=positive.analyzer.output();
        assert(same_source.analyzer.output().rhythm_grid.status!=r::Status::Determined);
        if(output.rhythm_grid.status!=r::Status::Determined)continue;
        assert(sequence>=60 && output.grid_period_s==1. && output.grid_phase_s.has_value());++anchors;
    }
    const auto view=positive.analyzer.analysis();
    const auto lag=std::find_if(view.lag_evidence.begin(),view.lag_evidence.end(),[](const auto& value){return value.lag==59;});
    const auto& final=positive.analyzer.output();
    const auto candidates=std::span(final.candidates).first(final.candidate_count);
    assert(lag!=view.lag_evidence.end() && lag->score>0 && final.rhythm_grid.status==r::Status::Determined);
    assert(std::any_of(candidates.begin(),candidates.end(),[](const auto& value){return value.period_s==.983333;}));
    std::cout<<"30Hz half-hop anchored frames="<<anchors<<" lag59="<<lag->score<<'\n';
}
enum class EndpointShift { None,ShortLast,NearHalfTurn };
struct HierarchyEndpointFixture {
    r::Analyzer analyzer;
    std::array<float,96> features{};
    r::Frame frame;
    unsigned next_window=1;
    explicit HierarchyEndpointFixture(bool isolate_one_second=false) {
        r::Config config;config.feature_count=96;config.feature_hop_samples=600;
        if(isolate_one_second)config.max_bpm=std::nextafter(60.f,61.f);
        assert(analyzer.prepare(config,r::TempoRefinementMode::PreliminaryOnly));
        frame.features=std::span<const float>{features};frame.sample_rate_hz=36000;
    }
    void step(unsigned window,EndpointShift shift) {
        frame.sequence=window;frame.sample_index=std::uint64_t(window-1)*600;
        frame.t_obs=double(window-1)/60+.05572222222222222;frame.t_ready=frame.t_obs;frame.t_pub=frame.t_obs;
        const bool bass=window>=27 && (window-27)%30==0;
        const bool hat=window>=42 && (window-42)%30==0;
        double attack=frame.t_obs-1./60;
        if(window==147 && shift==EndpointShift::ShortLast)attack=2.472388;
        if(window==57 && shift==EndpointShift::NearHalfTurn)attack=.972390;
        const std::array accents{r::Accent{attack,bass?.97316086f:.97194731f,bass?r::Kind::Bass:r::Kind::Hat,
            bass?101u:201u,bass?1u:2u,frame.t_obs}};
        frame.accents=std::span<const r::Accent>{accents}.first(bass || hat?1:0);
        assert(analyzer.process(frame));
    }
    void advance(unsigned last,EndpointShift shift=EndpointShift::None) {
        while(next_window<=last)step(next_window++,shift);
    }
    const r::Candidate& one_second() const {
        const auto& output=analyzer.output();
        const auto candidates=std::span(output.candidates).first(output.candidate_count);
        const auto found=std::find_if(candidates.begin(),candidates.end(),[](const auto& value){return value.period_s==1.;});
        assert(found!=candidates.end());return *found;
    }
};
void hierarchy_keeps_exact_endpoint_ticks_without_admitting_a_short_span() {
    HierarchyEndpointFixture fixture;
    fixture.advance(132);assert(!fixture.one_second().accent.available);
    fixture.advance(147);const auto five=fixture.one_second();
    fixture.advance(177);const auto six=fixture.one_second();
    HierarchyEndpointFixture short_span(true),near_half_turn(true);
    short_span.advance(147,EndpointShift::ShortLast);
    near_half_turn.advance(147,EndpointShift::NearHalfTurn);
    assert(!short_span.one_second().accent.available && !near_half_turn.one_second().accent.available);
    std::cout<<"one-second hierarchy with five accents available="<<five.accent.available
        <<" and six accents phase="<<bool(six.accent.phase)<<'\n'<<std::flush;
    assert(five.accent.available && five.accent.phase==.472389 && five.tactus_phase==five.accent.phase);
    assert(five.accent.strong_count==5 && five.accent.weak_count==4);
    assert(five.accent.fit==.2f && five.accent.coverage==1 && five.accent.weak_offbeat==0 && five.accent.score==.4f);
    assert(five.tactus_support==five.accent.fit);
    assert(!six.accent.available && !six.accent.phase && !six.tactus_phase && six.accent.score==0);
}
void explicit_empty_and_saturation() {
    Fixture fixture;fixture.frame.accents=std::span<const r::Accent>{};
    for(unsigned i=0;i<180;++i){fixture.features.fill(i%30==0?255:0);fixture.step(i);assert(!fixture.analyzer.output().event_count);}
    fixture.frame.saturated=true;fixture.step(180);
    assert(fixture.analyzer.output().reset==r::Reset::Saturated);assert(!fixture.analyzer.output().history_frames);
    assert(fixture.analyzer.output().tempo.status==r::Status::Unknown);
}
void packing() {
    std::array<float,4098> coefficients{};std::array<std::uint8_t,64> output{};r::PackingStatistics stats;
    coefficients[0]=10000;assert(r::pack_rfft(coefficients,output,stats));assert(stats.nonzero_bands==0);
    coefficients[4096]=1024;assert(r::pack_rfft(coefficients,output,stats));assert(output.back()==255);
    assert(stats.nonzero_bands==1);const auto before=output;
    coefficients[2]=std::numeric_limits<float>::quiet_NaN();assert(!r::pack_rfft(coefficients,output,stats));assert(output==before);
}
void normalized_amplitude_packing() {
    std::array<float,2048> amplitudes{};std::array<std::uint8_t,64> output{};r::PackingStatistics stats;
    amplitudes[2047]=.5f;assert(r::pack_peak_amplitudes(amplitudes,output,stats));
    assert(output.back()==128 && stats.nonzero_bands==1 && stats.clipped_bands==0);
    const auto before=output;amplitudes[0]=std::numeric_limits<float>::quiet_NaN();
    assert(!r::pack_peak_amplitudes(amplitudes,output,stats) && output==before);
    amplitudes[0]=0;amplitudes[2047]=1;
    std::array<std::uint8_t,96> other{};
    assert(r::pack_peak_amplitudes(amplitudes,other,stats));
    assert(other.back()==255 && stats.clipped_bands==1);
    std::array<float,4098> raw{};raw[4096]=1024;
    assert(r::pack_rfft(raw,output,stats) && output.back()==255);
}
void spectral_peaks_preserve_time_without_instrument_claims() {
    r::Config config;config.onset_channel_count=2;config.onset_channels[0]={0,32};config.onset_channels[1]={32,32};
    Fixture fixture(config);fixture.step(0);
    fixture.features.fill(200);fixture.step(1);assert(!fixture.analyzer.output().event_count);
    fixture.features.fill(0);fixture.step(2);
    assert(!fixture.analyzer.output().event_count && fixture.analyzer.output().onset_channel_count==2);
    assert(fixture.analyzer.output().onset_channels[0].peak->t_ready==2./60);
    fixture.step(3);const auto& result=fixture.analyzer.output();assert(result.event_count==1);
    assert(result.events[0].observation.t_obs==1./60 && result.events[0].t_ready==3./60);
    assert(result.events[0].observation.kind==r::Kind::Unknown && result.events[0].observation.group==0);
    assert(result.events[0].source_channels==3);
    assert(result.rhythm_grid.status!=r::Status::Determined);
    fixture.frame.accents=std::span<const r::Accent>{};fixture.features.fill(255);fixture.step(4);
    assert(!fixture.analyzer.output().event_count && !fixture.analyzer.output().onset_channel_count);
    fixture.frame.accents.reset();fixture.step(5);assert(!fixture.analyzer.output().event_count);
}
void assert_clipping_statistics(const r::Analyzer& analyzer,std::uint64_t frames,std::uint64_t values,float maximum) {
    const auto statistics=analyzer.clipping_statistics();
    assert(statistics.clipped_frames==frames);
    assert(statistics.clipped_values==values);
    assert(statistics.maximum_before_clamp==maximum);
}

void float_input_retains_weak_attacks_and_headroom() {
    Fixture fixture;std::array<float,64> linear{};fixture.frame.features=std::span<const float>{linear};fixture.step(0);
    assert_clipping_statistics(fixture.analyzer,0,0,0);
    linear.fill(.0005f);fixture.step(1);
    assert(fixture.analyzer.analysis().features[0]==.0005f);
    assert_clipping_statistics(fixture.analyzer,0,0,.0005f);
    linear.fill(0);fixture.step(2);assert(fixture.analyzer.output().event_count==1);
    for(unsigned i=3;i<10;++i)fixture.step(i);
    linear.fill(1.f);fixture.step(10);
    assert(fixture.analyzer.output().onset_channels[0].above_unit_values==0);
    assert(fixture.analyzer.output().onset_channels[0].mean_level==1);
    assert_clipping_statistics(fixture.analyzer,0,0,1);
    linear.fill(0);fixture.step(11);assert(fixture.analyzer.output().event_count==1);
    linear.fill(.0005f);linear[0]=1.33944046f;linear[1]=1.01f;fixture.step(12);
    const auto features=fixture.analyzer.analysis().features;
    assert(features[0]==1 && features[1]==1 && features[2]==.0005f);
    assert(linear[0]==1.33944046f && linear[1]==1.01f);
    assert(fixture.analyzer.output().onset_channels[0].above_unit_values==0);
    assert_clipping_statistics(fixture.analyzer,1,2,1.33944046f);
    fixture.step(13);assert_clipping_statistics(fixture.analyzer,2,4,1.33944046f);
}
void float_invalid_is_atomic_and_format_change_resets() {
    Fixture fixture;std::array<float,64> linear{};fixture.frame.features=std::span<const float>{linear};fixture.step(0);
    linear[0]=1.33944046f;
    for(const float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-1.f}){
        linear[1]=invalid;assert(!fixture.analyzer.process(fixture.frame));
        assert(fixture.analyzer.output().history_frames==1);
        assert_clipping_statistics(fixture.analyzer,0,0,0);
    }
    linear[1]=0;fixture.frame.features=std::span<const float>{linear}.first(63);
    assert(!fixture.analyzer.process(fixture.frame));assert_clipping_statistics(fixture.analyzer,0,0,0);
    fixture.frame.features=std::span<const float>{linear};fixture.frame.t_pub=-1;
    assert(!fixture.analyzer.process(fixture.frame));assert_clipping_statistics(fixture.analyzer,0,0,0);
    assert(fixture.analyzer.output().history_frames==1);
    fixture.frame.t_pub=fixture.frame.t_obs;linear[0]=0;fixture.step(1);
    fixture.frame.features=fixture.features;fixture.step(2);
    assert(fixture.analyzer.output().reset==r::Reset::Profile && fixture.analyzer.output().history_frames==1);
    fixture.frame.features=std::span<const float>{linear};allocations=0;observe_allocations=true;
    for(unsigned i=3;i<803;++i){linear.fill(i%30==0?.75f:0);fixture.step(i);}
    observe_allocations=false;assert(allocations==0);assert_clipping_statistics(fixture.analyzer,0,0,.75f);
}
void clipping_statistics_follow_prepared_instance() {
    Fixture fixture;std::array<float,64> linear{};linear[2]=2;fixture.frame.features=std::span<const float>{linear};fixture.step(0);
    fixture.analyzer.reset();assert_clipping_statistics(fixture.analyzer,1,1,2);
    linear.fill(0);fixture.step(10);fixture.frame.profile=1;fixture.step(11);
    assert(fixture.analyzer.output().reset==r::Reset::Profile);
    assert_clipping_statistics(fixture.analyzer,1,1,2);
    fixture.step(20);assert(fixture.analyzer.output().reset==r::Reset::Gap);
    fixture.frame.epoch=1;fixture.step(21);assert(fixture.analyzer.output().reset==r::Reset::Epoch);
    assert_clipping_statistics(fixture.analyzer,1,1,2);
    r::Analyzer copy;assert_clipping_statistics(copy,0,0,0);assert(copy.prepare());
    assert(copy.copy_state_from(fixture.analyzer));assert_clipping_statistics(copy,1,1,2);
    r::Config bad;bad.acf_window=513;assert(!fixture.analyzer.prepare(bad));
    assert_clipping_statistics(fixture.analyzer,1,1,2);
    assert(fixture.analyzer.prepare());assert_clipping_statistics(fixture.analyzer,0,0,0);
}

void observer_geometry_is_prepared_atomically() {
    Fixture fixture;fixture.step(0);const auto history=fixture.analyzer.output().history_frames;
    r::Config bad;bad.onset_channel_count=1;bad.onset_channels[0]={60,8};assert(!fixture.analyzer.prepare(bad));
    assert(fixture.analyzer.output().history_frames==history);
    std::array<std::uint8_t,96> other{};fixture.frame.features=other;
    assert(!fixture.analyzer.process(fixture.frame));assert(fixture.analyzer.output().history_frames==history);
    r::Config wide;wide.feature_count=96;assert(fixture.analyzer.prepare(wide));assert(fixture.analyzer.process(fixture.frame));
}
struct ExactCadenceFixture {
    r::Analyzer analyzer;
    std::array<float,64> features{};
    r::Frame frame;
    ExactCadenceFixture() {
        r::Config config;config.feature_hop_samples=600;
        assert(analyzer.prepare(config));frame.features=std::span<const float>{features};frame.sample_rate_hz=36000;
    }
    bool step(std::uint64_t sequence,std::uint64_t sample) {
        frame.sequence=sequence;frame.sample_index=sample;
        frame.t_obs=double(sample)/36000;frame.t_ready=frame.t_pub=frame.t_obs;
        return analyzer.process(frame);
    }
};
void declared_hop_gap_and_reset_priorities() {
    ExactCadenceFixture fixture;fixture.frame.discontinuity=true;
    assert(fixture.step(0,0) && fixture.analyzer.output().reset==r::Reset::None);
    fixture.frame.discontinuity=false;
    assert(fixture.step(1,600) && fixture.analyzer.output().history_frames==2);
    assert(fixture.step(2,1800) && fixture.analyzer.output().reset==r::Reset::Gap);
    assert(fixture.analyzer.output().history_frames==1);
    fixture.frame.discontinuity=true;++fixture.frame.profile;
    assert(fixture.step(3,2400) && fixture.analyzer.output().reset==r::Reset::Profile);
    ++fixture.frame.epoch;
    assert(fixture.step(4,3000) && fixture.analyzer.output().reset==r::Reset::Epoch);
    fixture.frame.saturated=true;
    assert(fixture.step(5,3600) && fixture.analyzer.output().reset==r::Reset::Saturated);
    assert(fixture.analyzer.output().history_frames==0);
}
void declared_rate_refusal_is_atomic() {
    ExactCadenceFixture fixture;assert(fixture.step(0,0));
    fixture.frame.sample_rate_hz=48000;
    assert(!fixture.step(1,600) && fixture.analyzer.output().history_frames==1);
    fixture.frame.sample_rate_hz=36000;
    assert(fixture.step(1,600) && fixture.analyzer.output().history_frames==2);
    fixture.frame.discontinuity=true;
    assert(fixture.step(2,1200) && fixture.analyzer.output().reset==r::Reset::Gap);
    assert(fixture.analyzer.output().history_frames==1);
}
void bounded_clock_span() {
    r::Analyzer analyzer;r::Config config;config.accent_horizon_s=1e9;config.max_event_age_s=1e9;
    assert(analyzer.prepare(config,r::TempoRefinementMode::RefineWhenReady));
    std::array<std::uint8_t,64> features{};
    std::array<r::Accent,2> accents{};
    r::Frame frame;frame.features=features;frame.sample_rate_hz=32768;frame.accents=accents;
    for(unsigned i=0;i<110;++i){
        features.fill(i%30==0?200:0);frame.sequence=i;frame.sample_index=std::uint64_t(i)*256*32768;
        frame.t_obs=1e18+double(i)*256;frame.t_ready=frame.t_obs;frame.t_pub=frame.t_obs;
        accents={r::Accent{frame.t_obs,.9,r::Kind::Bass,1,1},r::Accent{frame.t_obs-128,.9,r::Kind::Hat,2,2}};
        assert(analyzer.process(frame));
    }
    assert(analyzer.output().heavy_executed);
    assert(std::isfinite(analyzer.output().activity));
    assert(analyzer.output().tempo.status!=r::Status::Determined);
}
bool same_estimate(const r::Estimate& a,const r::Estimate& b) {
    return std::tie(a.status,a.reason,a.score,a.t_obs,a.t_ready,a.age_s,a.t_pub)==
        std::tie(b.status,b.reason,b.score,b.t_obs,b.t_ready,b.age_s,b.t_pub);
}
bool same_accent(const r::Accent& a,const r::Accent& b) {
    return std::tie(a.t_obs,a.strength,a.kind,a.provenance,a.group,a.t_support)==
        std::tie(b.t_obs,b.strength,b.kind,b.provenance,b.group,b.t_support);
}
bool same_hierarchy(const r::Hierarchy& a,const r::Hierarchy& b) {
    return std::tie(a.available,a.score,a.coverage,a.fit,a.weak_offbeat,a.phase,a.groups,a.strong_count,a.weak_count)==
        std::tie(b.available,b.score,b.coverage,b.fit,b.weak_offbeat,b.phase,b.groups,b.strong_count,b.weak_count);
}
bool same_candidate(const r::Candidate& a,const r::Candidate& b) {
    if(std::tie(a.bpm,a.period_s,a.score,a.ioi,a.acf,a.phase_support,a.phase_penalty)!=
        std::tie(b.bpm,b.period_s,b.score,b.ioi,b.acf,b.phase_support,b.phase_penalty))return false;
    if(std::tie(a.phase,a.t_obs,a.phase_t_obs,a.tactus_phase,a.tactus_support,a.tactus_t_obs,
        a.subdivision_phase,a.subdivision_support,a.subdivision_t_obs,a.phase_group)!=
        std::tie(b.phase,b.t_obs,b.phase_t_obs,b.tactus_phase,b.tactus_support,b.tactus_t_obs,
        b.subdivision_phase,b.subdivision_support,b.subdivision_t_obs,b.phase_group))return false;
    return a.group_support==b.group_support && same_hierarchy(a.accent,b.accent);
}
bool same_event(const r::Event& a,const r::Event& b) {
    return same_accent(a.observation,b.observation) &&
        std::tie(a.sequence,a.evidence_omitted,a.t_ready,a.source_channels)==
        std::tie(b.sequence,b.evidence_omitted,b.t_ready,b.source_channels);
}
bool same_peak(const dsp_kernels::OnsetPeak& a,const dsp_kernels::OnsetPeak& b) {
    return std::tie(a.t_obs,a.t_ready,a.strength,a.positive_mass,a.t_support)==
        std::tie(b.t_obs,b.t_ready,b.strength,b.positive_mass,b.t_support);
}
bool same_onset(const dsp_kernels::OnsetObservation& a,const dsp_kernels::OnsetObservation& b) {
    if(std::tie(a.flux,a.contrast,a.threshold,a.mean_level,a.above_unit_values,a.pending_t_obs)!=
        std::tie(b.flux,b.contrast,b.threshold,b.mean_level,b.above_unit_values,b.pending_t_obs))return false;
    if(a.peak.has_value()!=b.peak.has_value())return false;
    return !a.peak || same_peak(*a.peak,*b.peak);
}
bool same_change(const r::Change& a,const r::Change& b) {
    return std::tie(a.present,a.acoustic_only,a.from_bpm,a.to_bpm,a.point_s,a.confirm_s,a.spread,a.group,a.intervals)==
        std::tie(b.present,b.acoustic_only,b.from_bpm,b.to_bpm,b.point_s,b.confirm_s,b.spread,b.group,b.intervals);
}
bool same_octave(const r::Octave& a,const r::Octave& b) {
    return std::tie(a.status,a.reason,a.chosen_bpm,a.gap,a.groups)==
        std::tie(b.status,b.reason,b.chosen_bpm,b.gap,b.groups);
}
bool same_raw_roles(const r::Output& a,const r::Output& b) {
    return same_estimate(a.accent_events,b.accent_events) && same_estimate(a.tempo,b.tempo) &&
        same_estimate(a.rhythm_grid,b.rhythm_grid) && same_estimate(a.tempo_dynamics,b.tempo_dynamics) &&
        same_estimate(a.evidence,b.evidence) && same_estimate(a.diagnostics,b.diagnostics);
}
bool same_raw_values(const r::Output& a,const r::Output& b) {
    return std::tie(a.bpm,a.period_s,a.grid_period_s,a.grid_phase_s,a.next_beat_s,a.bpm_per_s,a.raw_support,a.periodicity)==
        std::tie(b.bpm,b.period_s,b.grid_period_s,b.grid_phase_s,b.next_beat_s,b.bpm_per_s,b.raw_support,b.periodicity);
}
bool same_raw_counters(const r::Output& a,const r::Output& b) {
    return std::tie(a.candidate_count,a.event_count,a.onset_channel_count,a.onset_fusion_dropped,a.activity,a.onset_contrast,
        a.history_frames,a.positive_changes,a.cost_units,a.possible_cost_units,a.evidence_group_overflow,
        a.subdivision_recovery_count,a.heavy_executed,a.schedule,a.reset)==
        std::tie(b.candidate_count,b.event_count,b.onset_channel_count,b.onset_fusion_dropped,b.activity,b.onset_contrast,
        b.history_frames,b.positive_changes,b.cost_units,b.possible_cost_units,b.evidence_group_overflow,
        b.subdivision_recovery_count,b.heavy_executed,b.schedule,b.reset);
}
bool same_raw_tracking(const r::Output& a,const r::Output& b) {
    return std::tie(a.last_acf_t_obs,a.tracking_start_s,a.confirmed_strong_ioi_s,a.pending_primary_since,
        a.pending_subdivision_since,a.tempo_anchor_group)==
        std::tie(b.last_acf_t_obs,b.tracking_start_s,b.confirmed_strong_ioi_s,b.pending_primary_since,
        b.pending_subdivision_since,b.tempo_anchor_group);
}
void assert_same_raw_arrays(const r::Output& a,const r::Output& b) {
    for(std::size_t i=0;i<a.candidates.size();++i)assert(same_candidate(a.candidates[i],b.candidates[i]));
    for(std::size_t i=0;i<a.events.size();++i)assert(same_event(a.events[i],b.events[i]));
    for(std::size_t i=0;i<a.onset_channels.size();++i)assert(same_onset(a.onset_channels[i],b.onset_channels[i]));
}
void assert_same_raw(const r::Output& a,const r::Output& b) {
    assert(same_raw_roles(a,b) && same_raw_values(a,b));
    assert(same_raw_counters(a,b) && same_raw_tracking(a,b));
    assert(same_octave(a.octave,b.octave));
    assert(same_change(a.change,b.change) && same_change(a.previous_episode,b.previous_episode));
    assert_same_raw_arrays(a,b);
}
// Recorded virtual receipts isolate numerical invariants; this is not elapsed-time evidence.
struct ControlledClock {
    std::atomic<std::uint64_t> now_ns{1000000000};
    mutable std::atomic<std::size_t> samples{0};
};
r::ClockReading read_controlled_clock(const void* user) noexcept {
    const auto& clock=*static_cast<const ControlledClock*>(user);
    clock.samples.fetch_add(1,std::memory_order_relaxed);
    return {clock.now_ns.load(std::memory_order_relaxed),17,7,0};
}
r::TimingPreparation corrected_timing(const std::shared_ptr<ControlledClock>& clock) {
    r::TimingPreparation result;
    result.policy.mapping={.provider_id=7,.provider_epoch=17,.source_domain_id=19,.source_epoch=0,.mapping_ref=23,
        .monotonic_origin_ns=1000000000,.valid_ns_begin=1000000000,.valid_ns_end=1001000000000,
        .source_origin_sample=0,.source_origin_s=0,.affine_rate=1,.offset_error_s=0,.drift_error=0,.coordinate_error_s=0,.flags=8191};
    result.policy.leases.fill(2.);
    result.policy.required_lead_s=.05;result.policy.visibility_lag_bound_s=0;
    result.policy.visibility_boundary=r::PublicationBoundary::OwnerCohortLinearization;
    result.clock={read_controlled_clock,clock.get(),clock};
    return result;
}
struct CompletionProbe {
    r::Analyzer* analyzer=nullptr;
    r::AnalysisAcceptance* receipt=nullptr;
    std::array<std::size_t,7> stages{};
    std::uint64_t base_ns=0;
    std::size_t calls=0;
    bool unavailable=false;
};
r::StageReceipt sample_completion(void* user,r::StreamingStage stage,std::uint64_t version) noexcept {
    auto& probe=*static_cast<CompletionProbe*>(user);
    assert(stage>=r::StreamingStage::ObserverEvents && stage<=r::StreamingStage::AnalyticalResult);
    assert(probe.receipt && probe.receipt->accepted && probe.receipt->analysis_version==version);
    assert(probe.receipt->timing_disposition==r::TimingDisposition::AcceptedPending);
    assert(probe.analyzer->analysis_version()==version);
    ++probe.stages[static_cast<std::size_t>(stage)-2];++probe.calls;
    if(probe.unavailable)return {0,0,static_cast<std::uint32_t>(r::StreamingReason::ClockUnavailable)};
    return {probe.base_ns+probe.calls*1000,7,0};
}
struct CorrectedFixture {
    std::shared_ptr<ControlledClock> clock;
    r::Analyzer analyzer;
    std::array<float,64> features{};
    std::array<r::Accent,2> accents{};
    r::Frame frame;
    r::AnalysisTimingInput input;
    r::AnalysisAcceptance receipt;
    CompletionProbe probe;
    r::CompletionPort port;
    explicit CorrectedFixture(const std::shared_ptr<ControlledClock>& source,double lead=.05,
        const r::Config& config={},r::TempoRefinementMode mode=r::TempoRefinementMode::RefineWhenReady):clock(source) {
        auto timing=corrected_timing(clock);timing.policy.required_lead_s=lead;
        assert(analyzer.prepare(config,mode,timing));
        frame.features=std::span<const float>{features};frame.sample_rate_hz=32768;frame.profile=11;
        probe.analyzer=&analyzer;probe.receipt=&receipt;port={sample_completion,&probe,&receipt};
    }
    void observe(unsigned index) {
        frame.sequence=index;frame.t_obs=double(index)/60;
        frame.sample_index=std::uint64_t(std::llround(frame.t_obs*32768));
        frame.support_bounds=signal_contracts::TimeBounds{frame.t_obs,frame.t_obs};
        features.fill(index%15==0?.8f:.01f);
        accents={r::Accent{frame.t_obs,.9f,r::Kind::Bass,11,1,frame.t_obs},
            r::Accent{frame.t_obs,.8f,r::Kind::Snare,12,2,frame.t_obs}};
        const unsigned period=index<180?30:20;
        frame.accents=std::span<const r::Accent>{accents}.first(index%period==0?2:0);
        const auto source_ns=1000000000+std::uint64_t(index)*100000000;
        input.dependency={41,std::uint64_t(index)+7,frame.sample_index+1,source_ns,127,0,23};
        input.input_ready={source_ns+1000000,7,0};input.explicit_accents_share_dependency=true;
        probe.base_ns=source_ns+2000000;probe.calls=0;probe.stages.fill(0);
    }
    r::AnalysisAcceptance step(unsigned index) {
        observe(index);assert(!frame.t_ready && !frame.t_pub);
        return analyzer.analyze_observation(frame,input,port);
    }
};
r::PublicationInput publication_input(const CorrectedFixture& fixture,unsigned index,std::uint64_t delay_ns) {
    return {.context_generation=41,.producer_invocation=std::uint64_t(index)+1000,
        .analysis_version=fixture.analyzer.analysis_version(),.kernel_profile=fixture.frame.profile,.key_presence_mask=15,
        .publication={fixture.probe.base_ns+delay_ns,17,7,0},.boundary=r::PublicationBoundary::OwnerCohortLinearization};
}
void assert_same_patch(const r::PublicationPatch& a,const r::PublicationPatch& b) {
    assert(a.estimates==b.estimates && a.state==b.state && a.diagnostics==b.diagnostics);
    assert(a.legacy==b.legacy && a.changes==b.changes && a.octave==b.octave);
    assert(a.legacy_present==b.legacy_present && a.available==b.available);
}
void explicit_accents_need_owned_timing_scope() {
    constexpr std::uint32_t physical_fields=(1U<<2)|(0x3ffU<<5);
    const auto clock=std::make_shared<ControlledClock>();
    CorrectedFixture unbound(clock),bound(clock);
    for(unsigned index=0;index<2;++index){
        unbound.observe(index);unbound.input.explicit_accents_share_dependency=r::AnalysisTimingInput{}.explicit_accents_share_dependency;
        assert(unbound.analyzer.analyze_observation(unbound.frame,unbound.input,unbound.port).accepted);
        assert(bound.step(index).accepted);
        const auto& a=unbound.analyzer.output();const auto& b=bound.analyzer.output();
        assert(a.event_count==b.event_count && a.event_count==(index?0:2));
        assert(same_estimate(a.accent_events,b.accent_events) && unbound.probe.stages==bound.probe.stages);
        for(std::size_t i=0;i<a.event_count;++i){
            assert(a.events[i].sequence==b.events[i].sequence && same_accent(a.events[i].observation,b.events[i].observation));
            assert(!a.events[i].t_ready && b.events[i].t_ready);
        }
        r::PublicationPatch primary_only,shared;
        assert(unbound.analyzer.publication(publication_input(unbound,index,10000000),primary_only));
        assert(bound.analyzer.publication(publication_input(bound,index,10000000),shared));
        assert(!(std::uint32_t(primary_only.estimates[0])&physical_fields));
        assert((std::uint32_t(shared.estimates[0])&physical_fields)==physical_fields);
        assert(primary_only.estimates[20]==double(r::ExpiryScope::Unknown));
        assert(primary_only.estimates[5*21]==shared.estimates[5*21]);
    }
}
void built_in_accents_keep_owned_timing() {
    CorrectedFixture fixture(std::make_shared<ControlledClock>());
    bool emitted=false;
    for(unsigned index=0;index<70;++index){
        fixture.observe(index);fixture.frame.accents.reset();fixture.input.explicit_accents_share_dependency=false;
        fixture.features.fill(0);
        if(index==65)fixture.features[0]=1.f/64;
        if(index==66)fixture.features[0]=7.f/128;
        if(index>=67)fixture.features[0]=1.f/16;
        assert(fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port).accepted);
        const auto& output=fixture.analyzer.output();
        if(!output.event_count)continue;
        assert(output.event_count==1 && output.events[0].t_ready);
        assert(output.events[0].observation.kind==r::Kind::Unknown && output.events[0].observation.group==0);
        assert(output.events[0].observation.t_obs==66./60 && output.events[0].observation.t_support==67./60);
        r::PublicationPatch patch;
        assert(fixture.analyzer.publication(publication_input(fixture,index,10000000),patch));
        constexpr unsigned source_input_result=(1U<<2)|(1U<<7)|(1U<<8);
        assert((std::uint32_t(patch.estimates[0])&source_input_result)==source_input_result);
        emitted=true;
    }
    assert(emitted);
}
void assert_spectral_role_apex(const r::Event& event,const r::Event& ordinary,r::Kind kind,std::size_t group,unsigned index) {
    assert(event.sequence==ordinary.sequence && same_accent(event.observation,ordinary.observation) && event.t_ready==ordinary.t_ready);
    assert(event.observation.kind==r::Kind::Unknown && event.observation.group==0);
    const auto role=event.effective_observation();
    assert(role.kind==kind && role.group==group);
    assert(event.observation.t_obs==double(index-1)/60 && event.observation.t_support==double(index)/60);
}
void spectral_roles_link_to_one_confirmed_acoustic_apex() {
    const auto clock=std::make_shared<ControlledClock>();
    r::Config config;
    config.feature_count=96;config.feature_hop_samples=600;config.postdurational_accents=true;
    CorrectedFixture ordinary(clock,.05,config);
    config.spectral_role_evidence=true;
    CorrectedFixture typed(clock,.05,config);
    std::array<float,96> bands{};
    const std::array expected{r::Kind::Bass,r::Kind::Hat,r::Kind::Unknown,r::Kind::Unknown,r::Kind::Unknown};
    std::size_t confirmed=0;
    for(unsigned index=0;index<60;++index){
        bands.fill(0);
        if(index==8 || index==56)bands[0]=.8f;
        if(index==9)bands[32]=.05f;
        if(index==20)bands[32]=.8f;
        if(index==32)bands[0]=bands[32]=.4f;
        if(index==44)bands[0]=1.f;
        for(auto* fixture:{&ordinary,&typed}){
            fixture->observe(index);fixture->frame.accents.reset();fixture->frame.features=std::span<const float>{bands};
            fixture->frame.sample_rate_hz=36000;fixture->frame.sample_index=600*index;
            fixture->input.dependency.accepted_source_end=fixture->frame.sample_index+4096;
            fixture->input.explicit_accents_share_dependency=false;
            fixture->probe.unavailable=index==57;
            assert(fixture->analyzer.analyze_observation(fixture->frame,fixture->input,fixture->port).accepted);
        }
        const auto& base=ordinary.analyzer.output();const auto& tested=typed.analyzer.output();
        assert(base.event_count==tested.event_count && typed.probe.stages==ordinary.probe.stages);
        assert(ordinary.analyzer.contextual_accent()->event_sequence==typed.analyzer.contextual_accent()->event_sequence);
        if(!tested.event_count)continue;
        assert(tested.event_count==1 && confirmed<expected.size());
        assert_spectral_role_apex(tested.events[0],base.events[0],expected[confirmed],confirmed<2?confirmed+1:0,index);
        ++confirmed;
    }
    assert(confirmed==expected.size());
}
auto lineage_fields(const r::Lineage& value) {
    return std::tie(value.support_nominal,value.support_lower,value.support_upper,value.source_data_ns,value.input_ns,
        value.result_ns,value.analysis_version,value.birth_ordinal,value.flags,value.reason);
}
auto expiry_fields(const r::ExpiryEnvelope& value) {
    return std::tie(value.lower,value.upper,value.witness_id,value.witness_version,value.presence,value.scope,value.flags,value.reason);
}
auto dependency_fields(const r::PersistentTemporalProof& value) {
    return std::tie(value.dependency_ready_ns,value.dependency_witness_id,value.dependency_witness_version,value.flags,value.reason);
}
void assert_same_proof(const r::PersistentTemporalProof& a,const r::PersistentTemporalProof& b) {
    assert(lineage_fields(a.lineage)==lineage_fields(b.lineage));
    assert(expiry_fields(a.expiry)==expiry_fields(b.expiry));
    assert(dependency_fields(a)==dependency_fields(b));
}
struct ConditionalRefinementRankFixture {
    r::detail::TemporalOwner owner;
    std::unique_ptr<r::detail::Engine> engine=std::make_unique<r::detail::Engine>();
    r::detail::TemporalState& timing() const {return *owner.state;}
    explicit ConditionalRefinementRankFixture(const r::TimingPreparation& preparation) {
        assert(owner.prepare(preparation,1,8));engine->temporal=owner.state;
        r::detail::bind_temporal(*engine);timing().analysis_version=17;timing().birth_ordinal=12;
    }
    void add_events(std::uint32_t group,r::Kind kind,double shift) {
        auto* events=engine->group(group,true);
        for(unsigned i=0;i<5;++i){
            const auto time=1.+i*.5+shift;
            const r::Lineage proof{time,time,time,1000000000,1500000000,2000000000,16,group*10+i,16383,0};
            events->times.push(time,proof);engine->typed.push({time,.9f,kind,group,group,time},proof);
        }
    }
    void seed_rank() {
        add_events(1,r::Kind::Bass,0);add_events(2,r::Kind::Hat,.25);
        engine->last_heavy_obs=3;
        engine->acf.push({120,1,30});engine->acf.push({60,.5f,60});
        const r::Lineage cache{2.8,2.8,2.8,1000000000,2000000000,2500000000,17,7,16383,0};
        timing().acf()=r::detail::primitive_proof(cache,timing().preparation.policy.leases[2]);
    }
    void rank() {timing().begin_rank();engine->rank(3.5,true);}
};
void assert_same_acf_support_for_rank(r::detail::Engine& engine) {
    for(const auto period:engine.periods.span()){
        r::Candidate raw;
        raw.period_s=period.canonical();
        engine.candidate_support(raw,3.5,true);
        assert(raw.acf==full_acf_support(engine.acf.span(),raw.period_s));
    }
    for(const auto& ranked:std::span(engine.out.candidates).first(engine.out.candidate_count)){
        const auto expected=full_acf_support(engine.acf.span(),ranked.period_s);
        assert(ranked.acf==r::detail::rounded(expected,6));
    }
}
void occupied_acf_rank_matches_full_scan_with_fewer_comparisons() {
    ConditionalRefinementRankFixture fixture(corrected_timing(std::make_shared<ControlledClock>()));
    fixture.seed_rank();auto& engine=*fixture.engine;
    const auto length=engine.cfg.acf_min_frames;
    for(unsigned i=0;i<length;++i)engine.flux.push(i%2?1.f:0.f);
    assert(engine.calculate_acf(length));
    const auto cache=engine.acf.span();
    assert(std::is_sorted(cache.begin(),cache.end(),[](const auto& a,const auto& b){return a.bpm>b.bpm;}));
    fixture.rank();
    assert(engine.out.candidate_count>1 && engine.periods.count>1);
    assert_same_acf_support_for_rank(engine);

    unsigned comparisons=0;
    const auto support=r::detail::acf_support(cache,0.f,[&](const r::LagEvidence& lag){++comparisons;return lag.bpm-120.;});
    assert(support==1.f && support==full_acf_support(cache,.5));
    assert(1<comparisons && comparisons<cache.size());
    std::cout<<"ACF occupied candidate comparisons="<<comparisons<<" full="<<cache.size()<<'\n';

    engine.reset();
    r::Candidate after_reset;after_reset.period_s=.5;
    engine.candidate_support(after_reset,3.5,true);
    assert(engine.acf.count==0 && after_reset.acf==0);
}
struct OnsetResetFixture:ConditionalRefinementRankFixture {
    std::uint64_t stage_base=0;
    unsigned stage_calls=0;
    explicit OnsetResetFixture(const r::TimingPreparation& preparation):ConditionalRefinementRankFixture(preparation) {
        engine->mode=r::TempoRefinementMode::RefineWhenNeeded;
        assert(engine->onsets.prepare(dsp_kernels::OnsetConfig{}));
        assert(engine->onset_fusion.prepare(1,.03));
    }
    r::PublicationPatch step(const r::Frame& frame,bool reset_every_explicit=false) {
        const auto source_ns=UINT64_C(1000000000)+100000000*frame.sequence;
        const r::AnalysisTimingInput input{{41,frame.sequence+7,frame.sample_index+1,source_ns,127,0,23},
            {source_ns+1000000,7,0},bool(frame.accents)};
        stage_base=source_ns+2000000;stage_calls=0;
        r::CompletionPort port{[](void* user,r::StreamingStage,std::uint64_t) noexcept -> r::StageReceipt {
            auto& fixture=*static_cast<OnsetResetFixture*>(user);
            return {fixture.stage_base+1000*++fixture.stage_calls,7,0};
        },this};
        assert(timing().begin(input,port));
        // Recreate the prior unconditional cleanup before processing explicit data.
        if(reset_every_explicit && frame.accents && !frame.saturated){
            engine->onsets.reset();engine->onset_fusion.reset();
        }
        engine->process(frame);timing().completion={};
        r::PublicationPatch patch;
        assert(r::detail::publication_patch(*engine,{41,frame.sequence+1000,timing().analysis_version,frame.profile,15,
            {stage_base+1000000,17,7,0},r::PublicationBoundary::OwnerCohortLinearization},patch));
        return patch;
    }
};
void assert_same_observer_timing(const OnsetResetFixture& a,const OnsetResetFixture& b) {
    assert(a.stage_calls==b.stage_calls);
    assert(a.timing().birth_ordinal==b.timing().birth_ordinal && a.timing().failure==b.timing().failure);
    for(std::size_t i=0;i<a.timing().stages.size();++i){
        const auto& left=a.timing().stages[i];const auto& right=b.timing().stages[i];
        assert(std::tie(left.ns,left.flags,left.reason)==std::tie(right.ns,right.flags,right.reason));
    }
    for(std::size_t i=0;i<a.timing().leaves.size();++i)
        assert(lineage_fields(a.timing().leaves[i])==lineage_fields(b.timing().leaves[i]));
    for(std::size_t i=0;i<a.timing().proofs.size();++i)
        assert_same_proof(a.timing().proofs[i],b.timing().proofs[i]);
}
void assert_onset_transition(const OnsetResetFixture& fixture,unsigned index) {
    const auto& engine=*fixture.engine;const auto& out=engine.out;
    if(index==3 || index==11)assert(engine.onset_observer_dirty && out.onset_channels[0].pending_t_obs);
    if(index==4 || index==9 || index==12)assert(!engine.onset_observer_dirty && !out.onset_channel_count);
    if(index==6)assert(!out.event_count && !out.onset_channels[0].pending_t_obs);
    if(index==8)assert(out.event_count==1 && out.events[0].observation.t_obs==7./60.);
    if(index==9)assert(out.reset==r::Reset::Saturated);
    if(index==12)assert(out.reset==r::Reset::Gap);
    if(index==13)assert(out.reset==r::Reset::Profile);
    if(index==14)assert(out.reset==r::Reset::Epoch);
}
void explicit_observer_resets_match_the_unconditional_path() {
    const auto preparation=corrected_timing(std::make_shared<ControlledClock>());
    OnsetResetFixture reference(preparation),optimized(preparation);
    std::array<float,64> values{};std::array<r::Accent,1> accents{};
    r::Frame frame;frame.features=std::span<const float>{values};frame.sample_rate_hz=32768;
    assert(!optimized.engine->onset_observer_dirty);
    unsigned explicit_frames=0,explicit_cleanup=0,heavy_frames=0;
    for(unsigned i=0;i<120;++i){
        frame.sequence=i;frame.t_obs=double(i)/60.;frame.sample_index=std::uint64_t(std::llround(frame.t_obs*32768));
        frame.support_bounds=signal_contracts::TimeBounds{frame.t_obs,frame.t_obs};
        frame.saturated=i==9;frame.discontinuity=i==12;frame.epoch=i>=14;frame.profile=i<13?11:12;
        const bool built_in=i==2 || i==3 || (i>=6 && i<=8) || i==10 || i==11;
        values.fill(i==3 || i==7 || i==11 || i%20==0?.8f:0.f);
        accents[0]={frame.t_obs,.9f,r::Kind::Bass,11,1,frame.t_obs};
        frame.accents=std::span<const r::Accent>{accents}.first(i==5 || (i>=15 && i%15==0)?1:0);
        if(built_in)frame.accents.reset();
        explicit_frames+=bool(frame.accents) && !frame.saturated;
        const bool was_dirty=optimized.engine->onset_observer_dirty;
        const auto actual_patch=optimized.step(frame),expected_patch=reference.step(frame,true);
        const auto& actual=optimized.engine->out;
        explicit_cleanup+=was_dirty && frame.accents && actual.reset==r::Reset::None;
        heavy_frames+=actual.heavy_executed;
        assert_same_raw(actual,reference.engine->out);assert_same_patch(actual_patch,expected_patch);
        assert_same_observer_timing(optimized,reference);assert_onset_transition(optimized,i);
    }
    assert(explicit_frames==112 && explicit_cleanup==1 && heavy_frames>0);
}
bool builtin_observation(CorrectedFixture& fixture,unsigned index,float value) {
    fixture.observe(index);fixture.frame.accents.reset();fixture.features.fill(value);
    return fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port).accepted;
}
void explicit_observer_reset_preserves_cold_copy_and_refusal() {
    const auto clock=std::make_shared<ControlledClock>();
    CorrectedFixture source(clock),dirty_copy(clock),clean_copy(clock);
    assert(builtin_observation(source,0,0.f) && builtin_observation(source,1,.8f));
    assert(source.analyzer.output().onset_channels[0].pending_t_obs);
    assert(dirty_copy.analyzer.copy_state_from(source.analyzer));
    source.observe(2);source.features[0]=-1.f;
    assert(source.frame.accents && source.frame.accents->empty());
    assert(!source.analyzer.analyze_observation(source.frame,source.input,source.port).accepted);
    assert_same_raw(source.analyzer.output(),dirty_copy.analyzer.output());
    assert(source.step(2).accepted && dirty_copy.step(2).accepted);
    assert_same_raw(source.analyzer.output(),dirty_copy.analyzer.output());
    assert(clean_copy.analyzer.copy_state_from(source.analyzer));
    assert(builtin_observation(source,3,0.f) && builtin_observation(dirty_copy,3,0.f) && builtin_observation(clean_copy,3,0.f));
    assert(!source.analyzer.output().event_count && source.analyzer.output().onset_channel_count==1);
    assert(!source.analyzer.output().onset_channels[0].pending_t_obs);
    assert_same_raw(source.analyzer.output(),dirty_copy.analyzer.output());
    assert_same_raw(source.analyzer.output(),clean_copy.analyzer.output());
}
void assert_same_conditional_refinement_rank(const ConditionalRefinementRankFixture& a,const ConditionalRefinementRankFixture& b) {
    assert_same_raw(a.engine->out,b.engine->out);
    assert(a.engine->candidate_families==b.engine->candidate_families);
    assert(a.engine->out.candidate_count>0);
    for(std::size_t i=0;i<a.engine->out.candidate_count;++i){
        const auto id=a.engine->candidate_families[i];
        assert(a.engine->families.values[id].period.signed_seconds==b.engine->families.values[id].period.signed_seconds);
    }
    assert(a.timing().birth_ordinal==b.timing().birth_ordinal && a.timing().rank_birth_begin==b.timing().rank_birth_begin);
    assert_same_proof(a.timing().rank_dependencies,b.timing().rank_dependencies);
    assert_same_proof(a.timing().acf(),b.timing().acf());
}
void gated_reused_rank_matches_fresh_rank_under_same_receipts() {
    const auto clock=std::make_shared<ControlledClock>();
    for(const bool cache_expires_first:{false,true}){
        auto preparation=corrected_timing(clock);
        preparation.policy.leases[2]=cache_expires_first?.1:3.;preparation.policy.leases[3]=.1;
        const r::StageReceipt preliminary{4400000000,7,0};
        for(const auto final:{r::StageReceipt{4500000000,7,0},r::StageReceipt{4500000000,3,0},r::StageReceipt{}}){
            ConditionalRefinementRankFixture reference(preparation),reused(preparation);
            reference.seed_rank();reused.seed_rank();
            reference.rank();reference.timing().finish_rank(preliminary);reference.rank();
            reused.rank();reused.timing().reuse_rank_inputs();
            const auto expected=reference.timing().finish_rank(final),actual=reused.timing().finish_rank(final);
            assert_same_conditional_refinement_rank(reference,reused);assert_same_proof(expected,actual);
            if(cache_expires_first)assert(actual.expiry.witness_id==7 && actual.expiry.witness_version==17);
            else if(final.flags==7)assert(actual.expiry.witness_id>reused.timing().rank_birth_begin);
            else assert(actual.expiry.presence==0);
        }
    }
}
void gated_failed_attempt_clears_the_cache_and_ranks_without_it() {
    const auto clock=std::make_shared<ControlledClock>();auto preparation=corrected_timing(clock);
    ConditionalRefinementRankFixture fixture(preparation);fixture.seed_rank();auto& engine=*fixture.engine;
    engine.cfg.refinement_gap_frames=1;engine.cfg.score_threshold=2;
    for(unsigned i=0;i<engine.cfg.acf_min_frames;++i)engine.flux.push(i%30==0?1.f:0.f);
    assert(engine.calculate_acf(engine.cfg.acf_min_frames) && engine.acf.count);
    engine.flux[0]=std::numeric_limits<float>::quiet_NaN(); // Fault in private scratch, never a valid input frame.
    std::array<float,64> values{};r::Frame frame;
    frame.features=std::span<const float>(values);frame.accents=std::span<const r::Accent>{};
    frame.sequence=210;frame.t_obs=3.5;frame.sample_rate_hz=32768;
    std::array<unsigned,2> samples{};
    fixture.timing().completion={[](void* user,r::StreamingStage stage,std::uint64_t) noexcept -> r::StageReceipt {
        auto& calls=*static_cast<std::array<unsigned,2>*>(user);
        calls[1]+=stage==r::StreamingStage::CachedAcf;
        return {UINT64_C(4000000000)+1000*++calls[0],7,0};
    },&samples};
    engine.process(frame);
    assert(samples[1]==1 && engine.out.schedule==r::Schedule::RefineWhenNeeded && !engine.out.heavy_executed && engine.out.possible_cost_units);
    assert(!engine.last_heavy_obs && !engine.last_heavy_seq && !engine.acf.count && !engine.lag_count && !engine.centered_count);
    assert(fixture.timing().acf().reason==std::uint32_t(r::TemporalReason::DependencyUnavailable));
    assert(engine.out.candidate_count && !engine.out.periodicity);
    for(const auto& candidate:std::span(engine.out.candidates).first(engine.out.candidate_count))assert(candidate.acf==0);
}
std::array<std::size_t,2> clock_callbacks(const CorrectedFixture& a,const CorrectedFixture& b) {
    return {a.clock->samples.load(std::memory_order_relaxed),b.clock->samples.load(std::memory_order_relaxed)};
}
void assert_pure_publications(CorrectedFixture& fixture,CorrectedFixture& control,unsigned index) {
    const auto before=fixture.analyzer.output();const auto version=fixture.analyzer.analysis_version();
    const auto calls=fixture.probe.calls,control_calls=control.probe.calls;
    const auto clock_calls=clock_callbacks(fixture,control);
    r::PublicationPatch early,late,reference;
    const auto first=publication_input(fixture,index,1000000),second=publication_input(fixture,index,50000000);
    allocations=0;observe_allocations=true;
    const bool early_ok=fixture.analyzer.publication(first,early),late_ok=fixture.analyzer.publication(second,late),
        reference_ok=control.analyzer.publication(second,reference);
    observe_allocations=false;
    assert(early_ok && late_ok && reference_ok && allocations==0);
    assert(fixture.probe.calls==calls && fixture.analyzer.analysis_version()==version);
    assert(control.probe.calls==control_calls);
    assert(clock_callbacks(fixture,control)==clock_calls);
    assert(early.diagnostics[24]==first.publication.ns && late.diagnostics[24]==second.publication.ns);
    assert(early.diagnostics[16]==first.producer_invocation && early.diagnostics[17]==version);
    assert_same_patch(late,reference);
    assert_same_raw(before,fixture.analyzer.output());
}
void aligned_allocations_are_observed() {
    allocations=0;observe_allocations=true;
    auto* scalar=::operator new(1,std::align_val_t{64});
    auto* array=::operator new[](65,std::align_val_t{64});
    observe_allocations=false;
    ::operator delete(scalar,std::align_val_t{64});::operator delete[](array,std::align_val_t{64});
    assert(allocations==2);
}
void advance_same_observations(CorrectedFixture& published,CorrectedFixture& control,CorrectedFixture& view_control,unsigned index) {
    const auto a=published.step(index),b=control.step(index),c=view_control.step(index);
    assert(a.accepted && b.accepted && c.accepted);
    assert(a.analysis_version==index+1 && b.analysis_version==index+1 && c.analysis_version==index+1);
    assert(published.probe.calls>0 && published.probe.calls==control.probe.calls && published.probe.calls==view_control.probe.calls);
    assert(published.probe.stages==control.probe.stages && published.probe.stages==view_control.probe.stages);
}
void corrected_publication_is_raw_state_invariant() {
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture published(clock),control(clock),view_control(clock);
    bool events=false,candidates=false,heavy=false;
    for(unsigned i=0;i<360;++i){
        advance_same_observations(published,control,view_control,i);
        assert_same_raw(published.analyzer.output(),control.analyzer.output());
        assert_same_raw(published.analyzer.output(),view_control.analyzer.output());
        events=events || published.analyzer.output().event_count>0;
        candidates=candidates || published.analyzer.output().candidate_count>0;
        heavy=heavy || published.analyzer.output().heavy_executed;
        // Only view_control is queried. The continuation control never calls G.
        assert_pure_publications(published,view_control,i);
        assert_same_raw(published.analyzer.output(),control.analyzer.output());
        assert_same_raw(view_control.analyzer.output(),control.analyzer.output());
    }
    assert(events && candidates && heavy);
    assert_clipping_statistics(published.analyzer,0,0,.8f);assert_clipping_statistics(control.analyzer,0,0,.8f);
    advance_same_observations(published,control,view_control,360);
    assert_same_raw(published.analyzer.output(),control.analyzer.output());
    assert_same_raw(view_control.analyzer.output(),control.analyzer.output());
}
void corrected_refusal_clears_acceptance_and_preserves_continuation() {
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture tested(clock),control(clock);
    assert(tested.step(0).accepted && control.step(0).accepted);
    const auto before=tested.analyzer.output();const auto version=tested.analyzer.analysis_version();
    tested.observe(1);tested.features[0]=-1;tested.receipt={true,99,r::TimingDisposition::AcceptedPending};
    const auto refused=tested.analyzer.analyze_observation(tested.frame,tested.input,tested.port);
    assert(!refused.accepted && refused.analysis_version==0);
    assert(refused.timing_disposition==r::TimingDisposition::RefusedBeforeUpdate);
    assert(!tested.receipt.accepted && tested.receipt.analysis_version==0);
    assert(tested.receipt.timing_disposition==r::TimingDisposition::RefusedBeforeUpdate);
    assert(tested.probe.calls==0 && tested.analyzer.analysis_version()==version);
    assert_same_raw(before,tested.analyzer.output());
    assert(tested.step(1).accepted && control.step(1).accepted);
    assert_same_raw(tested.analyzer.output(),control.analyzer.output());
}
void corrected_missing_completion_keeps_accepted_raw() {
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture fixture(clock);
    fixture.probe.unavailable=true;
    const auto accepted=fixture.step(0);
    assert(accepted.accepted && accepted.analysis_version==1 && fixture.receipt.accepted);
    assert(fixture.probe.calls>0 && fixture.analyzer.output().history_frames==1);
    const auto before=fixture.analyzer.output();const auto calls=fixture.probe.calls;
    r::PublicationPatch patch;
    assert(fixture.analyzer.publication(publication_input(fixture,0,1000000),patch));
    assert(!patch.available && fixture.analyzer.analysis_version()==1 && fixture.probe.calls==calls);
    assert_same_raw(before,fixture.analyzer.output());
    fixture.probe.unavailable=false;
    assert(fixture.step(1).accepted && fixture.analyzer.analysis_version()==2);
}
constexpr dsp_kernels::OverlapEnergyPolicy rhythm_overlap_policy{1e-18f,-1.f,0.f,1.f,true};
unsigned compare_streaming_acf(const CorrectedFixture& fixture) {
    const auto view=fixture.analyzer.analysis();
    const auto& output=fixture.analyzer.output();
    assert(!view.centered_flux.empty() && !view.lag_scores.empty());
    std::array<float,512> storage{};const auto expected=std::span(storage).first(view.lag_scores.size());
    assert(dsp_kernels::overlap_energy_autocorrelation(view.centered_flux,view.first_lag,expected,rhythm_overlap_policy));
    unsigned pair_count=0;std::size_t next_evidence=0;
    for(std::size_t i=0;i<expected.size();++i){
        const auto lag=view.first_lag+i;
        assert(std::bit_cast<std::uint32_t>(view.lag_scores[i])==std::bit_cast<std::uint32_t>(expected[i]));
        pair_count+=unsigned(view.centered_flux.size()-lag);
        if(expected[i]>=0){
            assert(next_evidence<view.lag_evidence.size());
            const auto& evidence=view.lag_evidence[next_evidence++];
            assert(evidence.lag==lag && std::bit_cast<std::uint32_t>(evidence.score)==std::bit_cast<std::uint32_t>(expected[i]));
        }
    }
    assert(next_evidence==view.lag_evidence.size());
    assert(output.cost_units==pair_count && output.possible_cost_units==pair_count && output.last_acf_t_obs==fixture.frame.t_obs);
    assert(fixture.probe.stages[unsigned(r::StreamingStage::CachedAcf)-2]==1);
    return dsp_kernels::detail::exact_overlap_energy_prefix?pair_count-unsigned(view.centered_flux.size()-view.first_lag):0;
}
void streaming_acf_reuses_exact_right_energy() {
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture fixture(clock,.05,{},r::TempoRefinementMode::RefineWhenNeeded);
    unsigned saved=0;bool occupied=false,quiet=false;
    for(unsigned i=0;i<320;++i){
        fixture.observe(i);
        fixture.frame.accents=std::span<const r::Accent>{};
        fixture.frame.discontinuity=i==160;
        fixture.features.fill(i<160?float((i*i+17*i)%251)/250.f:0.f);
        assert(fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port).accepted);
        const auto view=fixture.analyzer.analysis();
        if(i==160)assert(fixture.analyzer.output().reset==r::Reset::Gap && view.lag_scores.empty());
        if(!fixture.analyzer.output().heavy_executed)continue;
        const auto removed=compare_streaming_acf(fixture);
        if(view.centered_flux.size()!=128)continue;
        assert(view.first_lag==20 && view.lag_scores.size()==41 && fixture.analyzer.output().cost_units==3608);
        if(i<160){occupied|=!view.lag_evidence.empty();saved=removed;}
        else quiet|=std::all_of(view.lag_scores.begin(),view.lag_scores.end(),[](float score){return score==-1.f;});
    }
    assert(occupied && quiet && saved==(dsp_kernels::detail::exact_overlap_energy_prefix?3500U:0U));
    std::cout<<"Native Uniform ACF right-energy terms removed per occupied128/20..60 row="<<saved<<'\n';
}
void streaming_acf_preserves_single_overlap_and_refusals() {
    std::array<float,4> values{-0.f,.5f,-.5f,+0.f};std::array<float,2> actual{42.f,42.f},expected=actual;
    const auto native=dsp_kernels::detail::overlap_energy_autocorrelation_prefix;
    assert(native(values,2,std::span(actual).first(1),rhythm_overlap_policy));
    assert(dsp_kernels::overlap_energy_autocorrelation(values,2,std::span(expected).first(1),rhythm_overlap_policy));
    assert(std::bit_cast<std::uint32_t>(actual[0])==std::bit_cast<std::uint32_t>(expected[0]) && actual[1]==42.f);
    actual.fill(42.f);values[3]=std::numeric_limits<float>::quiet_NaN();
    assert(!native(values,1,actual,rhythm_overlap_policy) && actual[0]==42.f && actual[1]==42.f);
    values.fill(std::numeric_limits<float>::max());
    assert(!native(values,1,actual,rhythm_overlap_policy)); // Failed Native attempts expose no lag scores.
}
void assert_copy_refused(CorrectedFixture& target,const CorrectedFixture& source) {
    const auto before=target.analyzer.output();const auto version=target.analyzer.analysis_version();
    assert(!target.analyzer.copy_state_from(source.analyzer));
    assert(target.analyzer.analysis_version()==version);
    assert_same_raw(before,target.analyzer.output());
}
void corrected_copy_requires_fresh_pinned_target() {
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture source(clock),fresh(clock);
    for(unsigned i=0;i<120;++i)assert(source.step(i).accepted);
    fresh.analyzer.reset();assert(fresh.analyzer.copy_state_from(source.analyzer));
    assert(fresh.analyzer.analysis_version()==source.analyzer.analysis_version());
    assert_same_raw(fresh.analyzer.output(),source.analyzer.output());
    const auto source_before=source.analyzer.output();const auto source_version=source.analyzer.analysis_version();
    assert(fresh.step(120).accepted);
    assert_same_raw(source_before,source.analyzer.output());assert(source.analyzer.analysis_version()==source_version);
    assert(source.step(120).accepted);
    assert(fresh.analyzer.analysis_version()==121 && source.analyzer.analysis_version()==121);
    assert_same_raw(fresh.analyzer.output(),source.analyzer.output());
    CorrectedFixture processed(clock),processed_control(clock);assert(processed.step(0).accepted && processed_control.step(0).accepted);
    assert_copy_refused(processed,source);assert_same_raw(processed.analyzer.output(),processed_control.analyzer.output());
    processed.analyzer.reset();processed_control.analyzer.reset();assert_copy_refused(processed,source);
    assert(processed.step(1).accepted && processed_control.step(1).accepted);
    assert_same_raw(processed.analyzer.output(),processed_control.analyzer.output());
    assert_copy_refused(processed,source);assert(processed.step(2).accepted && processed_control.step(2).accepted);
    assert_same_raw(processed.analyzer.output(),processed_control.analyzer.output());
    CorrectedFixture other_owner(std::make_shared<ControlledClock>()),other_policy(clock,.06);
    assert_copy_refused(other_owner,source);assert_copy_refused(other_policy,source);
}
r::Config uniform_refinement_config(unsigned period) {
    r::Config result;result.refinement_period_frames=period;result.refinement_gap_frames=1;return result;
}
r::AnalysisAcceptance uniform_observation(CorrectedFixture& fixture,unsigned index,std::optional<unsigned> budget={}) {
    fixture.observe(index);fixture.features.fill(0);
    fixture.frame.accents=std::span<const r::Accent>{};fixture.frame.budget_ops=budget;
    return fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port);
}
void warm_uniform_observations(CorrectedFixture& fixture,unsigned count) {
    for(unsigned i=0;i<count;++i)assert(uniform_observation(fixture,i).accepted);
}
void assert_refinement_gate(const r::Output& output,bool permitted) {
    assert(output.possible_cost_units>0);
    assert(output.heavy_executed==permitted);
    assert(output.schedule==(permitted?r::Schedule::RefineWhenNeeded:r::Schedule::Budget));
}
void uniform_refinement_configuration_and_diagnostic_scope() {
    r::Analyzer analyzer;auto config=uniform_refinement_config(0);
    assert(!analyzer.prepare(config,r::TempoRefinementMode::PreliminaryOnly));assert(!analyzer.prepare(config,r::TempoRefinementMode::RefineWhenReady));
    assert(!analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded));config.refinement_period_frames=3;
    assert(!analyzer.prepare(config,r::TempoRefinementMode::PreliminaryOnly));assert(!analyzer.prepare(config,r::TempoRefinementMode::RefineWhenReady));
    assert(analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded));
    Fixture diagnostic(config);diagnostic.features.fill(0);
    for(unsigned i=0;i<97;++i){
        diagnostic.step(i);
        if(i>=90)assert_refinement_gate(diagnostic.analyzer.output(),i%3==0);
    }
    const auto clock=std::make_shared<ControlledClock>();CorrectedFixture corrected(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(corrected,91);const auto raw=corrected.analyzer.output();
    const auto version=corrected.analyzer.analysis_version();config.refinement_period_frames=0;
    assert(!corrected.analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded,corrected_timing(clock)));
    assert(corrected.analyzer.analysis_version()==version);assert_same_raw(raw,corrected.analyzer.output());
    assert(uniform_observation(corrected,91).accepted);assert_refinement_gate(corrected.analyzer.output(),false);
}
void uniform_refinement_q1_matches_explicit_original_budget_prefix() {
    const auto clock=std::make_shared<ControlledClock>();r::Config config;
    CorrectedFixture periodic(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded),explicit_budget(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    bool events=false,candidates=false;
    for(unsigned i=0;i<360;++i){
        periodic.observe(i);explicit_budget.observe(i);explicit_budget.frame.budget_ops=config.default_budget_ops;
        assert(periodic.analyzer.analyze_observation(periodic.frame,periodic.input,periodic.port).accepted);
        assert(explicit_budget.analyzer.analyze_observation(explicit_budget.frame,explicit_budget.input,explicit_budget.port).accepted);
        assert_same_raw(periodic.analyzer.output(),explicit_budget.analyzer.output());
        assert(periodic.probe.stages==explicit_budget.probe.stages);
        events=events || periodic.analyzer.output().event_count>0;candidates=candidates || periodic.analyzer.output().candidate_count>0;
    }
    assert(events && candidates);
    assert(periodic.analyzer.analysis_version()==360 && explicit_budget.analyzer.analysis_version()==360);
    periodic.observe(360);explicit_budget.observe(360);explicit_budget.frame.budget_ops=config.default_budget_ops;
    assert(periodic.analyzer.analyze_observation(periodic.frame,periodic.input,periodic.port).accepted);
    assert(explicit_budget.analyzer.analyze_observation(explicit_budget.frame,explicit_budget.input,explicit_budget.port).accepted);
    assert_same_raw(periodic.analyzer.output(),explicit_budget.analyzer.output());
}
void uniform_refinement_phase_and_explicit_budget_precedence() {
    const auto clock=std::make_shared<ControlledClock>();const auto config=uniform_refinement_config(3);
    CorrectedFixture fixture(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);warm_uniform_observations(fixture,90);
    allocations=0;observe_allocations=true;
    assert(uniform_observation(fixture,90,0).accepted);assert_refinement_gate(fixture.analyzer.output(),false);
    assert(uniform_observation(fixture,91,config.default_budget_ops).accepted);assert_refinement_gate(fixture.analyzer.output(),true);
    assert(uniform_observation(fixture,92).accepted);assert_refinement_gate(fixture.analyzer.output(),false);
    assert(uniform_observation(fixture,93).accepted);assert_refinement_gate(fixture.analyzer.output(),true);
    assert(uniform_observation(fixture,94).accepted);assert_refinement_gate(fixture.analyzer.output(),false);
    observe_allocations=false;assert(allocations==0 && fixture.analyzer.analysis_version()==95);
}
void uniform_refinement_publication_refusal_and_no_delivery_prefix() {
    const auto clock=std::make_shared<ControlledClock>();const auto config=uniform_refinement_config(3);
    CorrectedFixture fixture(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);warm_uniform_observations(fixture,91);
    const auto raw=fixture.analyzer.output();const auto calls=fixture.probe.calls;
    r::PublicationPatch patch;
    assert(fixture.analyzer.publication(publication_input(fixture,90,1000000),patch));
    assert(fixture.analyzer.publication(publication_input(fixture,90,2000000),patch));
    assert(fixture.analyzer.analysis_version()==91 && fixture.probe.calls==calls);assert_same_raw(raw,fixture.analyzer.output());
    for(unsigned i=91;i<94;++i){assert(uniform_observation(fixture,i).accepted);assert_refinement_gate(fixture.analyzer.output(),i%3==0);}
    fixture.frame.t_obs=std::numeric_limits<double>::quiet_NaN();
    assert(!fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port).accepted);
    assert(!fixture.receipt.accepted && fixture.analyzer.analysis_version()==94);
    for(unsigned i=94;i<96;++i){assert(uniform_observation(fixture,i).accepted);assert_refinement_gate(fixture.analyzer.output(),false);}
    fixture.probe.unavailable=true;assert(uniform_observation(fixture,96).accepted);
    assert_refinement_gate(fixture.analyzer.output(),true);assert(fixture.probe.calls>0);
    const auto accepted_raw=fixture.analyzer.output();const auto accepted_calls=fixture.probe.calls;
    assert(fixture.analyzer.publication(publication_input(fixture,96,1000000),patch));
    assert(!patch.available && fixture.analyzer.analysis_version()==97 && fixture.probe.calls==accepted_calls);
    assert_same_raw(accepted_raw,fixture.analyzer.output());fixture.probe.unavailable=false;
    for(unsigned i=97;i<100;++i){assert(uniform_observation(fixture,i).accepted);assert_refinement_gate(fixture.analyzer.output(),i%3==0);}
}
void uniform_refinement_copy_and_reset_preserve_phase_contract() {
    const auto clock=std::make_shared<ControlledClock>();const auto config=uniform_refinement_config(3);
    CorrectedFixture source(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded),copied(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(source,92);assert(copied.analyzer.copy_state_from(source.analyzer));
    for(unsigned i=92;i<95;++i){
        assert(uniform_observation(source,i).accepted && uniform_observation(copied,i).accepted);
        assert_refinement_gate(source.analyzer.output(),i%3==0);assert_same_raw(source.analyzer.output(),copied.analyzer.output());
    }
    const auto version=copied.analyzer.analysis_version();copied.analyzer.reset();
    assert(copied.analyzer.analysis_version()==version);
    for(unsigned i=200;i<290;++i)assert(uniform_observation(copied,i).accepted);
    assert(uniform_observation(copied,290).accepted);assert_refinement_gate(copied.analyzer.output(),true);
    assert(copied.analyzer.analysis_version()==version+91);
}

r::Config adaptive_refinement_config(unsigned maximum=8,unsigned stable=1) {
    auto config=uniform_refinement_config(1);
    config.adaptive_refinement=r::AdaptiveRefinement{maximum,stable};return config;
}
void assert_published_refinement_cost(CorrectedFixture& fixture,unsigned index,unsigned possible,r::Schedule schedule) {
    const auto& raw=fixture.analyzer.output();
    const bool executed=schedule==r::Schedule::RefineWhenNeeded;
    const auto charge=executed?possible:0;
    assert(raw.possible_cost_units==possible && raw.cost_units==charge && raw.heavy_executed==executed && raw.schedule==schedule);
    assert(fixture.probe.stages[unsigned(r::StreamingStage::CachedAcf)-2]==unsigned(executed));
    assert(fixture.analyzer.analysis().acf_t_obs==(executed?std::optional{fixture.frame.t_obs}:std::nullopt));
    r::PublicationPatch patch;
    assert(fixture.analyzer.publication(publication_input(fixture,index,10000000),patch) && patch.available);
    assert(patch.diagnostics[2]==charge && patch.diagnostics[3]==possible);
    assert(patch.diagnostics[6]==unsigned(executed) && patch.diagnostics[7]==unsigned(schedule));
}
void adaptive_refinement_cost_preserves_exact_lag_range() {
    const auto clock=std::make_shared<ControlledClock>();
    // At L128 these admitted ranges have zero, one (lag 30), and 41 (20…60) overlaps.
    struct Case {float min,max;unsigned cost;};
    constexpr std::array ranges{Case{121,122,0},Case{119,121,98},Case{60,180,3608}};
    for(const auto& item:ranges){
        auto config=adaptive_refinement_config();
        config.min_bpm=item.min;config.max_bpm=item.max;
        CorrectedFixture fixture(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
        for(unsigned i=0;i<128;++i)assert(uniform_observation(fixture,i,0).accepted);
        assert(uniform_observation(fixture,128,item.cost?item.cost-1:0).accepted);
        assert_published_refinement_cost(fixture,128,item.cost,item.cost?r::Schedule::Budget:r::Schedule::History);
        assert(uniform_observation(fixture,129,item.cost).accepted);
        assert_published_refinement_cost(fixture,129,item.cost,item.cost?r::Schedule::RefineWhenNeeded:r::Schedule::History);
    }
}
void adaptive_refinement_requires_explicit_causal_policy() {
    const auto clock=std::make_shared<ControlledClock>();
    auto config=adaptive_refinement_config();
    Fixture legacy(uniform_refinement_config(1));legacy.step(0);
    const auto before=legacy.analyzer.output();
    assert(!legacy.analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded));
    assert_same_raw(before,legacy.analyzer.output());
    legacy.step(1);assert(legacy.analyzer.output().history_frames==2);
    CorrectedFixture accepted(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    assert(uniform_observation(accepted,0).accepted);
    for(const auto invalid:{adaptive_refinement_config(0),adaptive_refinement_config(3),
                            adaptive_refinement_config(16),adaptive_refinement_config(8,0)})
        assert(!accepted.analyzer.prepare(invalid,r::TempoRefinementMode::RefineWhenNeeded,corrected_timing(clock)));
    assert(!accepted.analyzer.prepare(config,r::TempoRefinementMode::PreliminaryOnly,corrected_timing(clock)));
    assert(!accepted.analyzer.prepare(config,r::TempoRefinementMode::RefineWhenReady,corrected_timing(clock)));
    config.refinement_period_frames=2;
    assert(!accepted.analyzer.prepare(config,r::TempoRefinementMode::RefineWhenNeeded,corrected_timing(clock)));
    assert(accepted.analyzer.analysis_version()==1 && accepted.analyzer.output().history_frames==1);
    assert(uniform_observation(accepted,1).accepted && accepted.analyzer.analysis_version()==2);
}
void adaptive_refinement_actually_skips_uniform_eligible_work() {
    const auto clock=std::make_shared<ControlledClock>();
    CorrectedFixture adaptive(clock,.05,adaptive_refinement_config(),r::TempoRefinementMode::RefineWhenNeeded);
    CorrectedFixture uniform(clock,.05,uniform_refinement_config(1),r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(adaptive,90);warm_uniform_observations(uniform,90);
    allocations=0;observe_allocations=true;
    for(unsigned i=90;i<111;++i){
        assert(uniform_observation(adaptive,i).accepted && uniform_observation(uniform,i).accepted);
        const bool heavy=i<94 || i==101 || i==109;
        assert_refinement_gate(adaptive.analyzer.output(),heavy);
        assert_refinement_gate(uniform.analyzer.output(),true);
        assert(adaptive.analyzer.analysis().acf_t_obs && adaptive.analyzer.analysis().lag_evidence.empty());
        assert(adaptive.probe.stages[unsigned(r::StreamingStage::CachedAcf)-2]==unsigned(heavy));
    }
    observe_allocations=false;assert(allocations==0);
}
struct AdaptiveOverride {
    bool activity,event,heavy;
    std::optional<unsigned> budget;
};
void check_adaptive_override(const AdaptiveOverride& test,const std::shared_ptr<ControlledClock>& clock) {
    CorrectedFixture fixture(clock,.05,adaptive_refinement_config(),r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(fixture,94);fixture.observe(94);
    fixture.features.fill(test.activity?.125f:0.f);
    fixture.frame.accents=std::span<const r::Accent>{fixture.accents}.first(test.event?1:0);
    fixture.frame.budget_ops=test.budget;
    assert(fixture.analyzer.analyze_observation(fixture.frame,fixture.input,fixture.port).accepted);
    const auto& output=fixture.analyzer.output();
    assert((output.activity>0)==test.activity && output.event_count==std::size_t(test.event));
    assert_refinement_gate(output,test.heavy);
}
void adaptive_refinement_budget_and_novelty() {
    const auto clock=std::make_shared<ControlledClock>();
    for(const auto test:{AdaptiveOverride{false,false,false,{}},AdaptiveOverride{false,false,true,30000},
                         AdaptiveOverride{true,false,true,{}},AdaptiveOverride{true,false,false,0},
                         AdaptiveOverride{false,true,true,{}},AdaptiveOverride{false,true,false,0}})
        check_adaptive_override(test,clock);
}
void process_quiet_control(r::detail::Engine& engine,unsigned index,std::optional<unsigned> budget={}) {
    const std::array<float,64> zero{};r::Frame frame;
    frame.sequence=index;frame.sample_index=std::uint64_t(index)*600;frame.t_obs=double(index)/60;
    frame.sample_rate_hz=36000;frame.features=std::span<const float>{zero};
    frame.accents=std::span<const r::Accent>{};frame.budget_ops=budget;
    engine.process(frame);
}
void assert_adaptive_state(const r::detail::Engine& engine,unsigned period,unsigned phase,unsigned stable,bool recovering) {
    const auto& state=engine.adaptive_refinement;
    assert(state.period==period && engine.refinement_phase==phase && state.stable_frames==stable && state.recovering==recovering);
}
void adaptive_refinement_count_saturation_and_real_acf_failure() {
    auto engine=std::make_unique<r::detail::Engine>();
    engine->cfg=adaptive_refinement_config();
    for(unsigned i=0;i<90;++i)process_quiet_control(*engine,i);
    constexpr std::array<unsigned,4> periods{2,4,8,8};
    for(unsigned i=0;i<periods.size();++i){
        process_quiet_control(*engine,90+i);
        assert_refinement_gate(engine->out,true);
        assert_adaptive_state(*engine,periods[i],i==3?1:0,i==3?1:0,false);
    }
    const auto limit=std::numeric_limits<unsigned>::max();
    engine->cfg.adaptive_refinement->stable_frames=limit;engine->adaptive_refinement.stable_frames=limit;
    process_quiet_control(*engine,94);assert_refinement_gate(engine->out,false);
    assert_adaptive_state(*engine,8,2,limit,false);
    const auto poisoned=engine->flux.count-1;engine->flux[poisoned]=std::numeric_limits<float>::quiet_NaN();
    process_quiet_control(*engine,95,30000);
    assert(engine->out.possible_cost_units && engine->out.schedule==r::Schedule::RefineWhenNeeded && !engine->out.heavy_executed);
    assert(!engine->last_heavy_obs && !engine->last_heavy_seq && !engine->acf.count);
    assert_adaptive_state(*engine,1,0,0,true);
    engine->flux[poisoned]=0;
    process_quiet_control(*engine,96);assert_refinement_gate(engine->out,true);
    assert_adaptive_state(*engine,1,0,1,false);
    engine->primary_conflict=0.;
    process_quiet_control(*engine,97);assert_refinement_gate(engine->out,true);
    assert(engine->out.pending_primary_since==0. && engine->last_heavy_obs.has_value());
    assert_adaptive_state(*engine,1,0,0,true);
}
void adaptive_refinement_q1_preserves_raw_action_clocks_and_prefix() {
    const auto clock=std::make_shared<ControlledClock>();
    const auto config=adaptive_refinement_config(1);
    CorrectedFixture adaptive(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded),fork(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    CorrectedFixture uniform(clock,.05,uniform_refinement_config(1),r::TempoRefinementMode::RefineWhenNeeded);
    bool heavy=false,events=false;
    for(unsigned i=0;i<360;++i){
        const auto first=clock->samples.load();
        assert(uniform.step(i).accepted);
        const auto before=clock->samples.load();
        assert(adaptive.step(i).accepted);
        assert(clock->samples.load()-before==before-first);
        assert(fork.step(i).accepted);
        assert(adaptive.probe.stages==uniform.probe.stages && adaptive.probe.stages==fork.probe.stages);
        const auto& output=adaptive.analyzer.output();
        assert_same_raw(output,uniform.analyzer.output());assert_same_raw(output,fork.analyzer.output());
        assert_pure_publications(adaptive,uniform,i);
        heavy=heavy || output.heavy_executed;events=events || output.event_count>0;
    }
    assert(heavy && events);
    const auto prefix=adaptive.analyzer.output();
    assert(uniform_observation(fork,360).accepted);
    assert_same_raw(adaptive.analyzer.output(),prefix);assert_same_raw(uniform.analyzer.output(),prefix);
    assert(adaptive.step(360).accepted && uniform.step(360).accepted);
    assert_same_raw(adaptive.analyzer.output(),uniform.analyzer.output());
    assert(adaptive.analyzer.output().event_count>fork.analyzer.output().event_count);
}
void adaptive_refinement_acceptance_owns_the_phase_once() {
    const auto clock=std::make_shared<ControlledClock>();
    CorrectedFixture source(clock,.05,adaptive_refinement_config(),r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(source,100);
    assert_pure_publications(source,source,99);
    const auto prefix=source.analyzer.output();
    source.observe(100);source.frame.t_pub=source.frame.t_obs;
    assert(!source.analyzer.analyze_observation(source.frame,source.input,source.port).accepted);
    assert(!source.receipt.accepted && source.analyzer.analysis_version()==100);
    assert_same_raw(prefix,source.analyzer.output());
    source.frame.t_pub.reset();
    source.probe.unavailable=true;assert(uniform_observation(source,100).accepted);
    assert_refinement_gate(source.analyzer.output(),false);
    const auto calls=source.probe.calls;
    for(const auto delay:{1000000U,2000000U}){
        r::PublicationPatch patch;
        assert(source.analyzer.publication(publication_input(source,100,delay),patch));
        assert(!patch.available && source.probe.calls==calls && source.analyzer.analysis_version()==101);
    }
    source.probe.unavailable=false;assert(uniform_observation(source,101).accepted);
    assert_refinement_gate(source.analyzer.output(),true);
}
void adaptive_refinement_copy_and_reset_own_the_same_phase() {
    const auto clock=std::make_shared<ControlledClock>();const auto config=adaptive_refinement_config();
    CorrectedFixture original(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded),copy(clock,.05,config,r::TempoRefinementMode::RefineWhenNeeded);
    warm_uniform_observations(original,96);
    assert(copy.analyzer.copy_state_from(original.analyzer));
    for(const auto different:{uniform_refinement_config(1),adaptive_refinement_config(4),adaptive_refinement_config(8,2)}){
        CorrectedFixture foreign(clock,.05,different,r::TempoRefinementMode::RefineWhenNeeded);
        assert_copy_refused(foreign,original);
    }
    for(unsigned i=96;i<103;++i){
        assert(uniform_observation(original,i).accepted && uniform_observation(copy,i).accepted);
        assert_same_raw(original.analyzer.output(),copy.analyzer.output());
        assert_refinement_gate(copy.analyzer.output(),i==101);
    }
    const auto version=copy.analyzer.analysis_version();copy.analyzer.reset();
    assert(copy.analyzer.analysis_version()==version);assert_copy_refused(copy,original);
    for(unsigned i=200;i<290;++i)assert(uniform_observation(copy,i).accepted);
    for(unsigned i=290;i<295;++i){
        assert(uniform_observation(copy,i).accepted);assert_refinement_gate(copy.analyzer.output(),i<294);
    }
}

// Feature-level controlled model contracts only; these tests do not process PCM
// or prove that arbitrary audio matches the caller-declared source signatures.
using ControlledFeatures=std::array<float,96>;
struct ControlledBatch {
    std::array<r::Accent,2> values{};
    std::size_t count=0;
};
dsp_kernels::ControlledAccentConfig controlled_config() {
    dsp_kernels::ControlledAccentConfig result;
    result.feature_count=96;result.route_count=2;
    result.model=dsp_kernels::ControlledAccentSourceModel::ControlledSignaturesV1;
    result.routes[0]={{0,1},r::Kind::Bass,101,1};
    result.routes[1]={{32,33},r::Kind::Hat,201,2};
    return result;
}
ControlledFeatures controlled_features(float low=.125f,float high=.25f) {
    ControlledFeatures result{};result[0]=low;result[32]=high;return result;
}
ControlledBatch controlled_snapshot(std::span<const r::Accent> values) {
    ControlledBatch result;assert(values.size()<=result.values.size());
    result.count=values.size();std::copy(values.begin(),values.end(),result.values.begin());return result;
}
void assert_controlled_batch(const ControlledBatch& expected,std::span<const r::Accent> actual) {
    assert(expected.count==actual.size());
    for(std::size_t i=0;i<actual.size();++i)assert(same_accent(expected.values[i],actual[i]));
}
dsp_kernels::OnsetConfig controlled_reference_config(const dsp_kernels::ControlledAccentConfig& config) {
    dsp_kernels::OnsetConfig result;result.feature_count=config.feature_count;result.channel_count=config.route_count;
    for(unsigned i=0;i<config.route_count;++i)result.channels[i]=config.routes[i].band;
    return result;
}
void assert_controlled_peaks(const dsp_kernels::ControlledAccentConfig& config,
    std::span<const dsp_kernels::OnsetObservation> reference,std::span<const r::Accent> actual) {
    std::size_t count=0;
    for(unsigned i=0;i<config.route_count;++i){
        if(!reference[i].peak)continue;
        assert(count<actual.size());const auto& peak=*reference[i].peak;const auto& route=config.routes[i];
        const r::Accent expected{peak.t_obs,peak.strength,route.kind,route.provenance,route.group,peak.t_support};
        assert(same_accent(expected,actual[count]));assert(!peak.t_ready);++count;
    }
    assert(count==actual.size());
}
std::array<dsp_kernels::ControlledAccentConfig,12> invalid_controlled_configs() {
    const auto good=controlled_config();std::array result{good,good,good,good,good,good,good,good,good,good,good,good};
    result[0].route_count=0;result[1].route_count=3;result[2].feature_count=0;
    result[3].routes[0].band={95,2};result[4].routes[0].band.count=0;
    result[5].model=dsp_kernels::ControlledAccentSourceModel::Disabled;
    result[6].model=static_cast<dsp_kernels::ControlledAccentSourceModel>(255);
    result[7].routes[0].kind=static_cast<r::Kind>(255);
    result[8].routes[0].provenance=0;result[9].routes[0].group=0;
    result[10].feature_count=dsp_kernels::max_onset_features+1;
    result[11].routes[1].group=result[11].routes[0].group;return result;
}
void controlled_accents_preserve_measured_peaks_and_declared_routes() {
    const auto config=controlled_config();dsp_kernels::PreparedControlledAccents mapper;
    dsp_kernels::PreparedOnsets reference;
    assert(mapper.prepare(config) && reference.prepare(controlled_reference_config(config)));
    const std::array input{controlled_features(),controlled_features(.625f,.75f),controlled_features()};
    allocations=0;observe_allocations=true;
    for(unsigned i=0;i<input.size();++i){
        assert(reference.process(input[i],double(i)/60,std::nullopt));assert(mapper.process(input[i],double(i)/60));
        assert_controlled_peaks(config,reference.output(),mapper.output());
        if(i<2)assert(mapper.output().empty());
    }
    observe_allocations=false;assert(allocations==0);
    const auto output=mapper.output();assert(output.size()==2);
    const auto masks=mapper.contributing_routes();assert(masks.size()==2 && masks[0]==1 && masks[1]==2);
    assert(output[0].t_obs==1./60 && output[1].t_obs==1./60);
    assert(output[0].t_support==2./60 && output[1].t_support==2./60);
    assert(output[0].strength>0 && output[0].strength<1 && output[0].strength!=.9f);
    assert(output[1].strength>0 && output[1].strength<1 && output[1].strength!=output[0].strength);
}
void controlled_accents_default_and_failed_prepare_preserve_context() {
    dsp_kernels::PreparedControlledAccents mapper;dsp_kernels::ControlledAccentConfig disabled;
    const std::array<float,64> disabled_input{};
    assert(mapper.prepare(disabled));assert(!mapper.process(disabled_input,0) && mapper.output().empty());
    const auto config=controlled_config();assert(mapper.prepare(config));
    assert(mapper.process(controlled_features(),0));assert(mapper.process(controlled_features(.625f,.75f),1./60));
    for(const auto& invalid:invalid_controlled_configs()){
        assert(!mapper.prepare(invalid));assert(mapper.config()==config && mapper.output().empty());
    }
    assert(mapper.process(controlled_features(),2./60));assert(mapper.output().size()==2);
    const auto output=controlled_snapshot(mapper.output());
    for(const auto& invalid:invalid_controlled_configs()){
        assert(!mapper.prepare(invalid));assert(mapper.config()==config);assert_controlled_batch(output,mapper.output());
    }
    assert(mapper.process(controlled_features(),3./60) && mapper.output().empty());
}
void controlled_accents_unknown_route_does_not_invent_kind_or_provenance() {
    auto config=controlled_config();config.route_count=1;config.routes[0].kind=r::Kind::Unknown;
    config.routes[0].provenance=0;config.routes[0].group=0;
    dsp_kernels::PreparedControlledAccents mapper;assert(mapper.prepare(config));
    assert(mapper.process(controlled_features(),0));assert(mapper.process(controlled_features(.625f,.25f),1./60));
    assert(mapper.process(controlled_features(),2./60) && mapper.output().size()==1);
    const auto& value=mapper.output()[0];assert(value.kind==r::Kind::Unknown && value.group==0 && value.provenance==0);
    assert(value.t_obs==1./60 && value.t_support==2./60 && value.strength>0);
}
void controlled_accents_invalid_inputs_do_not_consume_pending_confirmation() {
    dsp_kernels::PreparedControlledAccents mapper,unchanged;const auto config=controlled_config();
    assert(mapper.prepare(config) && unchanged.prepare(config));
    const auto baseline=controlled_features(),attack=controlled_features(.625f,.75f);
    assert(mapper.process(baseline,0) && unchanged.process(baseline,0));
    assert(mapper.process(attack,1./60) && unchanged.process(attack,1./60));
    assert(!mapper.process(std::span{baseline}.first(95),2./60));
    auto invalid=baseline;invalid[0]=-1;assert(!mapper.process(invalid,2./60));
    invalid[0]=std::numeric_limits<float>::infinity();assert(!mapper.process(invalid,2./60));
    invalid[0]=std::numeric_limits<float>::quiet_NaN();assert(!mapper.process(invalid,2./60));
    assert(!mapper.process(baseline,std::numeric_limits<double>::quiet_NaN()));
    assert(!mapper.process(baseline,-1));assert(!mapper.process(baseline,1./60));
    const std::array<std::uint8_t,95> short_bytes{};assert(!mapper.process(short_bytes,2./60));
    assert(mapper.output().empty());assert(mapper.process(baseline,2./60) && unchanged.process(baseline,2./60));
    const auto output=controlled_snapshot(unchanged.output());assert(output.count==2);assert_controlled_batch(output,mapper.output());
    assert(!mapper.process(baseline,2./60));assert_controlled_batch(output,mapper.output());
    assert(mapper.process(baseline,3./60) && mapper.output().empty());
}
void controlled_accents_uint8_scaling_matches_float_source_values() {
    dsp_kernels::PreparedControlledAccents bytes,floats;const auto config=controlled_config();
    assert(bytes.prepare(config) && floats.prepare(config));
    std::array<std::uint8_t,96> raw{};ControlledFeatures values{};
    for(unsigned frame=0;frame<3;++frame){
        raw[0]=frame==1?192:32;raw[32]=frame==1?224:64;
        for(std::size_t i=0;i<raw.size();++i)values[i]=float(raw[i])/255.f;
        assert(bytes.process(raw,double(frame)/60) && floats.process(values,double(frame)/60));
        assert_controlled_batch(controlled_snapshot(floats.output()),bytes.output());
    }
    assert(bytes.output().size()==2);
}
void controlled_accents_two_flux_views_preserve_one_source_group() {
    auto config=controlled_config();config.routes[0].provenance=102;config.routes[1]={{0,1},r::Kind::Bass,101,1};
    dsp_kernels::PreparedControlledAccents mapper;dsp_kernels::PreparedOnsets reference;
    assert(mapper.prepare(config) && reference.prepare(controlled_reference_config(config)));
    const std::array input{controlled_features(),controlled_features(.625f,.25f),controlled_features()};
    for(unsigned i=0;i<input.size();++i){
        assert(mapper.process(input[i],double(i)/60));assert(reference.process(input[i],double(i)/60,std::nullopt));
        assert(mapper.output().empty() && mapper.contributing_routes().empty());
    }
    assert(reference.output()[0].peak && reference.output()[1].peak);
    const auto strongest=std::max(reference.output()[0].peak->strength,reference.output()[1].peak->strength);
    assert(mapper.process(controlled_features(),3./60));
    const auto values=mapper.output();const auto routes=mapper.contributing_routes();assert(values.size()==1 && routes.size()==1);
    assert(values[0].kind==r::Kind::Bass && values[0].group==1 && values[0].provenance==101);
    assert(routes[0]==3 && values[0].strength==strongest && values[0].strength<=1);
    assert(values[0].t_obs==1./60 && values[0].t_support==3./60);
    assert(mapper.process(controlled_features(),4./60) && mapper.output().empty() && mapper.contributing_routes().empty());
}
void controlled_fusion_pending_prefix(dsp_kernels::PreparedControlledAccents& mapper) {
    for(unsigned i=0;i<7;++i){
        const auto features=controlled_features(std::ldexp(.125f,int(i)),i%2?1.f:0.f);
        assert(mapper.process(features,double(i)/10));
        assert(mapper.output().empty() && mapper.contributing_routes().empty());
    }
}
void assert_controlled_fusion_equal(const dsp_kernels::PreparedControlledAccents& expected,
    const dsp_kernels::PreparedControlledAccents& actual) {
    assert(expected.output().size()==actual.output().size());
    assert(expected.contributing_routes().size()==actual.contributing_routes().size());
    for(std::size_t i=0;i<expected.output().size();++i){
        assert(same_accent(expected.output()[i],actual.output()[i]));
        assert(expected.contributing_routes()[i]==actual.contributing_routes()[i]);
    }
}
void assert_controlled_fused_pending_event(const r::Accent& event) {
    assert(event.kind==r::Kind::Bass && event.group==1 && event.provenance==101);
    assert(event.strength==1 && event.t_support==7./10);
}
void assert_controlled_fused_pending_batch(const dsp_kernels::PreparedControlledAccents& source) {
    const auto events=source.output();const auto routes=source.contributing_routes();assert(events.size()==3 && routes.size()==3);
    assert(events[0].t_obs==1./10 && events[1].t_obs==3./10 && events[2].t_obs==5./10);
    assert(routes[0]==3 && routes[1]==2 && routes[2]==2);
    for(const auto& event:events)assert_controlled_fused_pending_event(event);
}
void controlled_accents_fusion_pending_copy_reset_and_contributor_masks() {
    auto config=controlled_config();config.routes[0].provenance=201;config.routes[1].kind=r::Kind::Bass;
    config.routes[1].group=1;config.routes[1].provenance=101;
    dsp_kernels::PreparedControlledAccents source,copied;assert(source.prepare(config) && copied.prepare(config));
    controlled_fusion_pending_prefix(source);assert(copied.copy_state_from(source));
    auto invalid=controlled_features();invalid[0]=std::numeric_limits<float>::quiet_NaN();
    assert(!source.process(invalid,7./10) && !source.needs_reset());assert_controlled_fusion_equal(copied,source);
    assert(source.process(controlled_features(.125f,0),7./10) && copied.process(controlled_features(.125f,0),7./10));
    assert_controlled_fusion_equal(source,copied);
    assert_controlled_fused_pending_batch(source);
    copied.reset();assert(copied.output().empty() && copied.contributing_routes().empty());
    assert(copied.process(controlled_features(.125f,0),7./10) && copied.output().empty());
    assert(source.output().size()==3 && source.contributing_routes().size()==3);
    assert(source.process(controlled_features(.625f,0),8./10) && copied.process(controlled_features(.625f,0),8./10));
    assert(source.process(controlled_features(.125f,0),9./10) && copied.process(controlled_features(.125f,0),9./10));
    assert_controlled_fusion_equal(source,copied);assert(source.output().size()==1);
    assert(source.contributing_routes()[0]==1 && source.output()[0].provenance==201 && source.output()[0].group==1);
    copied.reset();assert(copied.copy_state_from(source));assert_controlled_fusion_equal(source,copied);
}
void controlled_accents_confirmation_depends_on_actual_future_prefix() {
    auto config=controlled_config();config.route_count=1;
    dsp_kernels::PreparedControlledAccents falling,rising;
    assert(falling.prepare(config) && rising.prepare(config));
    assert(falling.process(controlled_features(.4f,0),0));
    assert(falling.process(controlled_features(.5f,0),1./60));
    assert(falling.output().empty());assert(rising.copy_state_from(falling) && rising.output().empty());
    assert(falling.process(controlled_features(.4f,0),2./60));
    const auto confirmed=controlled_snapshot(falling.output());assert(confirmed.count==1);
    assert(confirmed.values[0].t_obs==1./60 && confirmed.values[0].t_support==2./60);
    assert(rising.process(controlled_features(1.5f,0),2./60) && rising.output().empty());
    assert(rising.process(controlled_features(.4f,0),3./60));assert(rising.output().size()==1);
    assert(rising.output()[0].t_obs==2./60 && rising.output()[0].t_support==3./60);
    assert_controlled_batch(confirmed,falling.output());
}
void assert_controlled_foreign_copy_refusal(dsp_kernels::PreparedControlledAccents& restarted,
    const dsp_kernels::PreparedControlledAccents& source,dsp_kernels::ControlledAccentConfig config) {
    config.routes[0].group=7;assert(restarted.prepare(config));
    assert(!restarted.copy_state_from(source) && restarted.config()==config && restarted.output().empty());
    assert(restarted.process(controlled_features(),0));assert(restarted.process(controlled_features(.625f,.75f),1./60));
    assert(restarted.process(controlled_features(),2./60));assert(restarted.output().size()==2 && restarted.output()[0].group==7);
}
void controlled_accents_copy_and_reset_keep_source_state_contract() {
    const auto config=controlled_config();dsp_kernels::PreparedControlledAccents source,copied,restarted;
    assert(source.prepare(config) && copied.prepare(config) && restarted.prepare(config));
    assert(source.process(controlled_features(),0));assert(source.process(controlled_features(.625f,.75f),1./60));
    assert(copied.copy_state_from(source));
    assert(source.process(controlled_features(),2./60) && copied.process(controlled_features(),2./60));
    const auto original=controlled_snapshot(source.output());assert(original.count==2);assert_controlled_batch(original,copied.output());
    assert_controlled_foreign_copy_refusal(restarted,source,config);
    copied.reset();assert(copied.output().empty() && copied.config()==config);assert_controlled_batch(original,source.output());
    assert(copied.process(controlled_features(),0) && copied.output().empty());
    assert(copied.process(controlled_features(.625f,.75f),1./60) && copied.output().empty());
    copied.reset();assert(copied.process(controlled_features(),0) && copied.output().empty());
    assert(copied.process(controlled_features(.625f,.75f),1./60) && copied.output().empty());
    assert(copied.process(controlled_features(),2./60));assert_controlled_batch(original,copied.output());
}

}
int main() {
    bounded_processing();invalid_is_atomic();explicit_empty_and_saturation();packing();normalized_amplitude_packing();
    acf_support_preserves_open_boundaries_and_ties();acf_half_lag_preserves_the_equivalence_boundary();
    acf_half_hop_exact_bounds();
    acf_half_hop_collision_keeps_independent_ioi();
    prepared_30fps_half_hop_anchors_with_independent_evidence();
    hierarchy_keeps_exact_endpoint_ticks_without_admitting_a_short_span();
    spectral_peaks_preserve_time_without_instrument_claims();observer_geometry_is_prepared_atomically();bounded_clock_span();
    float_input_retains_weak_attacks_and_headroom();float_invalid_is_atomic_and_format_change_resets();
    clipping_statistics_follow_prepared_instance();
    declared_hop_gap_and_reset_priorities();declared_rate_refusal_is_atomic();
    aligned_allocations_are_observed();corrected_publication_is_raw_state_invariant();
    explicit_accents_need_owned_timing_scope();built_in_accents_keep_owned_timing();
    spectral_roles_link_to_one_confirmed_acoustic_apex();
    occupied_acf_rank_matches_full_scan_with_fewer_comparisons();
    explicit_observer_resets_match_the_unconditional_path();explicit_observer_reset_preserves_cold_copy_and_refusal();
    gated_reused_rank_matches_fresh_rank_under_same_receipts();gated_failed_attempt_clears_the_cache_and_ranks_without_it();
    streaming_acf_reuses_exact_right_energy();streaming_acf_preserves_single_overlap_and_refusals();
    uniform_refinement_configuration_and_diagnostic_scope();uniform_refinement_q1_matches_explicit_original_budget_prefix();
    uniform_refinement_phase_and_explicit_budget_precedence();uniform_refinement_publication_refusal_and_no_delivery_prefix();
    uniform_refinement_copy_and_reset_preserve_phase_contract();
    adaptive_refinement_requires_explicit_causal_policy();adaptive_refinement_cost_preserves_exact_lag_range();
    adaptive_refinement_actually_skips_uniform_eligible_work();
    adaptive_refinement_budget_and_novelty();adaptive_refinement_count_saturation_and_real_acf_failure();
    adaptive_refinement_q1_preserves_raw_action_clocks_and_prefix();
    adaptive_refinement_acceptance_owns_the_phase_once();adaptive_refinement_copy_and_reset_own_the_same_phase();
    corrected_refusal_clears_acceptance_and_preserves_continuation();
    corrected_missing_completion_keeps_accepted_raw();corrected_copy_requires_fresh_pinned_target();
    controlled_accents_preserve_measured_peaks_and_declared_routes();
    controlled_accents_default_and_failed_prepare_preserve_context();
    controlled_accents_unknown_route_does_not_invent_kind_or_provenance();
    controlled_accents_invalid_inputs_do_not_consume_pending_confirmation();
    controlled_accents_uint8_scaling_matches_float_source_values();
    controlled_accents_two_flux_views_preserve_one_source_group();
    controlled_accents_fusion_pending_copy_reset_and_contributor_masks();
    controlled_accents_confirmation_depends_on_actual_future_prefix();
    controlled_accents_copy_and_reset_keep_source_state_contract();
    std::cout<<"rhythm workspace bytes="<<r::Analyzer::workspace_bytes()<<'\n';
}
