#include <dataflow_runtime/pcm_packet_queue.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace dataflow_runtime {
using graph_core::frames::Stamp;
using graph_core::frames::Status;
bool PcmPacketQueue::prepare(std::uint32_t rate,std::size_t samples,std::size_t packets,PcmQueueOverflow overflow){
    if(rate<8000 || rate>192000 || !samples || samples>192000 || !packets || packets>4096)return false;
    samples_.assign(samples,0);packets_.assign(packets,{});rate_=rate;overflow_policy_=overflow;
    sample_head_=sample_count_=packet_head_=packet_count_=0;
    accepted_=overflow_=dropped_=discontinuities_=sequence_=0;last_={};marker_=false;pending_gap_=true;return true;
}
void PcmPacketQueue::clear() noexcept {
    dropped_+=sample_count_;sample_head_=sample_count_=packet_head_=packet_count_=0;pending_gap_=true;marker_=false;
}
Status PcmPacketQueue::retain_packet(std::span<const float> input,const Stamp& stamp,bool gap) noexcept {
    const auto tail=(sample_head_+sample_count_)%samples_.size();
    for(std::size_t i=0;i<input.size();++i)samples_[(tail+i)%samples_.size()]=input[i];
    auto& packet=packets_[(packet_head_+packet_count_)%packets_.size()];packet={stamp,input.size(),0};packet.stamp.stream_id={};packet.stamp.discontinuity=gap;
    sample_count_+=input.size();++packet_count_;accepted_+=input.size();last_=stamp;last_.stream_id={};marker_=true;pending_gap_=false;return Status::ok;
}
bool PcmPacketQueue::valid_packet(std::span<const float> input,const Stamp& stamp) const noexcept {
    if(!rate_ || input.empty() || !stamp.available || !stamp.has_sample_interval || stamp.sample_count!=input.size() ||
       stamp.sample_begin!=stamp.timestamp_ticks || !std::in_range<std::int64_t>(input.size()) || stamp.sample_begin>INT64_MAX-std::int64_t(input.size()))return false;
    for(const auto value:input)if(!std::isfinite(value))return false;
    return true;
}
namespace {
bool packet_discontinuous(const Stamp& last,const Stamp& current) noexcept {
    return current.producer_epoch!=last.producer_epoch || current.generation!=last.generation ||
        last.sample_count>std::uint64_t(INT64_MAX) || last.sample_begin>INT64_MAX-std::int64_t(last.sample_count) ||
        current.sample_begin!=last.sample_begin+std::int64_t(last.sample_count);
}
}
Status PcmPacketQueue::drop_packet(std::size_t samples) noexcept {
    ++overflow_;dropped_+=samples;pending_gap_=true;return Status::exhausted;
}
Status PcmPacketQueue::push(std::span<const float> input,const Stamp& stamp) noexcept {
    if(!valid_packet(input,stamp))return Status::invalid_argument;
    if(marker_ && stamp.producer_epoch==last_.producer_epoch && stamp.generation==last_.generation && stamp.sequence<=last_.sequence)return Status::would_block;
    const bool gap=pending_gap_ || stamp.discontinuity || (marker_ && packet_discontinuous(last_,stamp));
    // A physical capture queue preserves already owned packets across loss.
    // Other callers can start a fresh queue at a discontinuity.
    const bool reset=gap && overflow_policy_==PcmQueueOverflow::ResetOnNextArrival;
    if(input.size()>samples_.size() || (!reset && (input.size()>samples_.size()-sample_count_ || packet_count_==packets_.size())))
        return drop_packet(input.size());
    if(reset)clear();
    if(gap)++discontinuities_;
    return retain_packet(input,stamp,gap);
}
void PcmPacketQueue::publish_stamp(const Packet& packet,std::size_t count,Stamp& stamp) noexcept {
    stamp=packet.stamp;if(!stamp.source_sequence)stamp.source_sequence=stamp.sequence;stamp.sequence=++sequence_;
    stamp.timestamp_ticks=stamp.sample_begin+=std::int64_t(packet.consumed);stamp.sample_count=count;
    stamp.discontinuity=packet.stamp.discontinuity && packet.consumed==0;
}
void PcmPacketQueue::consume_packet(Packet& packet,std::size_t count) noexcept {
    sample_head_=(sample_head_+count)%samples_.size();sample_count_-=count;packet.consumed+=count;
    if(packet.consumed==packet.size){packet_head_=(packet_head_+1)%packets_.size();--packet_count_;}
}
std::size_t PcmPacketQueue::pop_packet(std::span<float> output,Packet& packet,Stamp& stamp) noexcept {
    const auto count=std::min(output.size(),packet.size-packet.consumed);
    for(std::size_t i=0;i<count;++i)output[i]=samples_[(sample_head_+i)%samples_.size()];
    publish_stamp(packet,count,stamp);
    consume_packet(packet,count);
    return count;
}
Status PcmPacketQueue::pop(std::span<float> output,std::size_t& written,Stamp& stamp) noexcept {
    written=0;if(!rate_ || output.empty())return Status::invalid_argument;if(!packet_count_)return Status::would_block;
    if(sequence_==UINT64_MAX)return Status::overflow;
    written=pop_packet(output,packets_[packet_head_],stamp);return Status::ok;
}
bool PcmPacketQueue::front_discontinuity() const noexcept {
    return packet_count_ && packets_[packet_head_].stamp.discontinuity && !packets_[packet_head_].consumed;
}
PcmPacketQueueStats PcmPacketQueue::stats() const noexcept {return {sample_count_,packet_count_,samples_.size(),packets_.size(),accepted_,overflow_,dropped_,discontinuities_};}
std::size_t PcmPacketQueue::storage_bytes(std::size_t samples,std::size_t packets) noexcept {
    if(samples>SIZE_MAX/sizeof(float) || packets>(SIZE_MAX-samples*sizeof(float))/sizeof(Packet))return SIZE_MAX;
    return samples*sizeof(float)+packets*sizeof(Packet);
}
std::size_t PcmPacketQueue::workspace_bytes() const noexcept {return samples_.capacity()*sizeof(float)+packets_.capacity()*sizeof(Packet);}
}
