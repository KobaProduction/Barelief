#include "../support/rhythm_timing_fixture.h"
#include <limits>

namespace {
using namespace rhythm_timing_test;
void publication_moves_age_without_rewriting_support_or_ready() {
    Fixture fixture;fixture.engine->out.events[0]={r::Accent{.5,.9f,r::Kind::Bass,1,1,.55},7,false,.57,1};
    fixture.engine->out.event_count=1;
    const auto early=fixture.publication(600000000),late=fixture.publication(1800000000);
    for(unsigned role=0;role<6;++role){
        if(role==3)continue; // No fabricated dynamics episode in this fixture.
        const auto at=role*21;
        close(early.estimates[at+4],.55);close(early.estimates[at+5],.57);
        close(late.estimates[at+4],.55);close(late.estimates[at+5],.57);
        close(early.estimates[at+6],.05);close(late.estimates[at+6],1.25);
    }
    close(early.estimates[7]-early.estimates[5],.03);
    close(early.estimates[5]-early.estimates[11],.01);
    close(early.estimates[7]-fixture.engine->out.events[0].observation.t_obs,.10);
    close(late.estimates[7]-fixture.engine->out.events[0].observation.t_obs,1.30);
    assert(fixture.owner.state->analysis_version==3 && fixture.engine->out.events[0].sequence==7);
}
void cached_required_dependency_expires_the_current_answer() {
    Fixture fixture;
    const auto acf=proof(.5,600000000,.3,1),event=proof(.75,800000000,1.5,2);
    const auto answer=ranked(acf,event);fixture.roles(answer);
    const auto patch=fixture.publication(900000000);
    close(patch.estimates[25],.75);close(patch.estimates[26],.82);close(patch.estimates[27],.15);
    assert(patch.estimates[39]==double(r::TemporalStatus::ProvedStale));
    assert(patch.estimates[22]==double(r::Status::Unknown) && patch.estimates[23]==double(r::Reason::Stale));
    assert(!(std::uint32_t(patch.state[0])&1) && !(patch.legacy_present&2));
    const auto replacement=proof(.9,950000000,.3,3);fixture.owner.state->acf()=replacement;
    const auto held=fixture.publication(1000000000);
    close(held.estimates[25],.75);assert(held.estimates[39]==double(r::TemporalStatus::ProvedStale));
    auto used=ranked(answer,proof(.77,810000000,2,4));fixture.roles(used);
    close(fixture.publication(900000000).estimates[25],.77);
    assert(used.expiry.upper==answer.expiry.upper);
}
void age_straddle_is_uncertified_and_not_stale() {
    auto timing=preparation();timing.policy.mapping.offset_error_s=.02;Fixture fixture(timing);
    auto value=proof(.5,600000000,1.3);value.lineage.support_lower=.495;value.lineage.support_upper=.505;
    value.expiry.lower=1.795;value.expiry.upper=1.805;fixture.roles(value);
    const auto patch=fixture.publication(1810000000);
    contains({patch.estimates[35],patch.estimates[36]},1.285);
    contains({patch.estimates[35],patch.estimates[36]},1.335);
    assert(patch.estimates[39]==double(r::TemporalStatus::Uncertified));
    assert(patch.estimates[40]==double(r::TemporalReason::FreshnessBoundUncertain));
    assert(patch.estimates[22]==double(r::Status::Unknown) && patch.estimates[23]==double(r::Reason::TimingUncertified));
}
void fresh_forecast_lead_straddle_retains_candidate_without_nextbeat() {
    auto timing=preparation();timing.policy.mapping.offset_error_s=.02;timing.policy.mapping.coordinate_error_s=.002;
    Fixture fixture(timing);fixture.roles(proof(.75,800000000,1.5));
    const auto patch=fixture.publication(1810000000);const auto mask=std::uint32_t(patch.state[0]);
    assert(patch.estimates[43]==double(r::Status::Determined));
    close(patch.state[12],2);contains({patch.state[21],patch.state[22]},.168);contains({patch.state[21],patch.state[22]},.212);
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Uncertified));
    assert(patch.diagnostics[32]==std::uint64_t(r::ForecastReason::InsufficientLeadBound));
    assert(patch.diagnostics[34]==std::uint64_t(r::ForecastHorizonCertificate::CertifiedPredictedGrid));
    assert(!(mask&16) && !(patch.legacy_present&32));
}
void definite_lead_violation_is_late_and_keeps_nominal_candidate() {
    Fixture fixture;fixture.roles(proof(.75,800000000,1.5));const auto patch=fixture.publication(1840000000);
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Late));
    assert(patch.diagnostics[32]==std::uint64_t(r::ForecastReason::ProvedLeadViolation));
    close(patch.state[12],2);assert(!(std::uint32_t(patch.state[0])&16));
}
void interval_horizon_is_distinct_from_nominal_strict_future() {
    auto timing=preparation();timing.policy.mapping.offset_error_s=.01;timing.policy.mapping.coordinate_error_s=.002;
    timing.policy.visibility_lag_bound_s=.02;Fixture fixture(timing);fixture.roles(proof(.75,800000000,2));
    const auto patch=fixture.publication(2000000000);
    close(patch.state[12],2.5);assert(patch.diagnostics[33]==std::uint64_t(r::ForecastHorizonKind::NominalStrictFuture));
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Uncertified));
    assert(patch.diagnostics[32]==std::uint64_t(r::ForecastReason::HorizonUncertain));
    assert(patch.diagnostics[34]==std::uint64_t(r::ForecastHorizonCertificate::Uncertified));
    assert(!(std::uint32_t(patch.state[0])&16));
}
void known_witness_and_equality_have_directional_meaning() {
    auto known=proof(.5,600000000,1);
    known.expiry={.8,.8,17,3,7,r::ExpiryScope::AllRequired,5,0};
    assert(d::temporal_verdict(known,{.8,.8}).status==r::TemporalStatus::CertifiedFresh);
    assert(d::temporal_verdict(known,{.9,.9}).status==r::TemporalStatus::ProvedStale);
    known.expiry.presence=6;known.expiry.scope=r::ExpiryScope::KnownWitnessesOnly;known.expiry.flags=6;
    known.lineage.flags=0;
    assert(d::temporal_verdict(known,{.9,.9}).status==r::TemporalStatus::ProvedStale);
    Fixture fixture;fixture.roles(known);fixture.owner.state->preparation.policy.mapping.flags&=~2U;
    const auto patch=fixture.at({900000000,1,7,0});assert(!patch.available);
    assert(patch.estimates[39]==double(r::TemporalStatus::Unavailable));
    assert(patch.diagnostics[31]!=std::uint64_t(r::ForecastDisposition::Late));
}
void historical_policy_is_distinct_from_current_answer_expiry() {
    const auto creation=proof(.75,800000000,.05,2),historical=d::historical_proof(creation,.4);
    contains({historical.expiry.lower,historical.expiry.upper},1.15);
    assert(creation.expiry.upper<.81 && historical.expiry.witness_version==3 && historical.expiry.witness_id==2);
    const auto replacement=proof(.9,950000000,.3,3);const auto answer=ranked(historical,replacement,980000000);
    contains({answer.expiry.lower,answer.expiry.upper},1.15);
    assert(d::temporal_verdict(creation,{1,1}).status==r::TemporalStatus::ProvedStale);
    assert(d::temporal_verdict(answer,{1,1}).status==r::TemporalStatus::CertifiedFresh);
}
r::PersistentTemporalProof derived_decision(const r::PersistentTemporalProof& acf,double observed,std::uint64_t ready,std::uint64_t version=3) {
    auto evidence=proof(observed,ready,2,2);
    evidence.lineage.analysis_version=version;evidence.expiry.witness_version=version;evidence.dependency_witness_version=version;
    auto result=ranked(acf,evidence,ready);result.lineage.analysis_version=version;
    return result;
}
void form_derived_tempo(Fixture& fixture,const r::PersistentTemporalProof& decision) {
    auto& timing=*fixture.owner.state;timing.decision=decision;timing.current=decision.lineage;
    timing.analysis_version=decision.lineage.analysis_version;timing.birth_ordinal=20;
    timing.preparation.policy.leases[unsigned(r::Primitive::DerivedTempo)]=2;
    timing.endpoint(unsigned(d::TemporalEndpoint::PreviousSupportedTempo))=d::historical_proof(proof(.75,800000000,.05,3),.4);
    fixture.engine->last_determined=std::pair{120.f,.75};fixture.engine->out.tempo.t_obs=decision.lineage.support_nominal;
    fixture.engine->out.bpm=132;r::Frame frame;frame.t_obs=decision.lineage.support_nominal;
    // Exercise actual numerical formation and the subsequent completion seal;
    // do not install a manufactured proof into the derived sealed role.
    fixture.engine->publish_dynamics(frame);
    d::seal_temporal_output(*fixture.engine,{decision.lineage.result_ns+10000000,7,0});
}
void derived_formation_retains_current_expiry_and_both_endpoint_roles() {
    Fixture stale;form_derived_tempo(stale,derived_decision(proof(.5,600000000,.3,1),.9,950000000));
    const auto& expired=stale.owner.state->sealed()[8];contains({expired.expiry.lower,expired.expiry.upper},.8);
    assert(expired.expiry.witness_id==1 && expired.expiry.witness_version==3);
    close(expired.lineage.support_nominal,.9);assert(expired.lineage.result_ns==960000000);
    assert(expired.lineage.analysis_version==3 && expired.lineage.birth_ordinal>20);
    assert(expired.dependency_ready_ns==950000000 && expired.dependency_witness_id==2);
    const auto unavailable=stale.publication(1000000000);
    assert(unavailable.estimates[81]==double(r::TemporalStatus::ProvedStale));
    assert(unavailable.estimates[64]==double(r::Status::Unknown) && unavailable.estimates[65]==double(r::Reason::Stale));
    Fixture fresh;form_derived_tempo(fresh,derived_decision(proof(.9,950000000,.3,5),.95,980000000,4));
    const auto& renewed=fresh.owner.state->sealed()[8];contains({renewed.expiry.lower,renewed.expiry.upper},1.15);
    assert(renewed.expiry.witness_id==3 && renewed.expiry.witness_version==3);
    assert(renewed.lineage.analysis_version==4 && renewed.lineage.birth_ordinal>20);
    assert(fresh.publication(1000000000).estimates[81]==double(r::TemporalStatus::CertifiedFresh));
}
void derived_formation_preserves_unknown_and_failed_current_proof() {
    auto unknown=proof(.5,600000000,.3,1);unknown.expiry={};unknown.expiry.flags=2;
    Fixture incomplete;form_derived_tempo(incomplete,derived_decision(unknown,.9,950000000));
    const auto held=incomplete.publication(1000000000);
    assert(held.estimates[81]==double(r::TemporalStatus::Uncertified));
    assert(held.estimates[64]==double(r::Status::Unknown));
    auto rejected=proof(.9,950000000,.3,5);rejected.reason=std::uint32_t(r::TemporalReason::DependencyUnavailable);
    Fixture failed;form_derived_tempo(failed,derived_decision(rejected,.95,980000000));
    assert(failed.owner.state->sealed()[8].reason==rejected.reason);
    assert(failed.publication(1000000000).estimates[81]==double(r::TemporalStatus::Unavailable));
}
void none_and_known_zero_do_not_share_presence() {
    Fixture fixture;auto value=lineage(0,0,0,0);fixture.roles(d::primitive_proof(value,1));
    const auto zero=fixture.publication(0);assert(std::uint32_t(zero.estimates[0])&16);
    assert(zero.estimates[7]==0 && (zero.diagnostics[42]&8));
    value.flags&=~(std::uint16_t(r::LineageFlag::Result)|std::uint16_t(r::LineageFlag::ResultMappingValid)|std::uint16_t(r::LineageFlag::CompletionChecked));
    fixture.roles(d::primitive_proof(value,1));
    const auto absent=fixture.publication(0);
    assert(!(std::uint32_t(absent.estimates[0])&4) && !(absent.diagnostics[42]&8));
    assert(absent.estimates[18]==double(r::TemporalStatus::Unavailable));
}
void foreign_or_failed_samples_do_not_borrow_the_pinned_epoch() {
    Fixture fixture;clock_base(fixture);
    for(const auto ns:std::array<std::uint64_t,2>{0,1000}){
        const auto patch=fixture.at({ns,2,7,0});assert(!patch.available);
        assert(patch.estimates[19]==double(r::TemporalReason::IncompatibleClockEpoch));
        assert(!(patch.diagnostics[19]&768) && !patch.diagnostics[24] && !patch.diagnostics[25]);
        assert(!(std::uint32_t(patch.estimates[0])&16));
    }
    const auto unknown=fixture.at({0,0,0,0}),failed=fixture.at({1000,1,7,1});
    assert(!unknown.available && !failed.available && !(unknown.diagnostics[19]&768) && !(failed.diagnostics[19]&768));
    assert(unknown.estimates[19]==double(r::TemporalReason::ClockUnavailable));
    assert(fixture.publication(1000).available && fixture.owner.state->analysis_version==3);
    assert(fixture.owner.state->preparation.policy.mapping.provider_epoch==1 && fixture.owner.state->stages[0].ns==100);
}
void required_tempo_expiry_is_not_erased_by_a_fresh_local_grid() {
    Fixture fixture;split_expiry(fixture);const auto patch=fixture.publication(1000000000);
    assert(patch.estimates[43]==double(r::Status::Unknown) && patch.estimates[60]==double(r::TemporalStatus::ProvedStale));
    contains({patch.estimates[58],patch.estimates[59]},.8);
    assert(patch.diagnostics[63]==1 && patch.diagnostics[64]==3);
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Unavailable));
    assert(patch.diagnostics[32]==std::uint64_t(r::ForecastReason::StaleSupport));
    assert(!(std::uint32_t(patch.state[0])&16) && !(patch.legacy_present&32));
    assert(fixture.owner.state->sealed()[2].expiry.lower>2.24 && fixture.owner.state->analysis_version==3);
}
void required_closure_is_checked_again_at_consumer_visibility() {
    auto timing=preparation();timing.policy.visibility_lag_bound_s=.2;Fixture fixture(timing);
    fixture.owner.state->sealed()[1]=proof(.5,600000000,.3,1);
    fixture.owner.state->sealed()[2]=proof(.5,650000000,2,2);
    const auto patch=fixture.publication(700000000);
    assert(patch.estimates[43]==double(r::Status::Determined));
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Uncertified));
    assert(patch.diagnostics[32]==std::uint64_t(r::ForecastReason::FreshnessBoundUncertain));
    assert(!(std::uint32_t(patch.state[0])&16));
}
void newer_tempo_does_not_relabel_cached_grid_provenance() {
    Fixture fixture;cached_grid_and_newer_tempo(fixture);const auto patch=fixture.publication(1000000000);
    close(patch.estimates[46],.2);close(patch.estimates[47],.3);
    assert(patch.diagnostics[55]==2 && patch.diagnostics[58]==300000000);
    contains({patch.estimates[58],patch.estimates[59]},.8);
    assert(patch.estimates[60]==double(r::TemporalStatus::ProvedStale));
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Unavailable));
    assert(fixture.owner.state->sealed()[2].lineage.result_ns==300000000);
}
void unsupported_nonzero_age_does_not_certify_numeric_zero() {
    const double normal=std::numeric_limits<double>::min(),later=std::nextafter(normal,std::numeric_limits<double>::infinity());
    auto timing=preparation();timing.policy.mapping.source_origin_s=later;Fixture fixture(timing);
    fixture.roles(d::primitive_proof(lineage(normal,0,0,0),1));const auto patch=fixture.publication(0);
    assert(patch.estimates[39]==double(r::TemporalStatus::Unavailable));
    assert(patch.estimates[40]==double(r::TemporalReason::InvalidBounds) && patch.estimates[22]==double(r::Status::Unknown));
    assert(!(std::uint32_t(patch.estimates[21])&(1U<<3)) && !(std::uint32_t(patch.state[0])&1) && !(patch.legacy_present&2));
    assert(patch.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Unavailable));
}
double diagnostic_grid_tick(Fixture& fixture,double now,double phase) {
    auto& raw=fixture.engine->out;raw.octave.status=r::Status::Determined;
    auto& candidate=raw.candidates[0];candidate.tactus_phase=phase;candidate.tactus_t_obs=.5;candidate.tactus_support=.8f;
    r::Frame frame;frame.t_obs=.5;frame.t_ready=frame.t_pub=now;fixture.engine->publish_grid(frame,nullptr);
    assert(raw.next_beat_s);return *raw.next_beat_s;
}
void strict_and_diagnostic_ticks_share_arithmetic_and_keep_their_conventions() {
    struct Case {double now,phase,next,previous,diagnostic;};
    const std::array cases{
        Case{.6,0,1,.5,1},Case{1,0,1.5,1,1},
        Case{std::nextafter(1.,std::numeric_limits<double>::infinity()),0,1.5,1,1},
        Case{1+5e-10,0,1.5,1,1.5},Case{.6,1.5,1,.5,1.5}};
    for(const auto item:cases){
        auto timing=preparation();timing.policy.mapping.source_origin_s=item.now;Fixture fixture(timing);
        fixture.engine->out.grid_phase_s=item.phase;
        fixture.roles(d::primitive_proof(lineage(.5,0,0,0),3));const auto strict=fixture.publication(0);
        close(strict.state[12],item.next);close(strict.state[13],item.previous);
        close(diagnostic_grid_tick(fixture,item.now,item.phase),item.diagnostic);
    }
}
void sample_relative_grid_uses_raw_frontier_and_keeps_observation_time() {
    Fixture fixture;
    auto& output=fixture.engine->out;
    output.octave.status=r::Status::Determined;
    auto& candidate=output.candidates[0];
    candidate.tactus_phase=0.;candidate.tactus_t_obs=.9;candidate.tactus_support=.8f;
    r::Frame frame;
    frame.t_obs=.95;frame.t_ready=frame.t_obs;
    fixture.engine->publish_grid(frame,nullptr);
    assert(!output.next_beat_s && !output.rhythm_grid.t_pub);
    fixture.engine->publish_sample_grid(47999);
    assert(output.next_beat_s && output.sample_grid_frontier_s && *output.next_beat_s==1.);
    fixture.engine->publish_sample_grid(48000);
    assert(output.next_beat_s && *output.next_beat_s==1.5);
    assert(output.sample_grid_frontier_s==1. && output.rhythm_grid.t_obs==.9 && !output.rhythm_grid.t_pub);
}
void dependency_flags_require_known_verified_fields() {
    r::DependencyTiming receipt;
    receipt.flags=r::dependency_offer_flags;
    assert(r::verified_dependency_offer(receipt) && !r::complete_dependency(receipt));
    receipt.flags|=std::uint32_t(r::DependencyFlag::BoundaryVerified);
    assert(r::verified_dependency_offer(receipt) && r::complete_dependency(receipt));
    receipt.flags|=1U<<31;
    assert(!r::verified_dependency_offer(receipt) && !r::complete_dependency(receipt));
}
void strict_forecast_brackets_ticks_after_quotient_rounding() {
    Fixture fixture;
    fixture.engine->out.grid_phase_s=.472389;
    const auto before=fixture.publication(972388999);
    close(before.state[12],.972389);
    assert(before.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Late));
    const auto boundary=fixture.publication(972389000);
    close(boundary.state[12],1.472389);close(boundary.state[13],.972389);
    assert((std::uint32_t(boundary.state[0])&(3U<<9))==(3U<<9));
    assert(boundary.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Uncertified));
    assert(boundary.diagnostics[32]==std::uint64_t(r::ForecastReason::HorizonUncertain));
    assert(!(std::uint32_t(boundary.state[0])&16) && !(boundary.legacy_present&32));
    const auto after=fixture.publication(972389001);
    close(after.state[12],1.472389);close(after.state[5],1.472389);
    assert(after.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Timely));

    fixture.engine->out.grid_phase_s=.14;
    fixture.engine->out.grid_period_s=.34;
    const auto rounded_up=fixture.publication(1160000000);
    assert(rounded_up.state[12]==.14+3*.34 && rounded_up.state[12]>1.16);
    close(rounded_up.state[13],.82);
    assert(rounded_up.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Late));
    assert(!(std::uint32_t(rounded_up.state[0])&16) && !(rounded_up.legacy_present&32));
}
r::AlternateGridInput alternate_receipts(std::uint64_t interval=18000) {
    r::AlternateGridInput input;
    input.source_epoch=7;input.sample_rate_hz=36000;
    for(unsigned i=0;i<input.anchors.size();++i){
        const auto beat=std::uint64_t(i+1);
        const auto sample=72000-(4-beat)*interval;
        const auto offer=(sample*1000000000+35999)/36000+120000000;
        input.anchors[i]={sample,{41,beat,sample*4/3+5760,offer,127,0,9},{offer+1000000,7,0}};
    }
    return input;
}
void decide_alternate(Fixture& fixture,const r::AlternateGridInput& alternate) {
    auto& engine=*fixture.engine;auto& timing=*fixture.owner.state;
    engine.out={};engine.cfg.feature_hop_samples=600;
    timing.preparation.policy.leases[unsigned(r::Primitive::AnchorSubdivision)]=9;
    timing.current=lineage(2.15,2180000000,2190000000,2190000000);
    timing.input={{41,5,104640,2180000000,127,0,9},{2190000000,7,0}};
    timing.last_sample={2200000000,7,0};
    // The Native Tempo proof can expire independently of the current W.
    timing.sealed()[1]=proof(.55,570000000,.4);
    r::Frame frame;
    frame.epoch=7;frame.sample_rate_hz=36000;frame.sample_index=75000;frame.t_obs=2.15;
    engine.decide(frame,true,nullptr,&alternate);
    d::seal_temporal_output(engine,{2210000000,7,0},false,false);
}
void alternate_grid_keeps_its_proof_and_only_first_successor() {
    Fixture fixture;decide_alternate(fixture,alternate_receipts());
    const auto& raw=fixture.engine->out;
    assert(raw.tempo.status==r::Status::Unknown && raw.octave.status==r::Status::Unknown);
    assert(raw.rhythm_grid.reason==r::Reason::BTrackPhase && raw.grid_period_s==.5 && raw.grid_phase_s==2.);
    const auto timely=fixture.publication(2220000000);
    assert(timely.estimates[39]==double(r::TemporalStatus::ProvedStale));
    assert(timely.estimates[44]==double(r::Reason::BTrackPhase));
    assert(timely.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Timely));
    close(timely.state[5],2.5);
    const auto expired=fixture.publication(2550000000);
    assert(expired.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Unavailable));
    assert(!(std::uint32_t(expired.state[0])&16));
}
void alternate_grid_rejects_unbound_or_reversed_receipts() {
    const auto good=alternate_receipts();
    for(unsigned invalid=0;invalid<3;++invalid){
        auto candidate=good;
        if(invalid==0)candidate.source_epoch=8;
        if(invalid==1)candidate.anchors[1].ready.ns=620000000;
        if(invalid==2)candidate.anchors.back().dependency.mapping_ref=8;
        Fixture fixture;decide_alternate(fixture,candidate);
        assert(fixture.engine->out.rhythm_grid.reason==r::Reason::NoAnchor);
        assert(!fixture.engine->out.grid_phase_s);
    }
}
void alternate_grid_certifies_against_exact_sample_deadline() {
    Fixture fixture;decide_alternate(fixture,alternate_receipts(17400));
    const auto timely=fixture.publication(2313333333),late=fixture.publication(2313333334);
    assert(timely.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Timely));
    assert(late.diagnostics[31]==std::uint64_t(r::ForecastDisposition::Late));
    assert(timely.state[12]==late.state[12]);
    close(timely.state[12],89400./36000);
}
void selected_tempo_keeps_streaming_priority_and_its_own_immutable_expiry() {
    Fixture fixture;
    auto& engine=*fixture.engine;
    auto& timing=*fixture.owner.state;
    engine.epoch=7;engine.sample_rate=36000;engine.sample_index=72000;engine.cfg.feature_hop_samples=600;
    timing.current=lineage(2.0,2150000000,2160000000,2160000000);
    timing.input={{41,5,104640,2150000000,127,0,9},{2160000000,7,0}};
    timing.preparation.policy.leases[unsigned(r::Primitive::CachedACF)]=.5;
    timing.preparation.policy.leases[unsigned(r::Primitive::PreviousSupportedTempo)]=.8;
    const r::TempoUpdateWitness comb{66600,{41,3,94560,1990000000,127,0,9},{2000000000,7,0}};
    const r::TempoUpdateWitness update{69600,{41,4,98560,2070000000,127,0,9},{2080000000,7,0}};
    const r::AlternateTempoInput independent{120,7,comb,update};
    r::PublicationPatch patch;
    r::SelectedTempo selected;
    r::PublicationInput publication{41,1007,3,11,15,{2200000000,1,7,0},r::PublicationBoundary::OwnerCohortLinearization};
    const auto legacy=fixture.publication(publication.publication.ns);
    assert(d::publication_patch(engine,publication,patch,&independent,&selected));
    assert(selected.method==r::SelectedTempoMethod::StreamingRhythm && selected.ready_ns==570000000);
    assert(patch.estimates==legacy.estimates && patch.state==legacy.state && patch.legacy==legacy.legacy &&
        patch.diagnostics==legacy.diagnostics && patch.legacy_present==legacy.legacy_present);
    engine.out.tempo={};engine.out.bpm.reset();engine.out.period_s.reset();
    assert(d::publication_patch(engine,publication,patch,&independent,&selected));
    assert(selected.method==r::SelectedTempoMethod::BTrack && selected.bpm==120 && selected.ready_ns==2080000000);
    assert(selected.expiry_s);contains(*selected.expiry_s,2.35);
    publication.publication.ns=2400000000;
    selected={};
    assert(d::publication_patch(engine,publication,patch,&independent,&selected));
    assert(selected.method==r::SelectedTempoMethod::None && selected.timing_status==r::TemporalStatus::ProvedStale);
    assert(!selected.bpm);
    publication.publication.ns=2200000000;
    auto foreign=independent;foreign.source_epoch=8;
    assert(d::publication_patch(engine,publication,patch,&foreign,&selected));
    assert(selected.method==r::SelectedTempoMethod::None && !selected.bpm);
    engine.primary_conflict=true;
    selected={};
    assert(d::publication_patch(engine,publication,patch,&independent,&selected));
    assert(selected.method==r::SelectedTempoMethod::None && selected.timing_status==r::TemporalStatus::CertifiedFresh &&
        selected.timing_reason==r::TemporalReason::None && selected.rejection==r::SelectedTempoRejection::StreamingConflict && !selected.bpm);
}
}
int main() {
    publication_moves_age_without_rewriting_support_or_ready();
    cached_required_dependency_expires_the_current_answer();
    age_straddle_is_uncertified_and_not_stale();
    fresh_forecast_lead_straddle_retains_candidate_without_nextbeat();
    definite_lead_violation_is_late_and_keeps_nominal_candidate();
    interval_horizon_is_distinct_from_nominal_strict_future();
    known_witness_and_equality_have_directional_meaning();
    historical_policy_is_distinct_from_current_answer_expiry();
    derived_formation_retains_current_expiry_and_both_endpoint_roles();
    derived_formation_preserves_unknown_and_failed_current_proof();
    none_and_known_zero_do_not_share_presence();
    foreign_or_failed_samples_do_not_borrow_the_pinned_epoch();
    required_tempo_expiry_is_not_erased_by_a_fresh_local_grid();
    required_closure_is_checked_again_at_consumer_visibility();
    newer_tempo_does_not_relabel_cached_grid_provenance();
    unsupported_nonzero_age_does_not_certify_numeric_zero();
    strict_and_diagnostic_ticks_share_arithmetic_and_keep_their_conventions();
    sample_relative_grid_uses_raw_frontier_and_keeps_observation_time();
    dependency_flags_require_known_verified_fields();
    strict_forecast_brackets_ticks_after_quotient_rounding();
    alternate_grid_keeps_its_proof_and_only_first_successor();
    alternate_grid_rejects_unbound_or_reversed_receipts();
    alternate_grid_certifies_against_exact_sample_deadline();
    selected_tempo_keeps_streaming_priority_and_its_own_immutable_expiry();
}
