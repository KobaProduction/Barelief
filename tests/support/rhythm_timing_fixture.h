#pragma once
#include "../../libs/dsp_kernels/src/rhythm/state.h"
#include <cassert>
#include <cmath>
#include <memory>

namespace rhythm_timing_test {
namespace r=dsp_kernels::rhythm;
namespace d=r::detail;
using signal_contracts::TimeBounds;

inline void close(double actual,double expected) {assert(std::abs(actual-expected)<1e-12);}
inline void contains(TimeBounds interval,double value) {assert(interval.lower<=value && value<=interval.upper);}
inline r::TimingPreparation preparation() {
    r::TimingPreparation result;
    result.policy.mapping={1,1,1,7,9,0,0,UINT64_MAX,0,0,1,0,0,0,8191};
    result.policy.visibility_boundary=r::PublicationBoundary::OwnerCohortLinearization;
    result.policy.visibility_lag_bound_s=0;result.policy.required_lead_s=.17;
    return result;
}
inline r::Lineage lineage(double support,std::uint64_t data,std::uint64_t input,std::uint64_t ready,unsigned identity=1) {
    r::Lineage result{support,support,support,data,input,ready,3,identity,16383,0};
    assert(d::complete_lineage(result));return result;
}
inline r::PersistentTemporalProof proof(double support,std::uint64_t ready,double lease,unsigned identity=1) {
    return d::primitive_proof(lineage(support,ready-20000000,ready-10000000,ready,identity),lease);
}
inline r::PersistentTemporalProof ranked(const r::PersistentTemporalProof& a,const r::PersistentTemporalProof& b,std::uint64_t ready=820000000) {
    auto result=d::join_proof(a,b);
    d::finish_lineage(result.lineage,{ready,7,0},preparation().policy.mapping);
    result.lineage.analysis_version=3;result.lineage.birth_ordinal=10;
    result.lineage.flags|=std::uint16_t(r::LineageFlag::Identity);return result;
}
// Synthetic sealed RAW state isolates G's public mathematical contract.
// Real analysis/reachability/future-prefix coverage lives in kernel/runtime tests.
inline void musical_output(r::Output& out) {
    out.tempo={r::Status::Determined,r::Reason::None,.8f};
    out.rhythm_grid=out.tempo;out.accent_events=out.tempo;
    out.evidence=out.tempo;out.diagnostics=out.tempo;
    out.candidate_count=1;out.candidates[0].bpm=120;
    out.candidates[0].period_s=.5;out.candidates[0].score=.8f;
    out.bpm=120;out.period_s=.5;out.grid_period_s=.5;out.grid_phase_s=0;
}
struct Fixture {
    d::TemporalOwner owner;
    std::unique_ptr<d::Engine> engine=std::make_unique<d::Engine>();
    explicit Fixture(r::TimingPreparation timing=preparation()) {
        assert(owner.prepare(timing,1,1));engine->temporal=owner.state;
        owner.state->processed=true;owner.state->analysis_version=3;
        owner.state->input.dependency.context_generation=41;owner.state->input.dependency.flags=1;
        engine->profile=11;musical_output(engine->out);
        roles(proof(.55,570000000,2));
    }
    void roles(const r::PersistentTemporalProof& value) {
        for(auto& role:owner.state->sealed())role=value;
        for(unsigned index=3;index<5;++index){auto& expiry=owner.state->sealed()[index].expiry;expiry={};expiry.scope=r::ExpiryScope::NoneRequired;}
    }
    r::PublicationPatch at(r::ClockReading clock) const {
        r::PublicationPatch result;
        const r::PublicationInput input{41,1007,owner.state->analysis_version,11,15,clock,r::PublicationBoundary::OwnerCohortLinearization};
        assert(d::publication_patch(*engine,input,result));return result;
    }
    r::PublicationPatch publication(std::uint64_t ns) const {
        auto result=at({ns,1,7,0});assert(result.available);return result;
    }
};
inline void clock_base(Fixture& fixture) {
    fixture.roles(d::primitive_proof(lineage(0,0,0,100),1));
    fixture.owner.state->stages[0]={100,7,0};
}
inline void split_expiry(Fixture& fixture) {
    fixture.owner.state->sealed()[1]=proof(.5,600000000,.3,1);
    fixture.owner.state->sealed()[2]=proof(.75,800000000,1.5,2);
}
inline void cached_grid_and_newer_tempo(Fixture& fixture) {
    auto old=lineage(.2,280000000,290000000,300000000,7);old.analysis_version=2;
    fixture.owner.state->sealed()[2]=d::primitive_proof(old,.6);
    fixture.owner.state->sealed()[1]=proof(.9,950000000,1.1,8);
}
}
