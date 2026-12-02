#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <cstdint>
#include <span>
#include <vector>

namespace dataflow_runtime {

struct TaskTicket {
    std::size_t slot=0;
    std::uint64_t generation=0;
    bool operator==(const TaskTicket&) const=default;
};

enum class TaskTerminal {Succeeded,NoResult,Failed,Cancelled,Stale};
enum class TaskAdmission {Accepted,NotAccepted,Rejected};
struct TaskSubmission {
    TaskAdmission admission=TaskAdmission::NotAccepted;
    TaskTicket ticket;
};
struct TaskResult {
    TaskTerminal terminal=TaskTerminal::NoResult;
    signal_contracts::Status status=signal_contracts::Status::ok;
};

// Core dependency bookkeeping. The platform only runs ReadyTaskQueue handles.
// A descriptor must pin its immutable inputs and its exclusive working version
// through lifetime; no borrowed FrameView or callback-owned span belongs here.
struct TaskInvocation {
    ReadyTaskIdentity identity;
    std::size_t strand=0;
    TaskResult (*execute)(void*) noexcept=nullptr;
    void* context=nullptr;
    std::shared_ptr<const void> lifetime;
    std::span<const std::size_t> additional_strands;
};
struct TaskAcknowledgement {
    TaskTicket ticket;
    ReadyTaskIdentity identity;
    TaskResult result;
    bool started=false;
    void* context=nullptr;
};

class TaskScheduler final {
public:
    // All storage, including dependency edges and terminal records, is cold.
    // Zero capacities are rejected without publishing work to the adapter.
    TaskScheduler(std::size_t capacity,std::size_t strands,std::size_t dependencies,
                  ReadyTaskExecutor&,std::size_t workers,std::size_t queue_capacity=ReadyTaskQueue::maximum_slots);
    TaskScheduler(std::size_t capacity,std::size_t strands,std::size_t dependencies,
                  ReadyTaskExecutor&,std::size_t workers,std::size_t queue_capacity,std::size_t strand_memberships);
    ~TaskScheduler();
    TaskScheduler(const TaskScheduler&)=delete;
    TaskScheduler& operator=(const TaskScheduler&)=delete;
    bool valid() const noexcept;
    static std::size_t reservation_bytes(std::size_t capacity,std::size_t strands,std::size_t dependencies,
        std::size_t queue_capacity,std::size_t strand_memberships) noexcept;
    TaskSubmission submit(TaskInvocation,std::span<const TaskTicket> dependencies={}) noexcept;
    void cancel(TaskTicket) noexcept;
    void cancel_all() noexcept;
    bool pin_strand(std::size_t) noexcept;
    void unpin_strand(std::size_t) noexcept;
    // Reconsider already-admitted waiters after the owner retires publications.
    void retry_ready() noexcept;
    bool strand_busy(std::size_t) const noexcept;
    bool strand_pinned(std::size_t) const noexcept;
    std::size_t pinned_strands() const noexcept {return pinned_strands_;}
    void observe_strand_release(void (*)(void*,std::size_t) noexcept,void*) noexcept;
    std::size_t owned_bytes() const noexcept;
    // A bounded owner pass acknowledges any finished independent invocation.
    // The collector is non-reentrant/noexcept. It may pin/unpin publication
    // strands during acknowledgement; submit/cancel/service are not reentrant.
    std::size_t service(std::size_t budget,void (*)(void*,const TaskAcknowledgement&) noexcept,
                        void*) noexcept;
    bool has_pending_tasks() const noexcept;
    bool has_ready_completions() const noexcept;
    // Owner-only diagnostic. The worker phase can change immediately after the sample.
    TaskWorkState work_state(TaskTicket) const noexcept;
    std::shared_ptr<ReadyTaskQueue> queue() const noexcept {return queue_;}
private:
    enum class Phase {Free,Waiting,Published,Terminal};
    struct Entry {
        TaskInvocation invocation;
        TaskResult result;
        TaskTicket ticket;
        std::uint64_t order=0;
        std::uint64_t queue_generation=0;
        std::size_t dependency_count=0,queue_slot=0,memberships=std::size_t(-1);
        Phase phase=Phase::Free;
        bool cancellation=false,owns_strand=false,started=false;
        static void run(void*) noexcept;
    };
    std::shared_ptr<ReadyTaskQueue> queue_;
    std::shared_ptr<std::vector<Entry>> entries_storage_;
    std::vector<Entry>& entries_;
    std::vector<TaskTicket> dependencies_;
    std::vector<bool> strands_;
    std::vector<std::size_t> pins_;
    struct Index;
    std::unique_ptr<Index> index_;
    ReadyTaskExecutor& adapter_;
    std::size_t dependency_capacity_=0,pending_=0;
    std::size_t pinned_strands_=0;
    void (*strand_released_)(void*,std::size_t) noexcept=nullptr;
    void* strand_release_user_=nullptr;
    std::uint64_t order_=0;
    bool valid_=false;
    Entry* find(TaskTicket) noexcept;
    bool valid_invocation(const TaskInvocation&,std::size_t dependencies) const noexcept;
    bool valid_dependencies(std::span<const TaskTicket>) const noexcept;
    void initialize(Entry&,TaskInvocation,std::span<const TaskTicket>) noexcept;
    bool runnable(Entry&) noexcept;
    bool ready_strands(const Entry&) const noexcept;
    void enqueue(Entry&) noexcept;
    void add_membership(Entry&,std::size_t) noexcept;
    void register_strands(Entry&) noexcept;
    void release_memberships(Entry&) noexcept;
    void wake_strand(std::size_t) noexcept;
    void wake_dependents(std::size_t) noexcept;
    void own_strands(Entry&,bool) noexcept;
    void dispatch() noexcept;
    void publish(Entry&,std::size_t queue_slot) noexcept;
    void collect() noexcept;
    void collect(ReadyTaskCompletion) noexcept;
    void acknowledge(Entry&,void (*)(void*,const TaskAcknowledgement&) noexcept,void*) noexcept;
};
} // namespace dataflow_runtime
