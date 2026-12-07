#pragma once
#include <dataflow_runtime/runtime.h>
#include <dsp_kernels/energy_phase.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>

namespace dataflow_runtime::detail {
// A direct continuous profile must prove the same accepted RAW/RMS route as
// the typed preparation path before the scheduler allocates an owner.
bool compatible_continuous_pcm_energy_binding(const domain::NumericProcessingGraph&,const StreamingPcmEnergyBinding&,
    const StreamingRhythmTimingPort*) noexcept;
struct AcceptedLoopbackPcm {
    std::uint64_t segment=0,begin=0,end=0;
};

// The serialized graph owner fills the ring from the explicitly bound RMS
// output. Each admitted reader borrows an immutable window on its worker strand.
class StreamingPcmEnergy {
    using Policy=dsp_kernels::rhythm::BeatPhaseUpdate;
    using SourceProof=dsp_kernels::rhythm::DependencyTiming;
    using Ready=dsp_kernels::rhythm::StageReceipt;
    static constexpr auto capacity=signal_contracts::streaming_rhythm_profile::rms_history_blocks;
    static constexpr std::uint64_t block=signal_contracts::streaming_rhythm_profile::rms_block_samples;
    static constexpr auto rate=signal_contracts::streaming_rhythm_profile::source_rate_hz;
    struct TimedRow {
        std::uint64_t end=0,invocation=0;
        double energy=0;
        SourceProof source;
        Ready ready;
    };
    struct CaptureRow {
        std::uint64_t end=0,invocation=0;
        double energy=0;
        std::uint64_t capture_segment=0,capture_ticket=0;
    };
    using TimedRows=std::array<TimedRow,capacity>;
    using CaptureRows=std::array<CaptureRow,capacity>;
public:
    enum class Storage {Timed,SampleRelative};
    explicit StreamingPcmEnergy(StreamingPcmEnergyBinding,Storage=Storage::Timed);
    static std::size_t storage_bytes(Storage) noexcept;
    std::size_t owned_bytes() const noexcept;
    bool matches(std::int32_t node,std::uint16_t port) const noexcept {
        return binding_.rms_node==node && binding_.rms_port==port;
    }
    bool matches_source(std::int32_t node,std::uint16_t port) const noexcept {
        return binding_.raw_node==node && binding_.raw_port==port;
    }
    bool matches_analyzer(std::int32_t node) const noexcept {return binding_.analyzer_node==node;}
    bool capture_current(AcceptedLoopbackPcm source) const noexcept {
        return !source.segment || source.segment==capture_.segment;
    }
    bool has_active_capture() const noexcept {return capture_.segment!=0;}
    static std::optional<std::uint64_t> capture_end(const signal_contracts::FrameStamp&) noexcept;
    AcceptedLoopbackPcm accept_capture(const signal_contracts::FrameStamp&,std::uint64_t,bool) noexcept;
    void observe_capture(const NumericPortFrameView&,AcceptedLoopbackPcm,std::uint64_t,std::uint64_t) noexcept;
    const dsp_kernels::rhythm::SampleRelativeEnergyPhaseInput* freeze_capture(
        const signal_contracts::FrameStamp&,AcceptedLoopbackPcm,std::uint64_t) noexcept;
    static bool valid_contract(const signal_contracts::NumericContract& value) noexcept {
        using namespace signal_contracts;
        return value.dtype==DType::Float32 && value.shape.rank==Rank::Scalar &&
            value.clock.sample_rate==rate && value.clock.tick_seconds==Ratio{1,rate};
    }
    static bool matches_clock(const signal_contracts::ClockContract& raw,const signal_contracts::ClockContract& rms) noexcept {
        return raw.domain==rms.domain && raw.sample_rate==rms.sample_rate && raw.tick_seconds==rms.tick_seconds;
    }
    static bool valid_clock(const StreamingRhythmTimingPort& port) noexcept {
        const auto& m=port.timing.policy.mapping;
        return dsp_kernels::rhythm::exact_source_mapping(m) && port.resolve_dependency &&
            port.timing.clock.sample_clock;
    }
    void observe(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,std::uint64_t context,
        std::uint64_t ingress,std::uint64_t invocation) noexcept {
        if(!timed_rows_ || (frozen_ticket_ && binding_.policy==Policy::OneShot) || event.status!=signal_contracts::Status::ok ||
            !context || !ingress || !invocation)return;
        const auto epoch=port.timing.policy.mapping.source_epoch;
        const auto end=block_end(event.frame.stamp,epoch);
        if(!end)return;
        ++rows_revision_;
        auto& row=(*timed_rows_)[(*end/block-1)%capacity];
        const auto energy=read_energy(event.frame);
        row=row.end!=*end && energy?read_row(event,port,context,ingress,invocation,*end,*energy):TimedRow{};
        row.end=*end;
    }
    const dsp_kernels::rhythm::EnergyPhaseInput* freeze(std::int32_t node,const signal_contracts::FrameStamp& observation,
        const SourceProof& trigger) noexcept {
        if(!timed_rows_ || node!=binding_.analyzer_node || !dsp_kernels::rhythm::complete_dependency(trigger) ||
            trigger.accepted_source_end<binding_.requested_raw_end)return nullptr;
        if(binding_.policy==Policy::OneShot && frozen_ticket_)return retry_snapshot(observation,trigger);
        if(binding_.policy!=Policy::OneShot)return freeze_continuing(observation,trigger);
        frozen_ticket_=trigger.ticket;
        frozen_sequence_=observation.sequence;
        frozen_sample_begin_=observation.sample_begin;
        const auto end=trigger.accepted_source_end/block;
        const auto count=std::min<std::uint64_t>(end,capacity);
        if(count<4 || !copy_rows(end-count,end,trigger))return nullptr;
        set_window(end-count,end);
        input_.source_epoch=observation.epoch;
        return &input_;
    }
private:
    void materialize_capture(std::uint64_t first,std::uint64_t end) noexcept;
    bool capture_rms_lattice(AcceptedLoopbackPcm,std::uint64_t begin,std::uint64_t end,bool available) noexcept;
    const dsp_kernels::rhythm::EnergyPhaseInput* freeze_continuing(const signal_contracts::FrameStamp& observation,
        const SourceProof& trigger) noexcept {
        const auto end=trigger.accepted_source_end/block;
        if(!input_.energies.empty() && input_.raw_end==end*block && input_.source_epoch==observation.epoch &&
            input_.dependency.context_generation==trigger.context_generation && input_revision_==rows_revision_ &&
            admissible_row(end-1,trigger)){
            return &input_;
        }
        input_={};
        input_revision_=rows_revision_;
        input_.policy=binding_.policy;
        input_.source_epoch=observation.epoch;
        input_.materialized_blocks=materialized_blocks_;
        auto first=end;
        const auto limit=end-std::min<std::uint64_t>(end,capacity);
        while(first>limit && admissible_row(first-1,trigger))--first;
        if(end-first<4 || !copy_rows(first,end,trigger))return &input_;
        set_window(first,end);
        return &input_;
    }
    void set_window(std::uint64_t first,std::uint64_t end) noexcept {
        input_.raw_begin=first*block;
        input_.raw_end=end*block;
        input_.energies=materialized_window(first,end);
    }
    const dsp_kernels::rhythm::EnergyPhaseInput* retry_snapshot(const signal_contracts::FrameStamp& observation,
        const SourceProof& trigger) const noexcept {
        return frozen_ticket_==trigger.ticket && frozen_sequence_==observation.sequence &&
            frozen_sample_begin_==observation.sample_begin && input_.source_epoch==observation.epoch &&
            input_.dependency.context_generation==trigger.context_generation && !input_.energies.empty()?&input_:nullptr;
    }
    static std::optional<std::uint64_t> block_end(const signal_contracts::FrameStamp& stamp,std::uint64_t epoch) noexcept {
        if(!stamp.available || !stamp.has_sample_interval || stamp.epoch!=epoch || stamp.sample_count!=block ||
            stamp.sample_begin<0 || stamp.timestamp_ticks!=stamp.sample_begin || std::uint64_t(stamp.sample_begin)%block ||
            (stamp.discontinuity && stamp.sample_begin>0) || stamp.frequency_dependent_latency ||
            stamp.latency_seconds.numerator!=0)return {};
        return std::uint64_t(stamp.sample_begin)+block;
    }
    static std::optional<double> read_energy(const signal_contracts::DataFrameView& frame) noexcept {
        using namespace signal_contracts;
        const auto* view=std::get_if<NumericView>(&frame.payload);
        if(!view || !view->contract || view->semantic_silence || !valid_contract(*view->contract))return {};
        std::uint64_t bits=0;
        if(load_bits(*view,{0,0,0},DType::Float32,bits)!=Status::ok)return {};
        const auto rms=double(std::bit_cast<float>(std::uint32_t(bits)));
        if(!std::isfinite(rms) || rms<0 || rms>1)return {};
        return rms*rms;
    }
    static TimedRow read_row(const NumericPortFrameView& event,const StreamingRhythmTimingPort& port,std::uint64_t context,
        std::uint64_t ingress,std::uint64_t invocation,std::uint64_t end,double energy) noexcept {
        const auto& m=port.timing.policy.mapping;
        SourceProof source;
        if(!port.resolve_dependency(port.user,context,ingress,event.frame.stamp,source))return {};
        if(!dsp_kernels::rhythm::verified_dependency_offer(source) || source.context_generation!=context || source.ticket!=ingress ||
            source.accepted_source_end<end || source.mapping_ref!=m.mapping_ref)return {};
        const auto& clock=port.timing.clock;
        const auto ready=clock.sample_clock(clock.user);
        if(ready.flags!=7 || ready.reason || ready.observed_provider_epoch!=m.provider_epoch ||
            ready.ns<source.source_offer_ns ||
            dsp_kernels::rhythm::mapping_reason(m,source.source_offer_ns)!=dsp_kernels::rhythm::TemporalReason::None ||
            dsp_kernels::rhythm::mapping_reason(m,ready.ns)!=dsp_kernels::rhythm::TemporalReason::None)return {};
        source.flags=dsp_kernels::rhythm::dependency_complete_flags;
        return {end,invocation,energy,source,{ready.ns,7,0}};
    }
    bool admissible_row(std::uint64_t index,const SourceProof& trigger) const noexcept {
        const auto& row=(*timed_rows_)[index%capacity];
        return row.end==(index+1)*block && row.source.context_generation==trigger.context_generation &&
            row.source.mapping_ref==trigger.mapping_ref && row.source.accepted_source_end<=trigger.accepted_source_end &&
            row.source.ticket<=trigger.ticket && row.source.source_offer_ns<=trigger.source_offer_ns;
    }
    std::span<const double> materialized_window(std::uint64_t first,std::uint64_t end) const noexcept {
        return std::span(values_).subspan(std::size_t(first%capacity),std::size_t(end-first));
    }
    void materialize(std::uint64_t index,double energy,std::uint64_t identity) noexcept {
        const auto slot=std::size_t(index%capacity);
        if(materialized_[slot]==identity)return;
        // Mirroring keeps the wrapped window contiguous. Only new blocks are
        // copied during streaming dispatch; callbacks never touch this storage.
        values_[slot]=values_[slot+capacity]=energy;
        materialized_[slot]=identity;
        ++materialized_blocks_;
    }
    bool copy_rows(std::uint64_t first,std::uint64_t end,const SourceProof& trigger) noexcept {
        for(auto index=first;index<end;++index){
            const auto& row=(*timed_rows_)[index%capacity];
            if(!admissible_row(index,trigger))return false;
            materialize(index,row.energy,row.end);
            input_.materialized_blocks=materialized_blocks_;
            if(!input_.dependency.flags || row.source.source_offer_ns>=input_.dependency.source_offer_ns)
                input_.dependency=row.source;
            if(!input_.rms_ready.flags || row.ready.ns>=input_.rms_ready.ns){
                input_.rms_ready=row.ready;input_.producer_invocation=row.invocation;
            }
        }
        return true;
    }
    StreamingPcmEnergyBinding binding_;
    std::unique_ptr<TimedRows> timed_rows_;
    std::unique_ptr<CaptureRows> capture_rows_;
    std::array<double,2*capacity> values_{};
    std::array<std::uint64_t,capacity> materialized_{};
    dsp_kernels::rhythm::EnergyPhaseInput input_;
    std::uint64_t frozen_ticket_=0,frozen_sequence_=0;
    std::int64_t frozen_sample_begin_=0;
    std::uint64_t rows_revision_=0,input_revision_=0;
    std::uint64_t materialized_blocks_=0;
    signal_contracts::FrameStamp latest_capture_;
    AcceptedLoopbackPcm capture_;
    std::uint64_t capture_rms_segment_=0,capture_rms_begin_=0;
    dsp_kernels::rhythm::SampleRelativeEnergyPhaseInput sample_input_;
};
}
