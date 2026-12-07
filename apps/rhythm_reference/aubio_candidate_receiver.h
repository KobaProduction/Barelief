// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <desktop/pcm_release.h>
#include <dsp_kernels/rhythm_timing.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace comparison_aubio {
template<class ReadClock,class Wait>
bool await_pcm_release(std::uint64_t due,ReadClock read_clock,Wait wait) noexcept {
    auto observed=read_clock();
    while(observed<due){
        wait();
        const auto after=read_clock();
        if(after<observed)return false;
        observed=after;
    }
    return true;
}
struct Cohort {
    std::array<std::uint64_t,6> stream;
    std::uint64_t ingress=0,causal=0,producer=0,sequence=0,source_sequence=0;
    std::int64_t timestamp_ticks=0;
    bool operator==(const Cohort&) const noexcept=default;
};
struct Anchor {
    Cohort key;
    std::uint64_t sample=0,raw_end=0,raw_accepted_ns=0,last_output_ns=0,accepted_ns=0;
    std::uint64_t window_end=0,marker_producer=0;
};
struct Candidate {
    std::array<Anchor,4> anchors;
    std::uint64_t target=0,target_lower_ns=0,ready_ns=0,owner_ns=0,receiver_ns=0;
    bool lead_170ms=false;
};
class Receiver {
public:
    using Clock=std::uint64_t (*)(void*) noexcept;
    enum class Input {Aubio,BTrack};
    explicit Receiver(std::size_t capacity,Input input=Input::Aubio):input_(input){received_.reserve(capacity);}
    void start(std::uint64_t origin,std::uint32_t rate) noexcept {origin_=origin;target_rate_=rate;}
    void clear_history() noexcept {pending_.reset();anchors_used_=0;}
    void invalidate_origin() noexcept {origin_=0;clear_history();}
    void observe(const Anchor& source,unsigned port,std::uint64_t payload,Clock now,void* user) noexcept {
        if(!origin_ || port>=(input_==Input::Aubio?3U:2U))return;
        if(!join(source))return;
        auto& pending=*pending_;
        const auto bit=std::uint8_t(1u<<port);
        if(pending.mask&bit){clear_history();return;}
        pending.mask|=bit;
        pending.value[port]=payload;
        pending.observation.last_output_ns=source.last_output_ns;
        if(pending.mask==(input_==Input::Aubio?7:3))commit_anchor(now,user);
    }
    const std::vector<Candidate>& received() const noexcept {return received_;}
    std::size_t anchors() const noexcept {return accepted_;}
    std::size_t truncated() const noexcept {return truncated_;}
    bool origin_available() const noexcept {return origin_!=0;}
    std::size_t reserved_bytes() const noexcept {return received_.capacity()*sizeof(Candidate);}
private:
    const Input input_;
    struct Pending {Anchor observation;std::array<std::uint64_t,3> value{};std::uint8_t mask=0;};
    std::optional<Pending> pending_;
    std::array<Anchor,4> anchors_{};
    std::vector<Candidate> received_;
    std::uint64_t origin_=0;
    std::uint32_t target_rate_=0;
    std::size_t anchors_used_=0,accepted_=0,truncated_=0;

    bool join(const Anchor& source) noexcept {
        if(!pending_ || pending_->observation.key!=source.key){
            if(pending_)clear_history();
            pending_=Pending{source};
        }
        const auto& fixed=pending_->observation;
        if(fixed.raw_end==source.raw_end && fixed.raw_accepted_ns==source.raw_accepted_ns &&
            fixed.last_output_ns<=source.last_output_ns && fixed.sample==source.sample &&
            fixed.window_end==source.window_end && fixed.marker_producer==source.marker_producer)return true;
        invalidate_origin();
        return false;
    }
    bool released(const Anchor& anchor) const noexcept {
        const auto due=desktop::pcm_clock_nanoseconds(origin_,anchor.raw_end,48000,desktop::PcmTimeBound::Upper);
        const auto target=desktop::pcm_clock_nanoseconds(origin_,anchor.window_end?anchor.window_end:anchor.sample,
            target_rate_,desktop::PcmTimeBound::Upper);
        if(!due || !target || *due>anchor.raw_accepted_ns || anchor.raw_accepted_ns>anchor.last_output_ns)return false;
        if(input_==Input::Aubio)return *target<=*due;
        const auto covered=desktop::pcm_clock_nanoseconds(origin_,anchor.raw_end,48000,desktop::PcmTimeBound::Lower);
        return covered && anchor.marker_producer && anchor.window_end>anchor.sample && *target<=*covered;
    }
    void retain(Anchor anchor,Clock now,void* user) noexcept {
        if(anchors_used_==anchors_.size()){
            std::move(anchors_.begin()+1,anchors_.end(),anchors_.begin());
            --anchors_used_;
        }
        auto& retained=anchors_[anchors_used_++];
        retained=anchor;
        retained.accepted_ns=now(user);
        if(retained.accepted_ns<retained.last_output_ns ||
            (anchors_used_>1 && retained.accepted_ns<anchors_[anchors_used_-2].accepted_ns)){
            invalidate_origin();return;
        }
        ++accepted_;
        if(anchors_used_==anchors_.size())commit_candidate(now,user);
    }
    void commit_anchor(Clock now,void* user) noexcept {
        const auto pending=*pending_;
        pending_.reset();
        if(pending.value[1]!=(input_==Input::BTrack?1U:0U)){clear_history();return;}
        if(pending.value[0]==0)return;
        auto anchor=pending.observation;
        if(input_==Input::Aubio)anchor.sample=pending.value[2];
        if(pending.value[0]!=1 || !anchor.sample || !released(anchor)){clear_history();return;}
        if(continues_anchors(anchor))retain(anchor,now,user);
    }
    bool continues_anchors(const Anchor& anchor) noexcept {
        if(anchors_used_ && anchors_[anchors_used_-1].key.stream!=anchor.key.stream){invalidate_origin();return false;}
        if(anchors_used_ && anchors_[anchors_used_-1].sample>=anchor.sample){clear_history();return false;}
        return true;
    }
    std::optional<std::uint64_t> median_interval() const noexcept {
        return dsp_kernels::rhythm::median_beat_interval_samples({
            anchors_[0].sample,anchors_[1].sample,anchors_[2].sample,anchors_[3].sample});
    }
    void commit_candidate(Clock now,void* user) noexcept {
        const auto last=anchors_.back().sample;
        const auto period=median_interval();
        if(!period || *period>UINT64_MAX-last){clear_history();return;}
        const auto target=last+*period;
        const auto bound=desktop::pcm_clock_nanoseconds(origin_,target,target_rate_,desktop::PcmTimeBound::Lower);
        if(!bound){clear_history();return;}
        const auto ready=now(user);
        const Candidate candidate{anchors_,target,*bound,ready};
        publish_candidate(candidate,now,user);
    }
    void publish_candidate(Candidate candidate,Clock now,void* user) noexcept {
        candidate.owner_ns=now(user);
        if(received_.size()==received_.capacity()){++truncated_;invalidate_origin();return;}
        received_.push_back(candidate);
        auto& receipt=received_.back();
        receipt.receiver_ns=now(user);
        if(receipt.ready_ns<receipt.anchors.back().accepted_ns || receipt.owner_ns<receipt.ready_ns ||
            receipt.receiver_ns<receipt.owner_ns){
            received_.pop_back();invalidate_origin();return;
        }
        receipt.lead_170ms=receipt.target_lower_ns>=receipt.receiver_ns &&
            receipt.target_lower_ns-receipt.receiver_ns>=170000000;
    }
};
}
