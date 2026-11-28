#pragma once
#include "numeric_cold_thread.h"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>

namespace pipeline::numeric_engine_detail {
// A credit is acquired before owning a large cold bundle. Only the cold thread
// destroys its queued payload, then release-publishes credit reuse.
class NumericColdReaper final {
    NumericColdThread& thread_;
    std::array<std::atomic_bool,2> occupied_{};
    std::array<std::shared_ptr<void>,2> pending_;
    std::array<bool,2> eligible_{};
    std::mutex mutex_;
    std::atomic_bool posted_=false;
    std::function<void()> notify_;
public:
    static constexpr std::size_t capacity=2;
    explicit NumericColdReaper(NumericColdThread& thread,std::function<void()> notify={}):thread_(thread),notify_(std::move(notify)){}
    ~NumericColdReaper(){finish_if_pending();}
    std::size_t reserve() noexcept {
        for(std::size_t i=0;i<capacity;++i){bool free=false;if(occupied_[i].compare_exchange_strong(free,true))return i;}
        return capacity;
    }
    void release(std::size_t slot) noexcept {
        occupied_[slot].store(false,std::memory_order_release);if(notify_)notify_();
    }
    void retire(std::size_t slot,std::shared_ptr<void> payload) noexcept {
        std::lock_guard lock(mutex_);pending_[slot]=std::move(payload);eligible_[slot]=false;
    }
    void activate(std::size_t slot) noexcept {std::lock_guard lock(mutex_);eligible_[slot]=true;}
    void activate_all() noexcept {std::lock_guard lock(mutex_);eligible_.fill(true);}
    void kick() noexcept {
        if(posted_.exchange(true))return;
        try {if(thread_.post([this]{drain();}))return;}
        catch(...){posted_=false;return;}
        posted_=false;
    }
    void drain() noexcept {
        for(std::size_t i=0;i<capacity;++i){
            std::shared_ptr<void> payload;
            {std::lock_guard lock(mutex_);if(eligible_[i])payload=std::move(pending_[i]);}
            if(!payload)continue;
            payload.reset();
        }
        posted_=false;
        if(has_pending())kick();
    }
    void finish() {
        activate_all();
        thread_.synchronize([this]{drain();});
    }
private:
    void finish_if_pending() {
        bool pending=false;
        {std::lock_guard lock(mutex_);for(const auto& item:pending_)pending=pending || bool(item);}
        if(pending)finish();
    }
    bool has_pending() noexcept {
        std::lock_guard lock(mutex_);
        for(std::size_t i=0;i<capacity;++i)if(eligible_[i] && pending_[i])return true;
        return false;
    }
};
}
