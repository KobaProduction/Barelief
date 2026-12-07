#pragma once
#include "streaming_btrack_owner.h"
#include <algorithm>
#include <bit>

namespace dataflow_runtime::detail {
bool compatible_alternate_grid_route(const domain::NumericProcessingGraph&,const NumericRuntimeProfile&) noexcept;
// Serialized on the graph owner. Workers only receive a bounded owned copy.
class StreamingAlternateGrid {
    using Stamp=signal_contracts::FrameStamp;
    using Input=dsp_kernels::rhythm::AlternateGridInput;
    using Dependency=dsp_kernels::rhythm::DependencyTiming;
    using Energy=dsp_kernels::rhythm::EnergyPhaseInput;
    static constexpr auto rate=signal_contracts::streaming_rhythm_profile::analysis_rate_hz;
    static constexpr auto window=signal_contracts::streaming_rhythm_profile::fft_size;
    static constexpr auto hop=signal_contracts::streaming_rhythm_profile::hop_samples;
    static constexpr auto rms_block=signal_contracts::streaming_rhythm_profile::rms_block_samples;
    struct Key {
        std::uint64_t marker,invocation,ingress,context;
        std::uint64_t delivery_revision,delivery_epoch,revision,epoch,generation,producer,sequence,source_sequence;
        std::uint64_t marker_revision,marker_epoch,marker_generation,marker_producer,marker_sequence,marker_source_sequence;
        std::int64_t sample;
        bool operator==(const Key&) const noexcept=default;
    };
public:
    StreamingAlternateGrid(StreamingAlternateGridBinding binding,domain::NodeId analyzer) noexcept:binding_(binding),analyzer_(analyzer){}
    bool matches(domain::PortIdentity output) const noexcept {
        return output.node==binding_.decision_node && (output.port==0 || output.port==8);
    }
    void source(const Stamp& frame,std::uint64_t ingress) noexcept {
        const auto end=sample_end(frame);
        if(!end || frame.discontinuity || !same_source(frame) ||
            (source_available_ && std::uint64_t(frame.sample_begin)!=raw_end_))invalidate(ingress);
        raw_epoch_=frame.epoch;raw_generation_=frame.generation;
        raw_producer_=frame.producer_epoch;raw_revision_=frame.graph_revision;
        source_available_=end.has_value();
        raw_end_=end.value_or(0);
    }
    void missing(std::uint64_t ingress) noexcept {source_available_=false;invalidate(ingress);}
    void observe(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,std::uint64_t context,
        std::uint64_t ingress,std::uint64_t invocation) noexcept {
        if(!source_available_ || ingress<first_ingress_)return;
        const auto bit=read_bit(event);
        if(!bit || !valid_window(event,port)) {invalidate(ingress);return;}
        const auto key=make_key(event,context,ingress,invocation);
        if(!start_or_match(key))return;
        if(collect_flag(event.identity.port,*bit,key.ingress))commit(event,port,key);
    }
    std::optional<Input> freeze(domain::NodeId analyzer,const Energy* energy,const Dependency& trigger,
        const Stamp& observation) noexcept {
        if(analyzer!=analyzer_)return {};
        if(!valid_energy(energy,trigger,observation)) {forget_activity();return {};}
        const auto median=period();
        const auto active=update_activity(*energy,median);
        if(!active || !binding_.select || !median || !anchors_precede(trigger,observation))return {};
        return Input{anchors_,observation.epoch,rate};
    }
private:
    bool collect_flag(domain::PortId port,bool bit,std::uint64_t ingress) noexcept {
        const unsigned mask=port==0?1:2;
        if(received_&mask){invalidate(ingress);return false;}
        received_|=mask;
        if(bit)values_|=mask;
        return received_==3;
    }
    static std::optional<std::uint64_t> sample_end(const Stamp& frame) noexcept {
        if(!frame.available || !frame.has_sample_interval || frame.sample_begin<0 || !frame.sample_count ||
            frame.timestamp_ticks!=frame.sample_begin ||
            frame.sample_count>std::uint64_t(INT64_MAX)-std::uint64_t(frame.sample_begin))return {};
        return std::uint64_t(frame.sample_begin)+frame.sample_count;
    }
    bool same_source(const Stamp& frame) const noexcept {
        return frame.epoch==raw_epoch_ && frame.generation==raw_generation_ &&
            frame.producer_epoch==raw_producer_ && frame.graph_revision==raw_revision_;
    }
    static Key make_key(const NumericPortFrameView& event,std::uint64_t context,std::uint64_t ingress,
        std::uint64_t invocation) noexcept {
        const auto& s=event.frame.stamp;
        const auto& w=event.causal_frame;
        return {event.causal_ticket,invocation,ingress,context,event.delivery.graph_revision,event.delivery.epoch,
            s.graph_revision,s.epoch,s.generation,s.producer_epoch,s.sequence,s.source_sequence,
            w.graph_revision,w.epoch,w.generation,w.producer_epoch,w.sequence,w.source_sequence,w.sample_begin};
    }
    static std::optional<bool> read_bit(const NumericPortFrameView& event) noexcept {
        using namespace signal_contracts;
        const auto* payload=std::get_if<NumericView>(&event.frame.payload);
        if(event.status!=Status::ok || !event.frame.stamp.available || !payload || payload->semantic_silence ||
            !payload->contract || payload->contract->shape.rank!=Rank::Scalar)return {};
        const bool beat=event.identity.port==0;
        std::uint64_t bits=0;
        if(load_bits(*payload,{0,0,0},beat?DType::Float32:DType::UInt8,bits)!=Status::ok)return {};
        if(bits==0)return false;
        if(bits==(beat?std::bit_cast<std::uint32_t>(1.0F):1U))return true;
        return {};
    }
    bool valid_window(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port) const noexcept {
        const auto& w=event.causal_frame;
        const auto& s=event.frame.stamp;
        const auto* output=std::get_if<signal_contracts::NumericContract>(&event.contract);
        return event.causal_ticket && output && output->clock.sample_rate==rate &&
            output->clock.domain==port.source_clock_domain && output->clock.tick_seconds==signal_contracts::Ratio{1,rate} &&
            w.available && w.has_sample_interval && w.sample_begin>=0 && w.sample_count==window &&
            w.timestamp_ticks==w.sample_begin && s.timestamp_ticks==w.timestamp_ticks &&
            (!w.discontinuity || w.sample_begin==0) && (!s.discontinuity || w.sample_begin==0) &&
            w.epoch==raw_epoch_ && w.epoch==port.timing.policy.mapping.source_epoch && s.epoch==w.epoch &&
            s.graph_revision==w.graph_revision;
    }
    bool start_or_match(const Key& key) noexcept {
        if(key_ && *key_==key)return received_!=3;
        if(key_ && (received_!=3 || key.marker<=key_->marker || key.sample-key_->sample!=std::int64_t(hop) ||
            key.context!=key_->context || key.marker_generation!=key_->marker_generation ||
            key.marker_producer!=key_->marker_producer || key.generation!=key_->generation ||
            key.producer!=key_->producer || key.delivery_epoch!=key_->delivery_epoch ||
            key.delivery_revision!=key_->delivery_revision)) {
            invalidate(key.ingress);
            return false;
        }
        key_=key;received_=values_=0;
        return true;
    }
    void invalidate(std::uint64_t ingress) noexcept {
        first_ingress_=ingress;key_.reset();received_=values_=0;
        forget_activity();
    }
    void forget_activity() noexcept {count_=0;activity_period_=0;last_positive_end_=0;accept_anchors_=false;}
    void commit(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,const Key& key) noexcept {
        if(!(values_&2)){count_=0;return;}
        if(values_!=3 || !accept_anchors_)return;
        const auto anchor=committed_anchor(event,port,key);
        if(!anchor){invalidate(key.ingress);return;}
        if(count_==anchors_.size())std::shift_left(anchors_.begin(),anchors_.end(),1);
        else ++count_;
        anchors_[count_-1]=*anchor;
    }
    static std::optional<dsp_kernels::rhythm::AlternateGridAnchor> committed_anchor(const NumericPortFrameView& event,
        const StreamingRhythmTimingPort& port,const Key& key) noexcept {
        Dependency proof;
        if(!key.invocation || !btrack_source_proof(port,event.causal_frame,key.context,key.ingress,proof))return {};
        const auto stored=btrack_ready(port,proof);
        if(!stored)return {};
        return dsp_kernels::rhythm::AlternateGridAnchor{std::uint64_t(key.sample),proof,*stored};
    }
    std::optional<std::uint64_t> period() const noexcept {
        if(count_!=anchors_.size())return {};
        return dsp_kernels::rhythm::median_beat_interval_samples(
            {anchors_[0].sample,anchors_[1].sample,anchors_[2].sample,anchors_[3].sample});
    }
    bool valid_energy(const Energy* energy,const Dependency& trigger,const Stamp& observation) const noexcept {
        return source_available_ && !observation.discontinuity && observation.epoch==raw_epoch_ &&
            dsp_kernels::rhythm::complete_dependency(trigger) && trigger.ticket>=first_ingress_ &&
            energy && energy->source_epoch==observation.epoch && !energy->energies.empty() &&
            energy->dependency.context_generation==trigger.context_generation &&
            energy->dependency.mapping_ref==trigger.mapping_ref && energy->dependency.ticket<=trigger.ticket &&
            energy->raw_end==trigger.accepted_source_end/rms_block*rms_block;
    }
    bool update_activity(const Energy& energy,std::optional<std::uint64_t> median) noexcept {
        if(energy.energies.back()>0){
            accept_anchors_=true;
            if(energy.raw_end>last_positive_end_){
                last_positive_end_=energy.raw_end;
                if(median)activity_period_=*median;
            }
            return true;
        }
        // While PCM is zero, later periodic BTrack ticks cannot grow this horizon.
        const auto lookback=activity_period_/3*4+(activity_period_%3*4)/3;
        const auto count=std::min<std::uint64_t>(lookback/rms_block,energy.energies.size());
        if(count && std::ranges::any_of(energy.energies.last(std::size_t(count)),[](double value){return value>0;}))return true;
        forget_activity();
        return false;
    }
    bool anchors_precede(const Dependency& trigger,const Stamp& observation) const noexcept {
        return observation.timestamp_ticks>=0 && anchors_.back().sample<=std::uint64_t(observation.timestamp_ticks) &&
            std::ranges::all_of(anchors_,[&](const auto& a){
                return a.dependency.context_generation==trigger.context_generation && a.dependency.mapping_ref==trigger.mapping_ref &&
                    a.dependency.ticket>=first_ingress_ && a.dependency.ticket<=trigger.ticket &&
                    a.dependency.accepted_source_end<=trigger.accepted_source_end;
            });
    }
    StreamingAlternateGridBinding binding_;
    domain::NodeId analyzer_;
    std::optional<Key> key_;
    decltype(Input::anchors) anchors_{};
    std::uint64_t first_ingress_=0,raw_epoch_=0,raw_generation_=0,raw_producer_=0,raw_revision_=0,raw_end_=0;
    std::uint64_t activity_period_=0,last_positive_end_=0;
    std::size_t count_=0;
    unsigned received_=0,values_=0;
    bool source_available_=false,accept_anchors_=false;
};
}
