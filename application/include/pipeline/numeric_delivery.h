#pragma once
#include <pipeline/owned_frame.h>
#include <pipeline/session_frame.h>
#include <memory>
#include <array>
#include <optional>
#include <utility>
namespace pipeline {
// Created on the control plane; immutable and shared by every bounded delivery.
struct NumericDeliveryContext {
    EndpointIdentity endpoint;
    SessionContract contract;
    // Adapter-created arena owns BufferPools, their slots and backing storage.
    // Contexts retained by GUI deliveries keep that arena alive after endpoint
    // destruction. Populate on the control plane, before publishing the context.
    std::shared_ptr<const void> retention_owner;
};
struct HistoryStorageRevision {
    std::int32_t owner_node=-1;
    std::uint16_t owner_port=0;
    std::uint64_t reset_generation=0;
};
struct DeliveredNumericFrame {
    // Declaration order releases frame handles before their arena context.
    std::shared_ptr<const NumericDeliveryContext> context;
    DeliveryStamp delivery;
    SessionFrame frame;
    SessionStatus status=SessionStatus::unavailable;
    // Available for proven local History rows and full snapshots. The
    // delivery fence and presentation endpoint qualify the comparison.
    std::optional<HistoryStorageRevision> history_storage_revision;
    DeliveredNumericFrame()=default;
    DeliveredNumericFrame(std::shared_ptr<const NumericDeliveryContext> c,DeliveryStamp d,
        SessionFrame f,SessionStatus s) noexcept
        :context(std::move(c)),delivery(d),frame(std::move(f)),status(s){}
    DeliveredNumericFrame(const DeliveredNumericFrame&)=default;
    DeliveredNumericFrame(DeliveredNumericFrame&&) noexcept=default;
    DeliveredNumericFrame& operator=(const DeliveredNumericFrame& other) noexcept {
        if(this==&other)return *this;
        // Assignment runs in declaration order too. Pin the previous arena until
        // replacing its last frame handle; destruction order alone is insufficient.
        auto previous_context=context;
        context=other.context;delivery=other.delivery;frame=other.frame;status=other.status;
        history_storage_revision=other.history_storage_revision;
        return *this;
    }
    DeliveredNumericFrame& operator=(DeliveredNumericFrame&& other) noexcept {
        if(this==&other)return *this;
        auto previous_context=context;
        context=std::move(other.context);delivery=other.delivery;frame=std::move(other.frame);status=other.status;
        history_storage_revision=other.history_storage_revision;
        return *this;
    }
};
enum class NumericHistoryEvent { Row, Empty, Reset, Unavailable };
struct DeliveredNumericHistoryRow {
    DeliveredNumericFrame compact;
    NumericHistoryEvent event=NumericHistoryEvent::Unavailable;
    std::uint64_t filled_count=0,capacity=0,accepted_row_ordinal=0;
    std::size_t logical_row=0,physical_row=0;
    SessionAxis time_axis;
    std::array<std::byte,8> time_coordinate{};
    bool has_time_coordinate=false,mask_present=false,silenced=false;
    std::byte silence_mask{};
};
// A serialized mailbox, used under the owning endpoint's lock/event loop. It
// contains owners only; capacity is fixed before processing, never a borrowed view.
template<class T,std::size_t Capacity> class NumericDeliveryMailbox {
    static_assert(Capacity>0);
public:
    bool push(T value) noexcept {
        if(size_==Capacity){++dropped_;return false;}
        slots_[(head_+size_)%Capacity]=std::move(value);++size_;return true;
    }
    std::optional<T> pop() noexcept {
        if(!size_)return {};
        auto result=std::move(slots_[head_]);slots_[head_].reset();head_=(head_+1)%Capacity;--size_;return result;
    }
    // Logical FIFO indexing. The owner must keep index < size().
    const T& operator[](std::size_t index) const noexcept {return *slots_[(head_+index)%Capacity];}
    template<class Predicate> std::size_t erase_if(Predicate remove) noexcept {
        std::size_t kept=0;
        for(std::size_t index=0;index<size_;++index){
            auto& slot=slots_[(head_+index)%Capacity];
            if(remove(*slot)){slot.reset();continue;}
            if(kept!=index){slots_[(head_+kept)%Capacity]=std::move(slot);slot.reset();}
            ++kept;
        }
        const auto removed=size_-kept;size_=kept;return removed;
    }
    void clear() noexcept {for(auto& slot:slots_)slot.reset();head_=size_=0;}
    std::size_t size() const noexcept {return size_;}
    std::uint64_t dropped() const noexcept {return dropped_;}
private:
    std::array<std::optional<T>,Capacity> slots_{};
    std::size_t head_=0,size_=0;
    std::uint64_t dropped_=0;
};
}
