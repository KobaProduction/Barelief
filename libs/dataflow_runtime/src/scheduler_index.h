#pragma once
#include <cstddef>
#include <vector>

namespace dataflow_runtime::detail {
// Bounded owner-side FIFO buckets. A slot may wait in exactly one bucket.
class SchedulerIndex {
public:
    static constexpr std::size_t none=std::size_t(-1);
    SchedulerIndex(std::size_t slots,std::size_t keys):links_(slots),buckets_(keys) {}
    std::size_t front(std::size_t key) const noexcept {return buckets_[key].first;}
    std::size_t next(std::size_t slot) const noexcept {return links_[slot].next;}
    std::size_t key(std::size_t slot) const noexcept {return links_[slot].key;}
    bool empty(std::size_t key) const noexcept {return front(key)==none;}
    void push(std::size_t key,std::size_t slot) noexcept {
        auto& link=links_[slot];
        if(link.key==key)return;
        erase(slot);
        auto& bucket=buckets_[key];
        if(bucket.last==none)bucket.first=slot;
        else links_[bucket.last].next=slot;
        link={key,bucket.last,none};bucket.last=slot;
    }
    void erase(std::size_t slot) noexcept {
        auto& link=links_[slot];
        if(link.key==none)return;
        auto& bucket=buckets_[link.key];
        if(link.previous==none)bucket.first=link.next;
        else links_[link.previous].next=link.next;
        if(link.next==none)bucket.last=link.previous;
        else links_[link.next].previous=link.previous;
        link={};
    }
    std::size_t pop(std::size_t key) noexcept {
        const auto slot=front(key);if(slot!=none)erase(slot);
        return slot;
    }
    std::size_t owned_bytes() const noexcept {
        return links_.capacity()*sizeof(Link)+buckets_.capacity()*sizeof(Bucket);
    }
    static constexpr auto slot_bytes=3*sizeof(std::size_t);
    static constexpr auto key_bytes=2*sizeof(std::size_t);
private:
    struct Link {std::size_t key=none,previous=none,next=none;};
    struct Bucket {std::size_t first=none,last=none;};
    std::vector<Link> links_;
    std::vector<Bucket> buckets_;
};
}
