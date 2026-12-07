#include "streaming_pcm_evidence_state.h"
#include <domain/music/rhythm_projection.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <QJsonArray>
#include <algorithm>
#include <bit>
#include <cmath>

namespace rhythm_replay::detail {
namespace {
using namespace signal_contracts;
constexpr auto block_samples=streaming_rhythm_profile::rms_block_samples;
constexpr auto raw_rate=streaming_rhythm_profile::source_rate_hz;
constexpr auto phase_rate=raw_rate/block_samples;
constexpr double hop_s=1./phase_rate;
constexpr auto history_blocks=streaming_rhythm_profile::rms_history_blocks;
constexpr auto minimum_coherence=.65;
constexpr auto maximum_age=dsp_kernels::rhythm::Config{}.max_age_s;
std::optional<double> energy(const dataflow_runtime::NumericPortFrameView& event,std::string_view clock_domain) noexcept {
    const auto* view=std::get_if<NumericView>(&event.frame.payload);
    if(event.status!=Status::ok || !view || !view->contract || view->semantic_silence ||
       view->contract->shape.rank!=Rank::Scalar || view->contract->clock.domain!=clock_domain ||
       view->contract->clock.sample_rate!=raw_rate || view->contract->clock.tick_seconds!=Ratio{1,raw_rate})return {};
    std::uint64_t bits=0;
    if(load_bits(*view,{0,0,0},DType::Float32,bits)!=Status::ok)return {};
    const auto rms=double(std::bit_cast<float>(std::uint32_t(bits)));
    if(!std::isfinite(rms) || rms<0 || rms>1)return {};
    return rms*rms;
}
bool exact_replay_mapping(const StreamingEvidenceState& state) noexcept {
    return state.settings.timing_policy && dsp_kernels::rhythm::exact_source_mapping(state.settings.timing_policy->mapping);
}
struct Proposal {
    double period,bpm,t_obs;
};
std::optional<Proposal> proposal(std::span<const std::uint64_t> row,double source_end_s) noexcept {
    const auto bpm=decision_float64(row[1]),period=decision_float64(row[2]);
    const auto ioi=decision_float64(row[4]),acf=decision_float64(row[5]),t_obs=decision_float64(row[8]);
    // p13 has a homogeneous Float64 table. Its only mask field is the
    // presence of the source observation timestamp.
    if(decision_float64(row[0])!=1. || !std::isfinite(bpm) || !(bpm>0) || !std::isfinite(period) || !(period>0) ||
       !std::isfinite(ioi) || !std::isfinite(acf) || !(ioi>0 || acf>0) || !std::isfinite(t_obs) ||
       t_obs<0 || t_obs>source_end_s || source_end_s-t_obs>maximum_age)return {};
    return Proposal{period,bpm,t_obs};
}
constexpr auto proposal_width=domain::rhythm_projection::alternatives.size();
constexpr auto proposal_capacity=std::tuple_size_v<decltype(StreamingDecisionFrameRecord::alternatives)>/proposal_width;
struct AdmittedProposals {
    std::array<double,proposal_capacity> periods{};
    std::array<std::size_t,proposal_capacity> ranks{};
    std::size_t size=0;
};
auto proposal_row(const StreamingDecisionFrameRecord& decision,std::size_t rank) noexcept {
    return std::span(decision.alternatives).subspan(rank*proposal_width,proposal_width);
}
AdmittedProposals admit_proposals(const StreamingDecisionFrameRecord& decision,std::size_t candidates,
    double source_end_s) noexcept {
    AdmittedProposals result;
    for(std::size_t rank=0;rank<std::min(candidates,proposal_capacity);++rank){
        const auto candidate=proposal(proposal_row(decision,rank),source_end_s);
        if(!candidate)continue;
        result.periods[result.size]=candidate->period;
        result.ranks[result.size++]=rank;
    }
    return result;
}
QString exact(std::uint64_t value) {return QString::number(value);}
}
StreamingEnergyPhase::StreamingEnergyPhase(const StreamingEvidenceSettings& settings)
    :energies_(std::size_t(settings.intended_source_samples/block_samples)),blocks_(energies_.size()),
     settings_(*settings.energy_phase) {}

std::optional<std::size_t> StreamingEnergyPhase::block_index(const FrameStamp& stamp,std::uint64_t epoch) const noexcept {
    if(!stamp.available || !stamp.has_sample_interval || stamp.epoch!=epoch || stamp.sample_count!=block_samples ||
       stamp.sample_begin<0 || stamp.timestamp_ticks!=stamp.sample_begin || stamp.sample_begin%block_samples ||
       (stamp.discontinuity && stamp.sample_begin>0) || stamp.frequency_dependent_latency ||
       stamp.latency_seconds.numerator!=0)return {};
    const auto index=std::uint64_t(stamp.sample_begin)/block_samples;
    if(index>=blocks_.size())return {};
    return std::size_t(index);
}
void StreamingEnergyPhase::observe(const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& receipt,
    const StreamingEvidenceState& state) noexcept {
    if(assessment_.analysis_version || event.direction!=domain::PortDirection::Output ||
       event.identity.node!=settings_.rms_node || event.identity.port!=0 || !receipt.ingress_ticket || !receipt.producer_invocation ||
       !*receipt.ingress_ticket || !*receipt.producer_invocation || !exact_replay_mapping(state))return;
    const auto index=block_index(event.frame.stamp,state.settings.source_clock_epoch);
    if(!index)return;
    retain_block(*index,event,receipt,state);
}
void StreamingEnergyPhase::retain_block(std::size_t index,const dataflow_runtime::NumericPortFrameView& event,
    const StreamingPublicationReceipt& receipt,const StreamingEvidenceState& state) noexcept {
    auto& block=blocks_[index];
    if(block.ingress || block.invalid){block.invalid=true;return;}
    const auto ingress=state.ledger->find(receipt.prepared_context_generation,*receipt.ingress_ticket);
    const auto value=energy(event,state.settings.source_clock_domain);
    if(!ingress || ingress->offer_flags!=7 || ingress->offer_reason || ingress->accepted_source_end<(index+1)*block_samples || !value){
        block.invalid=true;return;
    }
    energies_[index]=*value;
    block={ingress->ticket,*receipt.producer_invocation,ingress->accepted_source_end,ingress->offer_monotonic_ns};
    const auto now=sample_receiver_clock(state,event.frame.stamp.epoch,block.offered_ns);
    if(now)block.ready_ns=*now;
    else block.invalid=true;
}
bool StreamingEnergyPhase::support_available(std::size_t first,std::size_t end,std::uint64_t trigger,
    std::uint64_t receiver) noexcept {
    std::uint64_t latest=0;
    for(auto at=first;at<end;++at){
        const auto& block=blocks_[at];
        if(block.invalid || !block.ingress || !block.ready_ns || block.ready_ns>receiver || block.trigger_end>trigger)return false;
        latest=std::max(latest,block.ready_ns);
    }
    assessment_.support_begin=first*block_samples;assessment_.support_end=end*block_samples;
    assessment_.rms_ready_ns=latest;
    return true;
}
void StreamingEnergyPhase::fit(std::uint64_t receiver,std::uint64_t trigger,const StreamingDecisionFrameRecord& decision,
    const StreamingFrameRecord& frame) noexcept {
    const auto end=std::min(std::size_t(trigger/block_samples),blocks_.size());
    const auto first=end-std::min(end,history_blocks);
    if(end-first<4 || !support_available(first,end,trigger,receiver)){assessment_.reason="incomplete_pcm_support";return;}
    if(frame.status[1] || !(frame.available_mask&2) || frame.shapes[1][1]!=proposal_width){
        assessment_.reason="period_proposals_unavailable";return;
    }
    assessment_.reason="no_supported_phase";
    const auto source_end_s=double(trigger)/raw_rate;
    const auto admitted=admit_proposals(decision,frame.shapes[1][0],source_end_s);
    const auto selected=dsp_kernels::rhythm::select_energy_phase(std::span(energies_).subspan(first,end-first),
        std::span(admitted.periods).first(admitted.size),(double(first)+.5)*hop_s,phase_rate,minimum_coherence);
    if(!selected || source_end_s-(double(first+selected->phase.last_change_index)+.5)*hop_s>maximum_age)return;
    save_fit(decision,admitted.ranks[selected->proposal_index],source_end_s,selected->phase);
}
void StreamingEnergyPhase::save_fit(const StreamingDecisionFrameRecord& decision,std::size_t rank,double source_end_s,
    const dsp_kernels::rhythm::EnergyPhase& phase) noexcept {
    const auto candidate=proposal(proposal_row(decision,rank),source_end_s);
    if(!candidate)return;
    assessment_.rank=rank+1;
    assessment_.period_s=candidate->period;assessment_.bpm=candidate->bpm;
    assessment_.candidate_t_obs_s=candidate->t_obs;assessment_.phase=phase;
}
void StreamingEnergyPhase::assess(const StreamingEvidenceState& state,const StreamingFrameRecord& frame,const StreamingTimingFrameRecord& timing,
    const StreamingDecisionFrameRecord& decision) noexcept {
    if(assessment_.analysis_version || !(frame.flags&HasReceiverAcceptance) || frame.dependency[1]<settings_.requested_raw_end ||
       !exact_replay_mapping(state))return;
    const auto& key=timing.outcome.header;
    assessment_.analysis_version=key.analysis_version;assessment_.invocation=key.producer_invocation;
    assessment_.epoch=frame.key[0];assessment_.trigger_end=frame.dependency[1];assessment_.receiver_ns=frame.receiver_acceptance_ns;
    fit(frame.receiver_acceptance_ns,frame.dependency[1],decision,frame);
    finish_assessment(state);
}
void StreamingEnergyPhase::finish_assessment(const StreamingEvidenceState& state) noexcept {
    const auto ready=sample_receiver_clock(state,assessment_.epoch,assessment_.receiver_ns);
    if(!ready){assessment_.phase.reset();assessment_.reason="result_clock_unavailable";return;}
    assessment_.result_ready_ns=*ready;
    if(!assessment_.phase)return;
    const auto ready_s=double(*ready-state.settings.timing_policy->mapping.monotonic_origin_ns)/1e9;
    const auto last_center=(double(assessment_.support_begin/block_samples+assessment_.phase->last_change_index)+.5)*hop_s;
    if(ready_s-std::min(assessment_.candidate_t_obs_s,last_center)>maximum_age){
        assessment_.phase.reset();assessment_.reason="stale_support";return;
    }
    assessment_.reason="conditional_phase";
}
std::size_t StreamingEnergyPhase::reserved_bytes() const noexcept {
    return sizeof(*this)+energies_.capacity()*sizeof(double)+blocks_.capacity()*sizeof(Block);
}
QJsonObject StreamingEnergyPhase::report() const {
    const auto& a=assessment_;
    QJsonObject header{{"method","pcm-block-rms-rise-phase.v1"},{"block_samples",int(block_samples)},
        {"source_rate",int(raw_rate)},{"minimum_coherence",minimum_coherence},{"maximum_support_blocks",int(history_blocks)},
        {"maximum_support_age_s",maximum_age},
        {"requested_trigger_raw_at_or_after",exact(settings_.requested_raw_end)},{"status",a.reason},
        {"reserved_bytes",qint64(reserved_bytes())}};
    if(!a.analysis_version)return header;
    header["checkpoint"]=QJsonObject{{"analysis_version",exact(a.analysis_version)},{"producer_invocation",exact(a.invocation)},
        {"source_epoch",exact(a.epoch)},{"trigger_accepted_source_end",exact(a.trigger_end)},{"receiver_acceptance_ns",exact(a.receiver_ns)},
        {"result_ready_ns",a.result_ready_ns?QJsonValue(exact(a.result_ready_ns)):QJsonValue(QJsonValue::Null)}};
    if(a.support_end){
        const auto& last=blocks_[std::size_t(a.support_end/block_samples-1)];
        header["pcm_support"]=QJsonObject{{"raw_begin",exact(a.support_begin)},{"raw_end_exclusive",exact(a.support_end)},
            {"rms_ready_ns",exact(a.rms_ready_ns)},{"last_block_ingress_ticket",exact(last.ingress)},
            {"last_block_producer_invocation",exact(last.invocation)},{"last_block_trigger_end",exact(last.trigger_end)},
            {"last_block_source_offer_ns",exact(last.offered_ns)},{"last_block_ready_ns",exact(last.ready_ns)}};
    }
    if(!a.phase)return header;
    const auto& p=*a.phase;
    const auto last=a.support_begin/block_samples+p.last_change_index;
    header["candidate"]=QJsonObject{{"p13_rank",qint64(a.rank)},{"bpm",a.bpm},{"period_s",a.period_s},{"candidate_t_obs_s",a.candidate_t_obs_s},
        {"nominal_phase_s",p.phase_s},{"coherence_p_over_2",p.coherence[0]},{"coherence_p",p.coherence[1]},{"coherence_2p",p.coherence[2]},
        {"positive_changes",qint64(p.positive_changes)},{"last_positive_raw_end_exclusive",exact((last+1)*block_samples)},
        {"last_positive_center_s",(double(last)+.5)*hop_s}};
    return header;
}
}
