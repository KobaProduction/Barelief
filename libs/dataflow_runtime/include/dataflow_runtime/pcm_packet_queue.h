#pragma once
#include <graph_core/frame.h>
#include <vector>

namespace dataflow_runtime {
struct PcmPacketQueueStats {
    std::size_t queued_samples=0,queued_packets=0,capacity_samples=0,capacity_packets=0;
    std::uint64_t accepted_samples=0,overflow_packets=0,dropped_samples=0,discontinuities=0;
};
enum class PcmQueueOverflow { ResetOnNextArrival, PreserveQueued };
enum class PcmQueuePacketization { PreservePackets, CoalesceIntervals };
enum class PcmPacketProvenance {Samples,ProviderPadding,UnverifiedCapture};
// Packet dosing is distinct from resampling and window accumulation. Mono PCM
// lives in an owning bounded ring; caller buffers and stamps are never retained.
// Clock ticks/sample_begin are exact input sample indices at prepared Fs. This
// interface does not synchronize independent clocks or provide device drivers.
class PcmPacketQueue {
public:
    // CoalesceIntervals keeps the source sequence of the first packet in each
    // contiguous run. Use it when downstream consumes sample intervals.
    bool prepare(std::uint32_t sample_rate,std::size_t sample_capacity,std::size_t packet_capacity,
        PcmQueueOverflow overflow=PcmQueueOverflow::ResetOnNextArrival,
        PcmQueuePacketization packetization=PcmQueuePacketization::PreservePackets);
    graph_core::frames::Status push(std::span<const float>,const graph_core::frames::Stamp&,
        PcmPacketProvenance=PcmPacketProvenance::Samples) noexcept;
    graph_core::frames::Status pop(std::span<float>,std::size_t& written,graph_core::frames::Stamp&) noexcept;
    bool front_discontinuity() const noexcept;
    PcmPacketProvenance front_provenance() const noexcept;
    void clear() noexcept;
    PcmPacketQueueStats stats() const noexcept;
    std::size_t workspace_bytes() const noexcept;
    static std::size_t storage_bytes(std::size_t sample_capacity,std::size_t packet_capacity) noexcept;
private:
    struct Packet {graph_core::frames::Stamp stamp;std::size_t size=0,consumed=0;PcmPacketProvenance provenance=PcmPacketProvenance::Samples;};
    bool valid_packet(std::span<const float>,const graph_core::frames::Stamp&) const noexcept;
    graph_core::frames::Status drop_packet(std::size_t samples) noexcept;
    Packet* contiguous_tail(const graph_core::frames::Stamp&,bool gap,PcmPacketProvenance) noexcept;
    void retain_packet(std::span<const float>,const graph_core::frames::Stamp&,bool gap,Packet* tail,PcmPacketProvenance) noexcept;
    void copy_samples_in(std::span<const float>) noexcept;
    void publish_stamp(const Packet&,std::size_t,graph_core::frames::Stamp&) noexcept;
    std::size_t pop_packet(std::span<float>,Packet&,graph_core::frames::Stamp&) noexcept;
    void consume_packet(Packet&,std::size_t) noexcept;
    std::vector<float> samples_;std::vector<Packet> packets_;
    std::uint32_t rate_=0;std::size_t sample_head_=0,sample_count_=0,packet_head_=0,packet_count_=0;
    std::uint64_t accepted_=0,overflow_=0,dropped_=0,discontinuities_=0,sequence_=0;
    graph_core::frames::Stamp last_{};bool marker_=false,pending_gap_=true;
    PcmQueueOverflow overflow_policy_=PcmQueueOverflow::ResetOnNextArrival;
    PcmQueuePacketization packetization_=PcmQueuePacketization::PreservePackets;
};
}
