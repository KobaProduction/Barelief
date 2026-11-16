// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_workers.h"
#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
std::size_t stack_reservation() noexcept {
#ifdef _WIN32
    const int marker=0;
    MEMORY_BASIC_INFORMATION region{};
    if(!VirtualQuery(&marker,&region,sizeof(region)))return 0;
    const auto base=region.AllocationBase;
    auto address=reinterpret_cast<std::uintptr_t>(base);
    while(VirtualQuery(reinterpret_cast<const void*>(address),&region,sizeof(region)) && region.AllocationBase==base){
        const auto end=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(end<=address)return 0;
        address=end;
    }
    return address-reinterpret_cast<std::uintptr_t>(base);
#else
    return 0;
#endif
}

class ComparisonTempogramWorkers final:public dsp_graph_adapters::TempogramRowExecutor {
public:
    explicit ComparisonTempogramWorkers(std::size_t participants):participants_(participants) {
        try {
            for(std::size_t i=1;i<participants_;++i)children_[i-1]=std::thread([this,i]{worker(i);});
            execute(nullptr,[](void*,std::size_t) noexcept {return true;});
        } catch(...) {
            stop();
            throw;
        }
    }
    ~ComparisonTempogramWorkers() override {stop();}
    std::size_t participants() const noexcept override {return participants_;}
    ComparisonWorkerStorage storage() const {
        ComparisonWorkerStorage result{sizeof(*this),sizeof(*this),stack_reservations_};
        for(std::size_t i=0;i<participants_-1;++i){
            const auto bytes=stack_reservations_[i];
            if(!bytes || !dataflow_runtime::numeric_operation_add_bytes(result.charged_bytes,bytes))
                throw std::runtime_error("Cannot account for the requested Tempogram worker stack reservations");
        }
        return result;
    }
    bool execute(void* context,Task task) const noexcept override {
        const std::lock_guard call(dispatch_);
        submit(context,task);
        const auto owner=task(context,0);
        std::unique_lock lock(state_);
        done_.wait(lock,[this]{return pending_==0;});
        context_=nullptr;
        task_=nullptr;
        return owner && success_;
    }
private:
    void submit(void* context,Task task) const noexcept {
        const std::lock_guard lock(state_);
        context_=context;
        task_=task;
        pending_=participants_-1;
        success_=true;
        ++generation_;
        ready_.notify_all();
    }
    void worker(std::size_t index) noexcept {
        stack_reservations_[index-1]=stack_reservation();
        std::uint64_t prior=0;
        std::unique_lock lock(state_);
        for(;;){
            ready_.wait(lock,[this,&prior]{return stopping_ || generation_!=prior;});
            if(stopping_)return;
            prior=generation_;
            const auto task=task_;
            const auto context=context_;
            lock.unlock();
            const auto success=task(context,index);
            lock.lock();
            success_=success_ && success;
            if(--pending_==0)done_.notify_one();
        }
    }
    void stop() noexcept {
        {
            const std::lock_guard lock(state_);
            stopping_=true;
            ready_.notify_all();
        }
        for(auto& child:children_)if(child.joinable())child.join();
    }
    const std::size_t participants_;
    std::array<std::thread,max_participants-1> children_;
    std::array<std::size_t,max_participants-1> stack_reservations_{};
    mutable std::mutex dispatch_,state_;
    mutable std::condition_variable ready_,done_;
    mutable std::uint64_t generation_=0;
    mutable std::size_t pending_=0;
    mutable void* context_=nullptr;
    mutable Task task_=nullptr;
    mutable bool success_=true;
    bool stopping_=false;
};
}
ComparisonTempogramExecutor make_comparison_tempogram_executor(std::size_t participants) {
    if(!participants || participants>dsp_graph_adapters::TempogramRowExecutor::max_participants)
        throw std::invalid_argument("Comparison threads must be 1..4");
    if(participants==1)return {};
    const auto workers=std::make_shared<ComparisonTempogramWorkers>(participants);
    return {workers,workers->storage()};
}
