#pragma once
#include "streaming_btrack_owner.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace dataflow_runtime::detail {
bool compatible_selected_tempo_route(const domain::NumericProcessingGraph&,const NumericRuntimeProfile&) noexcept;

class StreamingSelectedTempo {
    using Stamp=signal_contracts::FrameStamp;
    using Energy=dsp_kernels::rhythm::EnergyPhaseInput;
    using Dependency=dsp_kernels::rhythm::DependencyTiming;
    using Witness=dsp_kernels::rhythm::TempoUpdateWitness;
    using SourceStatus=StreamingTempoSourceStatus;
    static constexpr auto rms_block=signal_contracts::streaming_rhythm_profile::rms_block_samples;
    static constexpr auto rate=signal_contracts::streaming_rhythm_profile::analysis_rate_hz;
    static constexpr auto window_samples=signal_contracts::streaming_rhythm_profile::fft_size;
    static constexpr auto hop=signal_contracts::streaming_rhythm_profile::hop_samples;
    struct Scope {
        std::uint64_t epoch,generation,producer,revision;
        bool operator==(const Scope&) const noexcept=default;
    };
    struct Key {
        Scope scope;
        std::uint64_t sequence,source_sequence;
        std::int64_t sample;
        bool operator==(const Key&) const noexcept=default;
    };
    struct Step {
        Key window;
        std::uint64_t marker,context,ticket,invocation,delivery_revision,delivery_epoch;
        bool operator==(const Step&) const noexcept=default;
    };
    using Alternate=dsp_kernels::rhythm::AlternateTempoInput;
    struct Comb {Key origin; Witness proof; StreamingTempoWitnessKey key;};
    struct Update {Alternate proof;StreamingTempoWitnessKey comb_key,update_key;};
    struct Pair {Step step; std::optional<float> legacy,updated; std::optional<Key> comb;};
public:
    StreamingSelectedTempo(StreamingSelectedTempoBinding route,domain::NodeId analyzer) noexcept:route_(route),analyzer_(analyzer){}
    bool matches(domain::PortIdentity output) const noexcept {
        return (output.node==route_.comb_node && output.port==0) ||
            (output.node==route_.decision_node && (output.port==1 || output.port==9));
    }
    void source(const Stamp& frame,std::uint64_t ingress) noexcept {
        const auto end=sample_end(frame);
        const auto scope=scope_of(frame);
        if(!first_ingress_ && end)first_ingress_=ingress;
        else if(!end || frame.discontinuity || scope_!=scope || (raw_end_ && raw_end_!=std::uint64_t(frame.sample_begin)))
            reset(ingress,SourceStatus::Discontinuity);
        scope_=scope;
        raw_end_=end.value_or(0);
    }
    void missing(std::uint64_t ingress) noexcept {raw_end_=0;reset(ingress,SourceStatus::Discontinuity);}
    void observe(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,std::uint64_t context,
        std::uint64_t ingress,std::uint64_t invocation) noexcept {
        if(!raw_end_ || ingress<first_ingress_)return;
        if(event.status==signal_contracts::Status::unavailable && !event.frame.stamp.available && event.identity.port!=1)return;
        if(!valid_window(event,port) || !invocation){reset(ingress,SourceStatus::InvalidUpdate);return;}
        if(event.identity.node==route_.comb_node){observe_comb(event,port,context,ingress,invocation);return;}
        const auto step=make_step(event,context,ingress,invocation);
        begin_pair(step);
        capture_decision(event,port,step);
    }
    StreamingTempoSelectionReceipt freeze(domain::NodeId analyzer,const Energy* energy,const Dependency& trigger) noexcept {
        StreamingTempoSelectionReceipt out;
        if(analyzer!=analyzer_)return out;
        out.alternate_status=activity(energy,trigger);
        if(out.alternate_status!=SourceStatus::Available)return out;
        const auto* update=qualified_update(*energy,trigger);
        out.alternate_status=update?SourceStatus::Available:absent_update_status();
        if(update){
            out.alternate=update->proof;
            out.comb_key=update->comb_key;out.update_key=update->update_key;
        }
        return out;
    }
private:
    SourceStatus absent_update_status() const noexcept {
        return status_==SourceStatus::Available?SourceStatus::NoUpdate:status_;
    }
    static Scope scope_of(const Stamp& stamp) noexcept {
        return {stamp.epoch,stamp.generation,stamp.producer_epoch,stamp.graph_revision};
    }
    static Key key_of(const Stamp& stamp) noexcept {
        return {scope_of(stamp),stamp.sequence,stamp.source_sequence,stamp.timestamp_ticks};
    }
    static Step make_step(const NumericPortFrameView& event,std::uint64_t context,std::uint64_t ingress,
        std::uint64_t invocation) noexcept {
        return {key_of(event.causal_frame),event.causal_ticket,context,ingress,invocation,event.delivery.graph_revision,event.delivery.epoch};
    }
    static std::optional<std::uint64_t> sample_end(const Stamp& frame) noexcept {
        if(!frame.available || !frame.has_sample_interval || frame.sample_begin<0 || !frame.sample_count ||
            frame.timestamp_ticks!=frame.sample_begin ||
            frame.sample_count>std::uint64_t(INT64_MAX)-std::uint64_t(frame.sample_begin))return {};
        return std::uint64_t(frame.sample_begin)+frame.sample_count;
    }
    bool valid_window(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port) const noexcept {
        using namespace signal_contracts;
        const auto& window=event.causal_frame;
        const auto& stamp=event.frame.stamp;
        const auto* value=std::get_if<NumericContract>(&event.contract);
        return event.causal_ticket && event.status==Status::ok && stamp.available && value &&
            value->clock.sample_rate==rate && value->clock.tick_seconds==Ratio{1,rate} &&
            value->clock.domain==port.source_clock_domain && sample_end(window) && window.sample_count==window_samples &&
            window.sample_begin%hop==0 && scope_of(window)==scope_ && scope_of(stamp)==scope_ &&
            (stamp.timestamp_ticks==window.timestamp_ticks ||
                (event.identity.node==route_.decision_node && event.identity.port==9 && stamp.timestamp_ticks<window.timestamp_ticks));
    }
    static std::optional<Witness> witness(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,
        std::uint64_t context,std::uint64_t ingress) noexcept {
        Dependency proof;
        if(!btrack_source_proof(port,event.causal_frame,context,ingress,proof))return {};
        const auto ready=btrack_ready(port,proof);
        if(!ready)return {};
        return Witness{std::uint64_t(event.causal_frame.sample_begin),proof,*ready};
    }
    void observe_comb(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,std::uint64_t context,
        std::uint64_t ingress,std::uint64_t invocation) noexcept {
        const auto proof=witness(event,port,context,ingress);
        if(!proof){reset(ingress,SourceStatus::InvalidUpdate);return;}
        comb_[next_comb_]={key_of(event.frame.stamp),*proof,{invocation,event.causal_ticket}};
        next_comb_=(next_comb_+1)%comb_.size();
    }
    void begin_pair(const Step& step) noexcept {
        if(pair_ && pair_->step==step)return;
        if(pair_ && (pair_->updated || step.marker<=pair_->step.marker || step.window.sample-pair_->step.window.sample!=hop ||
            step.context!=pair_->step.context || step.delivery_revision!=pair_->step.delivery_revision ||
            step.delivery_epoch!=pair_->step.delivery_epoch)){
            reset(step.ticket,SourceStatus::InvalidUpdate);
        }
        pair_=Pair{step,{},{},{}};
    }
    static std::optional<float> bpm(const NumericPortFrameView& event) noexcept {
        using namespace signal_contracts;
        const auto* value=std::get_if<NumericView>(&event.frame.payload);
        float result=0;
        if(!value || value->semantic_silence || load_element(*value,{},result)!=Status::ok ||
            !std::isfinite(result) || result<=0)return {};
        return result;
    }
    void capture_decision(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,const Step& step) noexcept {
        const auto value=bpm(event);
        auto& pending=event.identity.port==1?pair_->legacy:pair_->updated;
        if(pending || !value){reset(step.ticket,SourceStatus::InvalidUpdate);return;}
        pending=value;
        if(event.identity.port==9)pair_->comb=key_of(event.frame.stamp);
        if(pair_->legacy && pair_->updated)commit_update(event,port,step);
    }
    const Comb* find_comb() const noexcept {
        if(!pair_->comb)return nullptr;
        const auto found=std::ranges::find_if(comb_,[&](const auto& entry){return entry && entry->origin==*pair_->comb;});
        return found==comb_.end()?nullptr:&**found;
    }
    void commit_update(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,const Step& step) noexcept {
        const auto* comb=find_comb();
        const auto proof=witness(event,port,step.context,step.ticket);
        if(!comb || !proof || *pair_->updated!=*pair_->legacy || !ordered(*proof,comb->proof) ||
            (last_comb_ && comb->proof.sample<=*last_comb_)) {
            reset(step.ticket,SourceStatus::InvalidUpdate);return;
        }
        last_comb_=comb->proof.sample;
        update_=Update{{*pair_->updated,scope_.epoch,comb->proof,*proof},comb->key,{step.invocation,step.marker}};
        pair_->updated.reset();
        status_=SourceStatus::Available;
    }
    static bool ordered(const Witness& update,const Witness& comb) noexcept {
        return update.sample>=comb.sample && update.ready.ns>=comb.ready.ns &&
            witnesses(comb.dependency,update.dependency);
    }
    static bool witnesses(const Dependency& first,const Dependency& last) noexcept {
        return first.context_generation==last.context_generation && first.mapping_ref==last.mapping_ref &&
            first.ticket<=last.ticket && first.accepted_source_end<=last.accepted_source_end &&
            first.source_offer_ns<=last.source_offer_ns;
    }
    SourceStatus activity(const Energy* energy,const Dependency& trigger) noexcept {
        if(!raw_end_ || trigger.ticket<first_ingress_)return SourceStatus::Discontinuity;
        if(!energy || energy->energies.empty() || energy->source_epoch!=scope_.epoch || !dsp_kernels::rhythm::complete_dependency(trigger) ||
            !witnesses(energy->dependency,trigger) ||
            energy->raw_end!=trigger.accepted_source_end/rms_block*rms_block)return SourceStatus::MissingPcm;
        if(energy->energies.back()>0)return SourceStatus::Available;
        update_.reset();
        status_=SourceStatus::ZeroPcm;
        return status_;
    }
    static std::optional<bool> positive_block(const Energy& energy,const Witness& support) noexcept {
        const auto end=support.dependency.accepted_source_end/rms_block*rms_block;
        if(end<=energy.raw_begin || end>energy.raw_end)return {};
        return energy.energies[std::size_t((end-energy.raw_begin)/rms_block-1)]>0;
    }
    const Update* qualified_update(const Energy& energy,const Dependency& trigger) noexcept {
        if(!update_ || !witnesses(update_->proof.update.dependency,trigger))return nullptr;
        const auto comb=positive_block(energy,update_->proof.comb);
        const auto applied=positive_block(energy,update_->proof.update);
        if(comb && applied && *comb && *applied)return &*update_;
        update_.reset();
        status_=comb && applied?SourceStatus::ZeroPcm:SourceStatus::MissingPcm;
        return nullptr;
    }
    void reset(std::uint64_t ingress,SourceStatus status) noexcept {
        first_ingress_=ingress;status_=status;
        pair_.reset();update_.reset();last_comb_.reset();comb_.fill(std::nullopt);
    }
    StreamingSelectedTempoBinding route_;
    domain::NodeId analyzer_;
    Scope scope_{};
    std::array<std::optional<Comb>,4> comb_;
    std::optional<Pair> pair_;
    std::optional<Update> update_;
    std::optional<std::uint64_t> last_comb_;
    std::uint64_t raw_end_=0,first_ingress_=0;
    std::size_t next_comb_=0;
    SourceStatus status_=SourceStatus::NoUpdate;
};
}
