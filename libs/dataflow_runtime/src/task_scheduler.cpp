#include <dataflow_runtime/task_scheduler.h>
#include "scheduler_index.h"
#include <algorithm>
#include <cassert>
#include <limits>

namespace dataflow_runtime {
using signal_contracts::Status;
using detail::SchedulerIndex;
namespace {
constexpr auto unused=SchedulerIndex::none;
enum EntryQueue : std::size_t {FreeEntries,Candidates,Terminals,EntryQueues};
std::size_t default_memberships(std::size_t capacity,std::size_t strands) noexcept {
    return strands && capacity<=SIZE_MAX/strands?capacity*strands:0;
}
std::size_t memberships_needed(const TaskInvocation& invocation) noexcept {
    std::size_t count=1;
    const auto strands=invocation.additional_strands;
    for(std::size_t i=0;i<strands.size();++i)
        if(strands[i]!=invocation.strand && std::ranges::find(strands.first(i),strands[i])==strands.begin()+i)++count;
    return count;
}
}

struct TaskScheduler::Index {
    struct Membership {std::size_t entry=unused,next=unused;};
    SchedulerIndex entries,dependencies,strands;
    std::vector<Membership> memberships;
    std::vector<TaskTicket> published;
    std::size_t free_memberships=0,free_key=0;
    Index(std::size_t capacity,std::size_t strand_count,std::size_t membership_count,std::size_t slots)
        :entries(capacity,EntryQueues),dependencies(capacity,capacity),strands(membership_count,strand_count+1),
         memberships(membership_count),published(slots),free_memberships(membership_count),free_key(strand_count) {
        for(std::size_t i=0;i<capacity;++i)entries.push(FreeEntries,i);
        for(std::size_t i=0;i<membership_count;++i)strands.push(free_key,i);
    }
    std::size_t bytes() const noexcept {
        return sizeof(*this)+entries.owned_bytes()+dependencies.owned_bytes()+strands.owned_bytes()+
            memberships.capacity()*sizeof(Membership)+published.capacity()*sizeof(TaskTicket);
    }
};
std::size_t TaskScheduler::reservation_bytes(std::size_t capacity,std::size_t strands,std::size_t dependencies,
    std::size_t queue_capacity,std::size_t strand_memberships) noexcept {
    const auto slots=std::min({capacity,queue_capacity,ReadyTaskQueue::maximum_slots});
    std::size_t bytes=sizeof(TaskScheduler)+ReadyTaskQueue::reservation_bytes(slots)+sizeof(Index)+256;
    const auto add=[&](std::size_t count,std::size_t width) {
        if(width && count>(SIZE_MAX-bytes)/width)return false;
        bytes+=count*width;return true;
    };
    if(dependencies>SIZE_MAX/sizeof(TaskTicket) || !add(capacity,dependencies*sizeof(TaskTicket)))return SIZE_MAX;
    return add(capacity,sizeof(Entry)+2*SchedulerIndex::slot_bytes+SchedulerIndex::key_bytes) &&
        add(strands,sizeof(std::size_t)+SchedulerIndex::key_bytes) && add(strands/8+sizeof(std::size_t),1) &&
        add(EntryQueues+1,SchedulerIndex::key_bytes) && add(slots,sizeof(TaskTicket)) &&
        add(strand_memberships,sizeof(Index::Membership)+SchedulerIndex::slot_bytes)?bytes:SIZE_MAX;
}

TaskScheduler::TaskScheduler(std::size_t capacity,std::size_t strands,std::size_t dependencies,
                             ReadyTaskExecutor& adapter,std::size_t workers,std::size_t queue_capacity)
    :TaskScheduler(capacity,strands,dependencies,adapter,workers,queue_capacity,default_memberships(capacity,strands)) {}

TaskScheduler::TaskScheduler(std::size_t capacity,std::size_t strands,std::size_t dependencies,
                             ReadyTaskExecutor& adapter,std::size_t workers,std::size_t queue_capacity,std::size_t strand_memberships)
    :entries_storage_(std::make_shared<std::vector<Entry>>(capacity)),entries_(*entries_storage_),
     strands_(strands,false),pins_(strands,0),adapter_(adapter),dependency_capacity_(dependencies) {
    if(!capacity || !strands || strands==SIZE_MAX || !workers || workers>ReadyTaskQueue::maximum_slots ||
       strand_memberships<capacity || !queue_capacity)return;
    if(dependencies && capacity>std::numeric_limits<std::size_t>::max()/dependencies)return;
    dependencies_.resize(capacity*dependencies);
    const auto slots=std::min({capacity,queue_capacity,ReadyTaskQueue::maximum_slots});
    queue_=std::make_shared<ReadyTaskQueue>(slots,adapter,workers,ReadyTaskOrder::Completion);
    if(!queue_->valid())return;
    index_=std::make_unique<Index>(capacity,strands,strand_memberships,slots);
    valid_=true;
}

TaskScheduler::~TaskScheduler() {if(queue_)queue_->abandon();}

bool TaskScheduler::valid() const noexcept {return valid_;}
bool TaskScheduler::has_pending_tasks() const noexcept {return pending_!=0;}
bool TaskScheduler::has_ready_completions() const noexcept {
    return valid_ && (queue_->has_completions() || !index_->entries.empty(Terminals));
}

TaskWorkState TaskScheduler::work_state(TaskTicket ticket) const noexcept {
    if(ticket.slot>=entries_.size())return TaskWorkState::None;
    const auto& entry=entries_[ticket.slot];
    if(entry.ticket!=ticket)return TaskWorkState::None;
    switch(entry.phase) {
    case Phase::Free:return TaskWorkState::None;
    case Phase::Waiting:return TaskWorkState::Waiting;
    case Phase::Published:return queue_->work_state({entry.queue_slot,entry.queue_generation});
    case Phase::Terminal:return TaskWorkState::AwaitingAcknowledgement;
    }
    return TaskWorkState::None;
}

TaskScheduler::Entry* TaskScheduler::find(TaskTicket ticket) noexcept {
    if(ticket.slot>=entries_.size())return nullptr;
    auto& entry=entries_[ticket.slot];
    return entry.phase!=Phase::Free && entry.ticket==ticket?&entry:nullptr;
}

bool TaskScheduler::valid_invocation(const TaskInvocation& invocation,std::size_t dependencies) const noexcept {
    if(!valid_ || !invocation.execute || invocation.strand>=strands_.size() ||
       dependencies>dependency_capacity_)return false;
    return std::ranges::all_of(invocation.additional_strands,[&](const auto strand){return strand<strands_.size();});
}
TaskSubmission TaskScheduler::submit(TaskInvocation invocation,std::span<const TaskTicket> dependencies) noexcept {
    if(!valid_invocation(invocation,dependencies.size()))return {TaskAdmission::Rejected,{}};
    const auto slot=index_->entries.front(FreeEntries);
    if(order_==UINT64_MAX)return {TaskAdmission::Rejected,{}};
    if(slot==unused || memberships_needed(invocation)>index_->free_memberships)return {};
    if(!valid_dependencies(dependencies) || entries_[slot].ticket.generation==UINT64_MAX)
        return {TaskAdmission::Rejected,{}};
    auto& entry=entries_[slot];
    initialize(entry,std::move(invocation),dependencies);
    register_strands(entry);enqueue(entry);dispatch();
    return {TaskAdmission::Accepted,entry.ticket};
}

bool TaskScheduler::valid_dependencies(std::span<const TaskTicket> dependencies) const noexcept {
    for(const auto dependency:dependencies)
        if(dependency.slot>=entries_.size() || !dependency.generation ||
           dependency.generation>entries_[dependency.slot].ticket.generation)return false;
    return true;
}

void TaskScheduler::initialize(Entry& entry,TaskInvocation invocation,std::span<const TaskTicket> dependencies) noexcept {
    const auto slot=std::size_t(&entry-entries_.data());
    entry.ticket={slot,entry.ticket.generation+1};
    entry.invocation=std::move(invocation);entry.result={};entry.order=++order_;
    if(!entry.invocation.identity.ticket)entry.invocation.identity.ticket=entry.order;
    entry.dependency_count=dependencies.size();entry.cancellation=false;entry.owns_strand=false;entry.started=false;
    std::copy(dependencies.begin(),dependencies.end(),dependencies_.begin()+slot*dependency_capacity_);
    entry.phase=Phase::Waiting;++pending_;
}

bool TaskScheduler::runnable(Entry& entry) noexcept {
    if(!ready_strands(entry))return false;
    const auto begin=dependencies_.begin()+entry.ticket.slot*dependency_capacity_;
    for(auto at=begin;at!=begin+entry.dependency_count;++at)if(find(*at)) {
        index_->dependencies.push(at->slot,entry.ticket.slot);
        return false;
    }
    return true;
}
bool TaskScheduler::ready_strands(const Entry& entry) const noexcept {
    for(auto member=entry.memberships;member!=unused;member=index_->memberships[member].next) {
        const auto strand=index_->strands.key(member);
        if(pins_[strand] || index_->strands.front(strand)!=member)return false;
    }
    return true;
}
void TaskScheduler::enqueue(Entry& entry) noexcept {
    if(entry.phase!=Phase::Waiting)return;
    index_->dependencies.erase(entry.ticket.slot);
    index_->entries.push(Candidates,entry.ticket.slot);
}
void TaskScheduler::add_membership(Entry& entry,std::size_t strand) noexcept {
    const auto member=index_->strands.pop(index_->free_key);
    assert(member!=unused);
    index_->memberships[member]={entry.ticket.slot,entry.memberships};
    entry.memberships=member;--index_->free_memberships;
    index_->strands.push(strand,member);
}
void TaskScheduler::register_strands(Entry& entry) noexcept {
    add_membership(entry,entry.invocation.strand);
    const auto strands=entry.invocation.additional_strands;
    for(std::size_t i=0;i<strands.size();++i)
        if(strands[i]!=entry.invocation.strand && std::ranges::find(strands.first(i),strands[i])==strands.begin()+i)
            add_membership(entry,strands[i]);
}
void TaskScheduler::release_memberships(Entry& entry) noexcept {
    while(entry.memberships!=unused) {
        const auto member=entry.memberships,strand=index_->strands.key(member);
        const bool oldest=index_->strands.front(strand)==member;
        entry.memberships=index_->memberships[member].next;
        index_->strands.push(index_->free_key,member);++index_->free_memberships;
        if(oldest)wake_strand(strand);
    }
}
void TaskScheduler::wake_strand(std::size_t strand) noexcept {
    const auto member=index_->strands.front(strand);
    if(member!=unused)enqueue(entries_[index_->memberships[member].entry]);
    if(strand_released_)strand_released_(strand_release_user_,strand);
}
void TaskScheduler::wake_dependents(std::size_t slot) noexcept {
    for(auto next=index_->dependencies.pop(slot);next!=unused;next=index_->dependencies.pop(slot))
        enqueue(entries_[next]);
}
void TaskScheduler::own_strands(Entry& entry,bool owned) noexcept {
    strands_[entry.invocation.strand]=owned;
    for(const auto strand:entry.invocation.additional_strands)strands_[strand]=owned;
    entry.owns_strand=owned;
}

bool TaskScheduler::pin_strand(std::size_t strand) noexcept {
    if(strand>=pins_.size() || pins_[strand]==SIZE_MAX)return false;
    if(!pins_[strand])++pinned_strands_;
    ++pins_[strand];return true;
}

void TaskScheduler::unpin_strand(std::size_t strand) noexcept {
    if(strand>=pins_.size() || !pins_[strand] || --pins_[strand])return;
    --pinned_strands_;
    if(index_)wake_strand(strand);
}
void TaskScheduler::observe_strand_release(void (*observe)(void*,std::size_t) noexcept,void* user) noexcept {
    strand_released_=observe;strand_release_user_=user;
}
void TaskScheduler::retry_ready() noexcept {dispatch();}
bool TaskScheduler::strand_busy(std::size_t strand) const noexcept {
    return strand<strands_.size() && strands_[strand];
}
bool TaskScheduler::strand_pinned(std::size_t strand) const noexcept {
    return strand<pins_.size() && pins_[strand]!=0;
}
std::size_t TaskScheduler::owned_bytes() const noexcept {
    return sizeof(*this)+(queue_?queue_->storage_bytes():0)+entries_.capacity()*sizeof(Entry)+
        dependencies_.capacity()*sizeof(TaskTicket)+(strands_.capacity()+7)/8+
        pins_.capacity()*sizeof(std::size_t)+(index_?index_->bytes():0)+256;
}

void TaskScheduler::Entry::run(void* raw) noexcept {
    auto& entry=*static_cast<Entry*>(raw);
    entry.started=true;
    entry.result=entry.invocation.execute(entry.invocation.context);
}

void TaskScheduler::dispatch() noexcept {
    if(!valid_)return;
    while(const auto slot=queue_->next_slot()) {
        const auto at=index_->entries.pop(Candidates);
        if(at==unused)return;
        auto& entry=entries_[at];
        if(!runnable(entry))continue;
        publish(entry,*slot);
    }
}
void TaskScheduler::publish(Entry& entry,std::size_t slot) noexcept {
    entry.queue_slot=slot;entry.phase=Phase::Published;
    own_strands(entry,true);
    index_->published[slot]=entry.ticket;
    queue_->submit(slot,entry.invocation.identity,Entry::run,&entry,entries_storage_);
    entry.queue_generation=queue_->identity(slot).slot_generation;
}

void TaskScheduler::cancel(TaskTicket ticket) noexcept {
    auto* entry=find(ticket);if(!entry)return;
    entry->cancellation=true;
    if(entry->phase==Phase::Waiting) {
        entry->result={TaskTerminal::Cancelled,Status::ok};entry->phase=Phase::Terminal;
        index_->dependencies.erase(ticket.slot);
        index_->entries.push(Terminals,ticket.slot);
        adapter_.completed();return;
    }
    if(entry->phase==Phase::Published) {
        (void)queue_->cancel(entry->queue_slot,entry->queue_generation);
    }
}

void TaskScheduler::cancel_all() noexcept {
    for(auto& entry:entries_)if(entry.phase!=Phase::Free)cancel(entry.ticket);
}

void TaskScheduler::collect() noexcept {
    while(const auto notice=queue_->completion())collect(*notice);
}
void TaskScheduler::collect(ReadyTaskCompletion notice) noexcept {
    auto* entry=find(index_->published[notice.slot]);
    const bool current=entry && entry->phase==Phase::Published && entry->queue_slot==notice.slot &&
        entry->queue_generation==notice.generation;
    if(!queue_->release_completed(notice,current && !entry->cancellation) || !current)return;
    if(entry->cancellation)entry->result={TaskTerminal::Cancelled,Status::ok};
    entry->phase=Phase::Terminal;
    index_->entries.push(Terminals,entry->ticket.slot);
}

void TaskScheduler::acknowledge(Entry& entry,void (*collector)(void*,const TaskAcknowledgement&) noexcept,
                                void* user) noexcept {
    const TaskAcknowledgement acknowledgement{entry.ticket,entry.invocation.identity,entry.result,entry.started,entry.invocation.context};
    if(collector)collector(user,acknowledgement);
    if(entry.owns_strand)own_strands(entry,false);
    release_memberships(entry);
    entry.invocation={};entry.phase=Phase::Free;--pending_;
    wake_dependents(entry.ticket.slot);
    if(entry.ticket.generation!=UINT64_MAX)index_->entries.push(FreeEntries,entry.ticket.slot);
}

std::size_t TaskScheduler::service(std::size_t budget,
    void (*collector)(void*,const TaskAcknowledgement&) noexcept,void* user) noexcept {
    if(!valid_)return 0;
    collect();
    std::size_t acknowledged=0;
    for(;acknowledged<budget;++acknowledged) {
        const auto at=index_->entries.pop(Terminals);
        if(at==unused)break;
        acknowledge(entries_[at],collector,user);
    }
    dispatch();
    if(has_ready_completions())adapter_.completed();
    return acknowledged;
}
} // namespace dataflow_runtime
