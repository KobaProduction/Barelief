#pragma once
#include <dsp_kernels/rhythm.h>
#include <array>
#include <cstdint>

namespace rhythm_projection_test {
namespace r=dsp_kernels::rhythm;
// Literal codec stimulus, not PCM ground truth or a perceptual rhythm oracle.
inline constexpr double published=1000000000.5;
inline void estimates(r::Output& output) {
    output.accent_events={r::Status::Unknown,r::Reason::NoEvents,{},{},{},{},published};
    output.tempo={r::Status::Determined,r::Reason::Relocked,.75f,1000000000.125,1000000000.25,0.,published};
    output.rhythm_grid={r::Status::Ambiguous,r::Reason::PrimaryConflict,0.f,0.,{},0.,published};
    output.tempo_dynamics={r::Status::Unknown,r::Reason::InsufficientEvidence,.5f,{},1000000000.375,{},published};
    output.evidence={r::Status::Determined,r::Reason::TypedPhase,.25f,1000000000.,1000000000.125,.5,published};
    output.diagnostics={r::Status::Determined,r::Reason::None,{},1000000000.,1000000000.25,.25,published};
}
inline void alternatives(r::Output& output) {
    output.candidate_count=2;
    auto& first=output.candidates[0];
    first.bpm=120;first.period_s=.5;first.score=.375f;first.ioi=.75f;
    first.acf=.625f;first.phase_support=.5f;first.phase_penalty=.125f;first.t_obs=0.;
    auto& second=output.candidates[1];
    second.bpm=80;second.period_s=.75;second.score=.875f;second.ioi=.25f;
    second.acf=.125f;second.phase_support=0;second.phase_penalty=.0625f;
}
inline void events(r::Output& output) {
    output.event_count=2;
    output.events[0]={{1000000000.375,.75f,r::Kind::Bass,UINT32_MAX,17},
        UINT64_C(9007199254740993),true,1000000000.5,UINT16_MAX};
    output.events[1]={{1000000000.125,.5f,r::Kind::Clap,29,23},
        UINT64_MAX,false,1000000000.25,5};
}
inline void state(r::Output& output) {
    output.bpm=123.5f;output.period_s=.5;output.grid_period_s=.25;output.grid_phase_s=0.;
    output.bpm_per_s=0.f;output.raw_support=.625f;output.last_acf_t_obs=1000000000.125;
    output.activity=.375f;output.onset_contrast=.8125f;
    output.octave={r::Status::Ambiguous,r::Reason::Octave,0.f,.25f,3};
}
inline void changes(r::Output& output) {
    output.change={true,true,90,120,1000000000.125,1000000000.375,.125f,UINT32_MAX,5};
    output.previous_episode={true,false,140,100,999999999.125,999999999.5,.25f,17,7};
}
inline void diagnostics(r::Output& output) {
    output.history_frames=128;output.positive_changes=42;output.cost_units=1001;
    output.possible_cost_units=2048;output.evidence_group_overflow=2;output.subdivision_recovery_count=7;
    output.heavy_executed=true;output.schedule=r::Schedule::Budget;output.reset=r::Reset::Profile;
    output.onset_channel_count=8;output.onset_fusion_dropped=4;
}
inline r::Output rich_output() {
    r::Output output;
    estimates(output);alternatives(output);events(output);state(output);changes(output);diagnostics(output);
    return output;
}
// Kind1 retains raw diagnostics; none of the appended physical proofs is present.
inline constexpr std::array<double,126> expected_estimates{
    16,0,1,0,0,0,0,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0,
    31,2,14,.75,1000000000.125,1000000000.25,0,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0,
    27,1,6,0,0,0,0,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0,
    21,0,2,.5,0,1000000000.375,0,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0,
    31,2,13,.25,1000000000.,1000000000.125,.5,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0,
    30,2,0,0,1000000000.,1000000000.25,.25,published,
    0,0,0,0,0,0,0,0,0,0,0,12,0
};
inline constexpr std::array<double,18> expected_alternatives{
    1,120,.5,.375,.75,.625,.5,.125,0,
    0,80,.75,.875,.25,.125,0,.0625,0
};
inline constexpr std::array<double,16> expected_events{
    1000000000.375,.75,0,4294967295.,17,1,1000000000.5,65535,
    1000000000.125,.5,2,29,23,0,1000000000.25,5
};
inline constexpr std::array<std::uint64_t,2> expected_sequences{
    UINT64_C(9007199254740993),UINT64_MAX
};
// Appended forecast fields are absent and canonical zero in this diagnostic view.
inline constexpr std::array<double,26> expected_state{
    367,123.5,.5,.25,0,0,0,.625,0,1000000000.125,.375,.8125
};
inline constexpr std::array<double,18> expected_changes{
    1,1,90,120,1000000000.125,1000000000.375,.125,4294967295.,5,
    1,0,140,100,999999999.125,999999999.5,.25,17,7
};
// Schema2 is present; appended K/clock/role receipt fields are all absent/zero.
inline constexpr std::array<std::uint64_t,95> expected_diagnostics{
    128,42,1001,2048,2,7,1,6,2,8,4,2,2,1,2
};
inline constexpr std::array<double,6> expected_octave{3,1,4,0,.25,3};
template<class T> struct CategoricalCode {T native;std::uint64_t expected;};
inline constexpr std::array status_codes{
    CategoricalCode{r::Status::Unknown,UINT64_C(0)},
    CategoricalCode{r::Status::Ambiguous,UINT64_C(1)},
    CategoricalCode{r::Status::Determined,UINT64_C(2)}
};
inline constexpr std::array reason_codes{
    CategoricalCode{r::Reason::None,UINT64_C(0)},
    CategoricalCode{r::Reason::NoEvents,UINT64_C(1)},
    CategoricalCode{r::Reason::InsufficientEvidence,UINT64_C(2)},
    CategoricalCode{r::Reason::Stale,UINT64_C(3)},
    CategoricalCode{r::Reason::Octave,UINT64_C(4)},
    CategoricalCode{r::Reason::Weak,UINT64_C(5)},
    CategoricalCode{r::Reason::PrimaryConflict,UINT64_C(6)},
    CategoricalCode{r::Reason::SubdivisionConflict,UINT64_C(7)},
    CategoricalCode{r::Reason::NoAnchor,UINT64_C(8)},
    CategoricalCode{r::Reason::NoIndependentAccents,UINT64_C(9)},
    CategoricalCode{r::Reason::NoComparableOctave,UINT64_C(10)},
    CategoricalCode{r::Reason::AccentContrast,UINT64_C(11)},
    CategoricalCode{r::Reason::UnrelatedOctave,UINT64_C(12)},
    CategoricalCode{r::Reason::TypedPhase,UINT64_C(13)},
    CategoricalCode{r::Reason::Relocked,UINT64_C(14)},
    CategoricalCode{r::Reason::TimingUncertified,UINT64_C(15)},
    CategoricalCode{r::Reason::TimingUnavailable,UINT64_C(16)}
};
inline constexpr std::array kind_codes{
    CategoricalCode{r::Kind::Bass,UINT64_C(0)},
    CategoricalCode{r::Kind::Snare,UINT64_C(1)},
    CategoricalCode{r::Kind::Clap,UINT64_C(2)},
    CategoricalCode{r::Kind::Hat,UINT64_C(3)},
    CategoricalCode{r::Kind::Unknown,UINT64_C(4)}
};
inline constexpr std::array schedule_codes{
    CategoricalCode{r::Schedule::PreliminaryOnly,UINT64_C(0)},
    CategoricalCode{r::Schedule::RefineWhenReady,UINT64_C(1)},
    CategoricalCode{r::Schedule::RefineWhenNeeded,UINT64_C(2)},
    CategoricalCode{r::Schedule::History,UINT64_C(3)},
    CategoricalCode{r::Schedule::Gap,UINT64_C(4)},
    CategoricalCode{r::Schedule::Unambiguous,UINT64_C(5)},
    CategoricalCode{r::Schedule::Budget,UINT64_C(6)}
};
inline constexpr std::array reset_codes{
    CategoricalCode{r::Reset::None,UINT64_C(0)},
    CategoricalCode{r::Reset::Epoch,UINT64_C(1)},
    CategoricalCode{r::Reset::Profile,UINT64_C(2)},
    CategoricalCode{r::Reset::Gap,UINT64_C(3)},
    CategoricalCode{r::Reset::Saturated,UINT64_C(4)}
};
}
