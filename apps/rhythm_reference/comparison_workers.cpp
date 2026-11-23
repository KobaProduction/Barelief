// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_workers.h"
#include <dataflow_runtime/numeric_operation.h>
#include <dsp_graph_adapters/factory.h>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace dataflow_runtime;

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

std::uint64_t now() noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool same_generation(const ReadyTaskIdentity& a,const ReadyTaskIdentity& b) noexcept {
    return a.delivery_epoch==b.delivery_epoch && a.delivery_revision==b.delivery_revision &&
        a.stamp.epoch==b.stamp.epoch && a.stamp.graph_revision==b.stamp.graph_revision &&
        a.stamp.producer_epoch==b.stamp.producer_epoch && a.stamp.generation==b.stamp.generation;
}

class Overlap final:public dsp_graph_adapters::TempogramBatchObserver {
public:
    void first_row() noexcept override {
        std::unique_lock lock(mutex_);
        if(!running_ || closed())return;
        evidence_.first_row_ns=now();
        changed_.notify_all();
        await(lock,[this]{return fft_finished_;});
    }
    void last_row() noexcept override {
        const std::lock_guard lock(mutex_);
        if(running_ && fft_finished_ && !closed())evidence_.last_row_ns=now();
    }
    void before_fft(const ReadyTaskIdentity& identity) noexcept {
        std::unique_lock lock(mutex_);
        if(next_fft(identity) && !closed())await(lock,[this]{return evidence_.first_row_ns!=0;});
    }
    void after_event(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
        const std::lock_guard lock(mutex_);
        switch(event){
        case ReadyTaskEvent::Ready: select(identity);return;
        case ReadyTaskEvent::Start: running_=same_batch(identity);return;
        case ReadyTaskEvent::Finish: running_=false;return;
        case ReadyTaskEvent::FftExit: finish_fft(identity);return;
        default:return;
        }
    }
    void cancel() noexcept {
        const std::lock_guard lock(mutex_);
        cancelled_=true;
        changed_.notify_all();
    }
    ComparisonOverlap evidence() const noexcept {
        const std::lock_guard lock(mutex_);
        return evidence_;
    }
private:
    void select(const ReadyTaskIdentity& identity) noexcept {
        // The second admitted batch has real rows on both sides of the
        // checkpoint. The first cold publication may contain only one row.
        if(++submissions_!=2)return;
        selected_=identity;
        evidence_.sequence=identity.stamp.sequence;
    }
    bool same_batch(const ReadyTaskIdentity& identity) const noexcept {
        return evidence_.sequence && identity.node==selected_.node && identity.stamp.sequence==evidence_.sequence &&
            same_generation(identity,selected_);
    }
    bool next_fft(const ReadyTaskIdentity& identity) const noexcept {
        return evidence_.sequence && identity.stamp.sequence>evidence_.sequence &&
            identity.stamp.sequence-evidence_.sequence==1 && same_generation(identity,selected_);
    }
    bool closed() const noexcept {return cancelled_ || evidence_.timed_out;}
    void finish_fft(const ReadyTaskIdentity& identity) noexcept {
        if(!next_fft(identity) || !evidence_.first_row_ns || closed())return;
        fft_finished_=true;
        changed_.notify_all();
    }
    template<class Predicate>
    void await(std::unique_lock<std::mutex>& lock,Predicate predicate) noexcept {
        if(changed_.wait_for(lock,std::chrono::seconds(5),[&]{return closed() || predicate();}))return;
        evidence_.timed_out=true;
        changed_.notify_all();
    }
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    ComparisonOverlap evidence_;
    ReadyTaskIdentity selected_;
    std::size_t submissions_=0;
    bool running_=false,fft_finished_=false,cancelled_=false;
};
}

struct ComparisonReadyExecutor::Impl {
    std::array<std::thread,comparison_maximum_threads-1> workers;
    std::array<std::size_t,comparison_maximum_threads-1> stacks{};
    mutable std::mutex state;
    std::condition_variable available,completion;
    std::shared_ptr<ReadyTaskQueue> queue;
    std::uint64_t wakes=0,completed=0;
    std::size_t started=0;
    bool stopping=false;
    mutable std::mutex tracing;
    std::vector<ComparisonReadyTrace> records;
    std::size_t record_count=0;
    bool trace_overflow=false;
    std::shared_ptr<Overlap> overlap;

    Impl(std::size_t trace_limit,bool controlled):records(trace_limit),
        overlap(controlled?std::make_shared<Overlap>():nullptr) {}
    ~Impl() {stop();}

