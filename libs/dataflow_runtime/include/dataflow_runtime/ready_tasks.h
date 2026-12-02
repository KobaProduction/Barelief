#pragma once
#include <domain/graph_definition.h>
#include <signal_contracts/data_frame.h>
#include <array>
#include <atomic>
#include <memory>
#include <optional>

namespace dataflow_runtime {
class ReadyTaskQueue;

struct ReadyTaskIdentity {
    domain::NodeId node=-1;
    std::uint16_t output_port=0;
    // The queue drops stream_id. Identifiers, sequence and signal time survive.
    signal_contracts::FrameStamp stamp;
    std::uint64_t delivery_revision=0,delivery_epoch=0;
    // Owner-assigned invocation and slot generation, never a raw slot index.
    std::uint64_t ticket=0,slot_generation=0;
    std::uint64_t causal_ticket=0;
    signal_contracts::FrameStamp causal_frame;
    // Stable prepared writable workspace, not the invocation's ticket.
    std::uint64_t workspace=0;
};

enum class ReadyTaskEvent {Ready,Start,Finish,Commit,Discard,FftEnter,FftExit};
enum class ReadyTaskOrder {Submission,Completion};
enum class ReadyTaskCancel {Cancelled,Running,Finished,Unknown};
enum class ReadyTaskOutcome {Finished,Cancelled};
enum class TaskWorkState : std::uint8_t {None,Waiting,Ready,Running,Finished,Cancelling,AwaitingAcknowledgement};
struct ReadyTaskCompletion {std::size_t slot;std::uint64_t generation;};
struct ReadyQueueDiagnostics {
    std::size_t capacity=0,pending=0,ready=0,finished=0,peak_ready=0,peak_finished=0;
};

// Application owns worker threads and owner-thread dispatch. Methods may be
// called concurrently and must post an event without running graph callbacks.
class ReadyTaskExecutor {
public:
    // Notifications publish no payload and must not reenter the graph owner.
    // Adapters queue/coalesce wakes; kernels run only through run_one().
    virtual ~ReadyTaskExecutor()=default;
    virtual void ready(ReadyTaskQueue&) noexcept=0;
    virtual void completed() noexcept=0;
    virtual void trace(ReadyTaskEvent,const ReadyTaskIdentity&) noexcept {}
};

// One serialized owner reserves, publishes and commits slots. Workers call
// run_one() outside the graph lock. A supplied lifetime owner pins work
// storage through the final worker access and owner release.
class ReadyTaskQueue : public std::enable_shared_from_this<ReadyTaskQueue> {
public:
    static constexpr std::size_t maximum_slots=64;
    using Work=void (*)(void*) noexcept;
    explicit ReadyTaskQueue(std::size_t slots,ReadyTaskExecutor& executor,
                            std::size_t maximum_workers=maximum_slots,
                            ReadyTaskOrder order=ReadyTaskOrder::Submission) noexcept;
    // Platform wake handlers retain this handle while dispatching run_one().
    std::shared_ptr<ReadyTaskQueue> lease() noexcept {return weak_from_this().lock();}
    std::size_t available() const noexcept;
    bool valid() const noexcept {return capacity_!=0 && bool(slots_);}
    static constexpr std::size_t reservation_bytes(std::size_t queue_capacity) noexcept {
        return sizeof(ReadyTaskQueue)+(queue_capacity<maximum_slots?queue_capacity:maximum_slots)*sizeof(Slot);
    }
    std::size_t storage_bytes() const noexcept {return sizeof(*this)+capacity_*sizeof(Slot);}
    ReadyQueueDiagnostics diagnostics() const noexcept;
    bool empty() const noexcept;
    std::optional<std::size_t> next_slot() const noexcept;
    void submit(std::size_t,ReadyTaskIdentity,Work,void*,std::shared_ptr<const void> lifetime={}) noexcept;
    bool run_one() noexcept;
    std::optional<std::size_t> next_completed() const noexcept;
    std::optional<ReadyTaskCompletion> completion() const noexcept;
    const ReadyTaskIdentity& identity(std::size_t) const noexcept;
    ReadyTaskOutcome outcome(std::size_t) const noexcept;
    // Owner only. Cancel and worker pickup arbitrate the same phase CAS.
    // Successful cancellation still requires one release/terminal ack.
    ReadyTaskCancel cancel(std::size_t,std::uint64_t slot_generation) noexcept;
    bool has_ready() const noexcept;
    bool has_completions() const noexcept;
    void release(std::size_t,bool publish) noexcept;
    bool release_completed(ReadyTaskCompletion,bool publish) noexcept;
    // Owner teardown. Retire queued work and let running workers release their
    // final slot without calling back into the destroyed graph.
    void abandon() noexcept;
private:
    friend class TaskScheduler;
    TaskWorkState work_state(ReadyTaskCompletion) const noexcept;
    enum class Phase : unsigned char {Free,Ready,Running,Cancelling,Complete,Retiring,Retired};
    struct Slot {
        std::atomic<Phase> phase{Phase::Free};
        ReadyTaskIdentity identity;
        ReadyTaskOutcome outcome=ReadyTaskOutcome::Finished;
        std::uint64_t generation=0;
        std::size_t previous=maximum_slots,next=maximum_slots;
        Work work=nullptr;
        void* context=nullptr;
        std::shared_ptr<const void> lifetime;
    };
    // An indexed mailbox has one entry per reserved slot. Clearing an entry
    // is the pickup arbitration; cancellation never leaves queue tombstones.
    struct Mailbox {
        std::array<std::atomic<std::uint32_t>,2> bits{};
        std::uint64_t visible() const noexcept;
        void post(std::size_t) noexcept;
        bool take(std::size_t) noexcept;
    };
    bool run(std::size_t) noexcept;
    void prepare_slot(Slot&,ReadyTaskIdentity,Work,void*,std::shared_ptr<const void>) noexcept;
    void release_slot(std::size_t,bool) noexcept;
    bool run_next() noexcept;
    void publish_completion(std::size_t) noexcept;
    void append_submission(std::size_t) noexcept;
    void release_submission(std::size_t) noexcept;
    void retire(Slot&,Phase) noexcept;
    void note_ready() noexcept;
    void note_finished() noexcept;
    ReadyTaskExecutor& executor_;
    const std::size_t capacity_,maximum_workers_;
    std::atomic<std::size_t> active_workers_{0};
    std::atomic<bool> abandoned_{false};
    std::unique_ptr<Slot[]> slots_;
    const ReadyTaskOrder order_;
    std::size_t head_=0,pending_=0;
    std::size_t submission_head_=maximum_slots,submission_tail_=maximum_slots,completion_cursor_=0;
    std::uint64_t free_slots_=0;
    std::uint64_t submission_=0;
    Mailbox ready_,completed_;
    std::atomic<std::size_t> worker_cursor_{0};
    std::atomic<std::size_t> ready_count_{0},finished_count_{0},peak_ready_{0},peak_finished_{0};
};
}
