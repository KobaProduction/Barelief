#pragma once
#include <graph_core/frame.h>
#include <memory>

namespace graph_core::frames {
struct NodeStats {
    std::int32_t node=-1;
    std::uint64_t calls=0,produced=0,errors=0,self_nanoseconds=0,max_self_nanoseconds=0,deadline_misses=0;
    std::array<std::uint64_t,16> self_histogram{};
    std::uint64_t clipped_frames=0,clipped_values=0;
    float maximum_before_clamp=0;
};
struct Delivery {std::uint64_t graph_revision=0,epoch=0;};
enum class Direction {Input,Output};
struct PortFrame {
    std::string_view graph_id;
    std::int32_t node=-1;
    std::uint16_t port=0;
    Direction direction=Direction::Output;
    std::string_view kind;
    DataContract contract;
    View frame;
    Status status=Status::ok;
    Delivery delivery;
};
enum class HistoryEvent {Row,Empty,Reset,Unavailable};
struct HistoryRow {
    HistoryEvent event=HistoryEvent::Row;
    PortFrame endpoint;
    NumericContract history_contract;
    View compact;
    std::uint64_t filled_count=0,capacity=0,accepted_row_ordinal=0;
    std::size_t logical_row=0,physical_row=0,projected_rows=0,projected_capacity=0;
    bool history=false,mask_present=false,silenced=false;
    AxisCoordinates time_axis;
    std::span<const std::byte> time_coordinate,selected_mask;
};
using FrameCallback=void (*)(void*,const PortFrame&);
using HistoryCallback=void (*)(void*,const HistoryRow&);
// Borrowed callback data is valid until return. Retention uses a prepared Pool.
struct Callbacks {
    FrameCallback output=nullptr,sink_input=nullptr;
    HistoryCallback history=nullptr;
    void* user=nullptr;
};
class Runtime {
public:
    virtual ~Runtime()=default;
    virtual Status process_frame(std::int32_t node,std::uint16_t port,const View&,Delivery,Callbacks={}) noexcept=0;
    virtual Status process_owned_frame(std::int32_t node,const OwnedFrame&,Delivery,Callbacks={},
        std::optional<std::uint64_t> history_ordinal={},std::shared_ptr<const void> retention_owner={},
        std::optional<std::uint64_t> history_filled={}) noexcept=0;
    virtual Status process_frame_clock(std::int32_t,const Stamp&,Delivery,Callbacks={}) noexcept=0;
    virtual Status advance_missing_frame(std::int32_t,const Stamp&,Delivery,Callbacks={}) noexcept=0;
    virtual Status commit_frames(Delivery,Callbacks={}) noexcept=0;
    virtual Status history_frame(std::int32_t,std::uint16_t,View&,std::uint64_t* filled=nullptr,
        std::uint64_t* ordinal=nullptr) const noexcept=0;
};
}