    void start(std::size_t count) {
        for(std::size_t index=0;index<count;++index)
            workers[index]=std::thread([this,index]{work(index);});
        std::unique_lock lock(state);
        completion.wait(lock,[=,this]{return started==count;});
    }

    void work(std::size_t index) noexcept {
        std::unique_lock lock(state);
        stacks[index]=stack_reservation();
        ++started;
        completion.notify_one();
        std::uint64_t prior=0;
        for(;;){
            available.wait(lock,[&]{return stopping || wakes!=prior;});
            if(stopping)return;
            prior=wakes;
            const auto pending=queue;
            lock.unlock();
            while(pending && pending->run_one()){}
            lock.lock();
        }
    }

    void stop() noexcept {
        if(overlap)overlap->cancel();
        {
            const std::lock_guard lock(state);
            stopping=true;
        }
        available.notify_all();
        for(auto& worker:workers)if(worker.joinable())worker.join();
    }

    void append(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
        if(records.empty())return;
        const auto timestamp=now();
        const std::lock_guard lock(tracing);
        if(record_count==records.size()){trace_overflow=true;return;}
        records[record_count++]={event,identity,timestamp};
    }
};

ComparisonReadyExecutor::ComparisonReadyExecutor(std::size_t total_threads,std::size_t trace_limit,bool controlled_overlap)
    :impl_(std::make_unique<Impl>(trace_limit,controlled_overlap)) {
    if(total_threads<2 || total_threads>comparison_maximum_threads)throw std::invalid_argument("Ready executor needs 2..4 total threads");
    if(controlled_overlap && total_threads!=2)throw std::invalid_argument("Controlled overlap requires exactly one worker");
    impl_->start(total_threads-1);
}

ComparisonReadyExecutor::~ComparisonReadyExecutor()=default;
void ComparisonReadyExecutor::stop() noexcept {impl_->stop();}

void ComparisonReadyExecutor::ready(ReadyTaskQueue& queue) noexcept {
    {
        const std::lock_guard lock(impl_->state);
        impl_->queue=queue.lease();
        ++impl_->wakes;
    }
    impl_->available.notify_all();
}

void ComparisonReadyExecutor::completed() noexcept {
    {
        const std::lock_guard lock(impl_->state);
        ++impl_->completed;
    }
    impl_->completion.notify_one();
}

void ComparisonReadyExecutor::trace(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
    // The rendezvous is before the actual kernel entry timestamp and after
    // its exit timestamp. The shared FFT evidence never includes the wait.
    if(impl_->overlap && event==ReadyTaskEvent::FftEnter)impl_->overlap->before_fft(identity);
    impl_->append(event,identity);
    if(impl_->overlap && event!=ReadyTaskEvent::FftEnter)impl_->overlap->after_event(event,identity);
}

std::uint64_t ComparisonReadyExecutor::completions() const noexcept {
    const std::lock_guard lock(impl_->state);
    return impl_->completed;
}

bool ComparisonReadyExecutor::wait_after(std::uint64_t prior,std::chrono::steady_clock::time_point until) noexcept {
    std::unique_lock lock(impl_->state);
    return impl_->completion.wait_until(lock,until,[&]{return impl_->completed!=prior;});
}

ComparisonWorkerStorage ComparisonReadyExecutor::storage() const {
    const auto objects=sizeof(*this)+sizeof(Impl)+(impl_->overlap?sizeof(Overlap):0);
    ComparisonWorkerStorage result{objects,objects,impl_->stacks};
    const auto records=impl_->records.capacity()*sizeof(ComparisonReadyTrace);
    if(!numeric_operation_add_bytes(result.charged_bytes,records))throw std::overflow_error("Ready trace reservation overflows");
    for(const auto bytes:result.stack_reservations)
        if(!numeric_operation_add_bytes(result.charged_bytes,bytes))throw std::overflow_error("Worker stack reservation overflows");
    return result;
}

std::span<const ComparisonReadyTrace> ComparisonReadyExecutor::events() const noexcept {
    const std::lock_guard lock(impl_->tracing);
    return std::span(impl_->records).first(impl_->record_count);
}

bool ComparisonReadyExecutor::overflow() const noexcept {
    const std::lock_guard lock(impl_->tracing);
    return impl_->trace_overflow;
}

std::shared_ptr<dsp_graph_adapters::TempogramBatchObserver> ComparisonReadyExecutor::batch_observer() const noexcept {
    return impl_->overlap;
}

ComparisonOverlap ComparisonReadyExecutor::overlap() const noexcept {
    return impl_->overlap?impl_->overlap->evidence():ComparisonOverlap{};
}

void ComparisonReadyExecutor::disarm_overlap() noexcept {
    if(impl_->overlap)impl_->overlap->cancel();
}
