#include "state.h"

namespace dsp_kernels::rhythm::detail {
namespace {
void record_support(ContextualAccentState& context,const ContextualAccentEvidence& current) noexcept {
    auto& output=context.output;
    output.t_support=current.support;
    auto support=current.lineage;
    for(std::size_t i=0;i<context.history.count;++i){
        const auto& past=context.history[i];
        output.supporting_events[i]=past.sequence;
        output.t_support=std::max(*output.t_support,past.support);
        support=join_lineage(support,past.lineage);
    }
    output.supporting_events[context.history.count]=current.sequence;
    output.source_offer_ns=support.source_data_ns;
    output.input_ready_ns=support.input_ns;
    context.required_attack_ready_ns=support.result_ns;
}
}
void ContextualAccentState::update_pending(const Frame& frame,const OnsetObservation& onset) noexcept {
    if(onset.pending_t_obs==frame.t_obs)pending=ContextualAccentAnchor{frame.sample_index,frame.t_obs};
    else if(!pending || onset.pending_t_obs!=pending->observed)pending.reset();
}

void ContextualAccentState::assess(const ContextualAccentEvidence& current,double horizon) noexcept {
    if(history.count!=4 || current.anchor.observed-history[0].anchor.observed>horizon)return;
    const auto median=median_beat_interval_samples({history[0].anchor.sample,history[1].anchor.sample,
        history[2].anchor.sample,history[3].anchor.sample});
    if(!median)return;
    const auto gap=current.anchor.sample-history.back().anchor.sample;
    output.salience=gap>*median?double(gap-*median)/(double(gap)+double(*median)):0.;
    output.status=gap>*median?ContextualAccentStatus::Predicted:ContextualAccentStatus::NoAccent;
    record_support(*this,current);
}

void ContextualAccentState::accept(const Event& event,const ContextualAccentAnchor& apex,
    const Lineage& lineage,double horizon) noexcept {
    output.status=ContextualAccentStatus::ContextUnavailable;
    output.event_sequence=event.sequence;
    output.t_obs=event.observation.t_obs;
    if(event.observation.t_obs!=apex.observed || !event.observation.t_support || !complete_lineage(lineage)){
        history.clear();return;
    }
    output.window_start_sample=apex.sample;
    if(history.count && (history.back().anchor.sample>=apex.sample || history.back().anchor.observed>=apex.observed))
        history.clear();
    const ContextualAccentEvidence current{apex,event.sequence,*event.observation.t_support,lineage};
    assess(current,horizon);
    history.push(current);
}
}
