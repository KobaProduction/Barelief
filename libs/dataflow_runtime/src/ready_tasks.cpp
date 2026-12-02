#include <dataflow_runtime/ready_tasks.h>
#include <algorithm>
#include <bit>
#include <cassert>
#include <new>

namespace dataflow_runtime {
namespace {
constexpr auto no_slot=ReadyTaskQueue::maximum_slots;
std::size_t next_bit(std::uint64_t bits,std::size_t start) noexcept {
    return bits?(start+std::countr_zero(std::rotr(bits,int(start))))%no_slot:no_slot;
}
std::uint64_t slot_mask(std::size_t slots) noexcept {
    return slots==no_slot?UINT64_MAX:(UINT64_C(1)<<slots)-1;
}
}
ReadyTaskQueue::ReadyTaskQueue(std::size_t slots,ReadyTaskExecutor& executor,std::size_t maximum_workers,ReadyTaskOrder order) noexcept
    :executor_(executor),capacity_(std::min(slots,maximum_slots)),maximum_workers_(std::min(capacity_,maximum_workers)),
     slots_(new(std::nothrow) Slot[capacity_]),order_(order),free_slots_(slot_mask(capacity_)) {}

std::uint64_t ReadyTaskQueue::Mailbox::visible() const noexcept {
    return std::uint64_t(bits[0].load(std::memory_order_acquire)) |
        (std::uint64_t(bits[1].load(std::memory_order_acquire))<<32);
}
void ReadyTaskQueue::Mailbox::post(std::size_t slot) noexcept {
    bits[slot/32].fetch_or(UINT32_C(1)<<(slot%32),std::memory_order_release);
}
bool ReadyTaskQueue::Mailbox::take(std::size_t slot) noexcept {
    const auto bit=UINT32_C(1)<<(slot%32);
    return (bits[slot/32].fetch_and(~bit,std::memory_order_acq_rel)&bit)!=0;
}

std::size_t ReadyTaskQueue::available() const noexcept {return slots_?capacity_-pending_:0;}
bool ReadyTaskQueue::empty() const noexcept {return !pending_;}
std::optional<std::size_t> ReadyTaskQueue::next_slot() const noexcept {
    if(!slots_ || !free_slots_ || submission_==UINT64_MAX)return {};
    return next_bit(free_slots_,head_);
}
void ReadyTaskQueue::append_submission(std::size_t index) noexcept {
    auto& slot=slots_[index];slot.previous=submission_tail_;slot.next=no_slot;
    if(submission_tail_!=no_slot)slots_[submission_tail_].next=index;
    else submission_head_=index;
    submission_tail_=index;
}
void ReadyTaskQueue::release_submission(std::size_t index) noexcept {
    const auto& slot=slots_[index];
    if(slot.previous!=no_slot)slots_[slot.previous].next=slot.next;
    else submission_head_=slot.next;
    if(slot.next!=no_slot)slots_[slot.next].previous=slot.previous;
    else submission_tail_=slot.previous;
}

void ReadyTaskQueue::submit(std::size_t index,ReadyTaskIdentity identity,Work work,void* context,
                            std::shared_ptr<const void> lifetime) noexcept {
    assert(next_slot()==index && work);
    auto& slot=slots_[index];
    prepare_slot(slot,identity,work,context,std::move(lifetime));
    free_slots_&=~(UINT64_C(1)<<index);
    if(order_==ReadyTaskOrder::Submission)append_submission(index);
    ++pending_;head_=(index+1)%capacity_;
    executor_.trace(ReadyTaskEvent::Ready,slot.identity);
    note_ready();
    slot.phase.store(Phase::Ready,std::memory_order_release);
    ready_.post(index);
    executor_.ready(*this);
}
void ReadyTaskQueue::prepare_slot(Slot& slot,ReadyTaskIdentity identity,Work work,void* context,
    std::shared_ptr<const void> lifetime) noexcept {
    identity.stamp.stream_id={};identity.causal_frame.stream_id={};identity.slot_generation=++slot.generation;
    slot.identity=identity;++submission_;slot.outcome=ReadyTaskOutcome::Finished;
    slot.work=work;slot.context=context;slot.lifetime=std::move(lifetime);
}

bool ReadyTaskQueue::run(std::size_t index) noexcept {
    if(!ready_.take(index))return false;
    auto& slot=slots_[index];
    auto expected=Phase::Ready;
    if(!slot.phase.compare_exchange_strong(expected,Phase::Running,std::memory_order_acq_rel))return false;
    ready_count_.fetch_sub(1,std::memory_order_relaxed);
    executor_.trace(ReadyTaskEvent::Start,slot.identity);
    slot.work(slot.context);
    executor_.trace(ReadyTaskEvent::Finish,slot.identity);
    publish_completion(index);
    return true;
}
void ReadyTaskQueue::publish_completion(std::size_t index) noexcept {
    auto& slot=slots_[index];
    note_finished();
    const auto previous=slot.phase.exchange(Phase::Complete,std::memory_order_acq_rel);
    if(previous==Phase::Retiring)retire(slot,Phase::Complete);
    else {
        completed_.post(index);
        if(!abandoned_.load(std::memory_order_acquire))executor_.completed();
    }
}

bool ReadyTaskQueue::run_next() noexcept {
    if(!capacity_ || !slots_)return false;
    const auto start=worker_cursor_.fetch_add(1,std::memory_order_relaxed)%capacity_;
    for(std::size_t attempt=0;attempt<capacity_;++attempt) {
        const auto ready=ready_.visible();
        if(!ready)return false;
        if(run(next_bit(ready,start)))return true;
    }
    return false;
}
bool ReadyTaskQueue::run_one() noexcept {
    const auto earlier=active_workers_.fetch_add(1,std::memory_order_acq_rel);
    const bool completed=earlier<maximum_workers_ && run_next();
    active_workers_.fetch_sub(1,std::memory_order_acq_rel);
    return completed;
}

std::optional<std::size_t> ReadyTaskQueue::next_completed() const noexcept {
    if(!pending_)return {};
    const auto bits=completed_.visible();
    const auto index=order_==ReadyTaskOrder::Submission?submission_head_:next_bit(bits,completion_cursor_);
    if(index==no_slot || !(bits&(UINT64_C(1)<<index)))return {};
    return index;
}
std::optional<ReadyTaskCompletion> ReadyTaskQueue::completion() const noexcept {
    const auto index=next_completed();
    if(!index)return {};
    return ReadyTaskCompletion{*index,slots_[*index].generation};
}

const ReadyTaskIdentity& ReadyTaskQueue::identity(std::size_t index) const noexcept {
    return slots_[index].identity;
}

ReadyTaskOutcome ReadyTaskQueue::outcome(std::size_t index) const noexcept {
    assert(index<capacity_ && slots_[index].phase.load(std::memory_order_acquire)==Phase::Complete);
    return slots_[index].outcome;
}

bool ReadyTaskQueue::has_ready() const noexcept {
    return ready_.visible()!=0;
}

bool ReadyTaskQueue::has_completions() const noexcept {
    return next_completed().has_value();
}

TaskWorkState ReadyTaskQueue::work_state(ReadyTaskCompletion work) const noexcept {
    if(!slots_ || work.slot>=capacity_)return TaskWorkState::None;
    const auto& slot=slots_[work.slot];
    if(slot.generation!=work.generation)return TaskWorkState::None;
    switch(slot.phase.load(std::memory_order_acquire)) {
    case Phase::Ready:return TaskWorkState::Ready;
    case Phase::Running:return TaskWorkState::Running;
    case Phase::Complete:return TaskWorkState::Finished;
    case Phase::Cancelling:return TaskWorkState::Cancelling;
    default:return TaskWorkState::None;
    }
}

ReadyTaskCancel ReadyTaskQueue::cancel(std::size_t index,std::uint64_t generation) noexcept {
    if(!slots_ || index>=capacity_ || slots_[index].identity.slot_generation!=generation)return ReadyTaskCancel::Unknown;
    auto& slot=slots_[index];auto expected=Phase::Ready;
    if(ready_.take(index) && slot.phase.compare_exchange_strong(expected,Phase::Cancelling,std::memory_order_acq_rel)) {
        ready_count_.fetch_sub(1,std::memory_order_relaxed);
        slot.outcome=ReadyTaskOutcome::Cancelled;
        publish_completion(index);return ReadyTaskCancel::Cancelled;
    }
    expected=slot.phase.load(std::memory_order_acquire);
    if(expected==Phase::Running || expected==Phase::Ready)return ReadyTaskCancel::Running;
    return expected==Phase::Complete?ReadyTaskCancel::Finished:ReadyTaskCancel::Unknown;
}

void ReadyTaskQueue::release(std::size_t index,bool publish) noexcept {
    if(slots_ && index<capacity_)release_completed({index,slots_[index].generation},publish);
}
bool ReadyTaskQueue::release_completed(ReadyTaskCompletion notice,bool publish) noexcept {
    const auto index=notice.slot;
    if(index>=capacity_ || !slots_ || slots_[index].generation!=notice.generation || !completed_.take(index))return false;
    release_slot(index,publish);
    return true;
}
void ReadyTaskQueue::release_slot(std::size_t index,bool publish) noexcept {
    auto& slot=slots_[index];
    executor_.trace(publish?ReadyTaskEvent::Commit:ReadyTaskEvent::Discard,slot.identity);
    slot.work=nullptr;slot.context=nullptr;slot.lifetime.reset();
    finished_count_.fetch_sub(1,std::memory_order_relaxed);
    slot.phase.store(Phase::Free,std::memory_order_release);
    --pending_;
    if(order_==ReadyTaskOrder::Submission)release_submission(index);
    completion_cursor_=(index+1)%capacity_;
    if(slot.generation!=UINT64_MAX)free_slots_|=UINT64_C(1)<<index;
}

void ReadyTaskQueue::retire(Slot& slot,Phase current) noexcept {
    if(!slot.phase.compare_exchange_strong(current,Phase::Retired,std::memory_order_acq_rel))return;
    if(current==Phase::Ready)ready_count_.fetch_sub(1,std::memory_order_relaxed);
    if(current==Phase::Complete)finished_count_.fetch_sub(1,std::memory_order_relaxed);
    executor_.trace(ReadyTaskEvent::Discard,slot.identity);
    slot.lifetime.reset();
}
void ReadyTaskQueue::note_ready() noexcept {
    const auto depth=ready_count_.fetch_add(1,std::memory_order_relaxed)+1;
    auto peak=peak_ready_.load(std::memory_order_relaxed);
    while(depth>peak && !peak_ready_.compare_exchange_weak(peak,depth,std::memory_order_relaxed)){}
}
void ReadyTaskQueue::note_finished() noexcept {
    const auto depth=finished_count_.fetch_add(1,std::memory_order_relaxed)+1;
    auto peak=peak_finished_.load(std::memory_order_relaxed);
    while(depth>peak && !peak_finished_.compare_exchange_weak(peak,depth,std::memory_order_relaxed)){}
}
ReadyQueueDiagnostics ReadyTaskQueue::diagnostics() const noexcept {
    return {capacity_,pending_,ready_count_.load(std::memory_order_relaxed),finished_count_.load(std::memory_order_relaxed),
        peak_ready_.load(std::memory_order_relaxed),peak_finished_.load(std::memory_order_relaxed)};
}
void ReadyTaskQueue::abandon() noexcept {
    if(!slots_)return;
    abandoned_.store(true,std::memory_order_release);
    for(std::size_t i=0;i<capacity_;++i) {
        auto& slot=slots_[i];
        ready_.take(i);completed_.take(i);
        retire(slot,Phase::Ready);
        auto running=Phase::Running;
        slot.phase.compare_exchange_strong(running,Phase::Retiring,std::memory_order_acq_rel);
        retire(slot,Phase::Complete);
    }
    pending_=0;
    free_slots_=0;submission_head_=submission_tail_=no_slot;
}
} // namespace dataflow_runtime
