#pragma once
#include <graph_core/frame.h>
#include <array>
#include <memory>
#include <stdexcept>

namespace pipeline::numeric_engine_detail {
namespace frames=graph_core::frames;
struct SnapshotStorage {
    frames::RetentionRequirements capacity;
    frames::Pool pool;
    SnapshotStorage(frames::Limits limits,frames::RetentionRequirements size)
        :capacity(size),pool(1,limits,size.payload_bytes,size.metadata_bytes){}
    bool fits(const frames::RetentionRequirements& size) const noexcept {
        return capacity.payload_bytes>=size.payload_bytes && capacity.metadata_bytes>=size.metadata_bytes;
    }
};
// Ordinary snapshots reuse a resident pool. Larger histories use exact-sized,
// reusable leases allocated only by the cold snapshot query, never DSP ingress.
struct HistorySnapshotArena {
    static constexpr std::size_t slot_count=8,payload_bytes=4*1024*1024,metadata_bytes=48*1024;
    frames::Limits limits;
    frames::Pool pool;
    std::array<std::unique_ptr<SnapshotStorage>,slot_count> extended;
    explicit HistorySnapshotArena(frames::Limits policy)
        :limits(policy),pool(slot_count,limits,payload_bytes,metadata_bytes){}
    frames::Status retain_extended(const frames::View& frame,const frames::RetentionRequirements& size,frames::OwnedFrame& out) {
        for(auto& slot:extended) {
            if(slot && !slot->pool.empty())continue;
            if(!slot || !slot->fits(size))slot=std::make_unique<SnapshotStorage>(limits,size);
            return slot->pool.retain(frame,out);
        }
        return frames::Status::exhausted;
    }
    frames::Status retain(const frames::View& frame,frames::OwnedFrame& out) noexcept {
        frames::RetentionRequirements size;
        const auto status=frames::retention_requirements(frame,limits,size);
        if(status!=frames::Status::ok)return status;
        if(size.payload_bytes<=payload_bytes && size.metadata_bytes<=metadata_bytes)
            return pool.retain(frame,out);
        try{return retain_extended(frame,size,out);}
        catch(const std::bad_alloc&){return frames::Status::exhausted;}
        catch(const std::length_error&){return frames::Status::overflow;}
    }
    std::size_t extra_bytes() const noexcept {
        std::size_t total=0;
        for(const auto& slot:extended)if(slot) {
            const auto bytes=slot->pool.reserved_bytes();
            if(bytes>SIZE_MAX-total)return SIZE_MAX;
            total+=bytes;
        }
        return total;
    }
};
}
