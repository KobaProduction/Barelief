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
};

enum class ReadyTaskEvent {Ready,Start,Finish,Commit,Discard,FftEnter,FftExit};

// Application owns worker threads and owner-thread dispatch. Methods may be
// called concurrently and must post an event without running graph callbacks.
class ReadyTaskExecutor {
public:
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
    static constexpr std::size_t maximum_slots=8;
    using Work=void (*)(void*) noexcept;
    explicit ReadyTaskQueue(std::size_t slots,ReadyTaskExecutor& executor,
                            std::size_t maximum_workers=maximum_slots) noexcept;
    // Platform wake handlers retain this handle while dispatching run_one().
    std::shared_ptr<ReadyTaskQueue> lease() noexcept {return weak_from_this().lock();}
    std::size_t available() const noexcept;
    bool empty() const noexcept;
    std::optional<std::size_t> next_slot() const noexcept;
    void submit(std::size_t,ReadyTaskIdentity,Work,void*,std::shared_ptr<const void> lifetime={}) noexcept;
    bool run_one() noexcept;
    std::optional<std::size_t> next_completed() const noexcept;
    const ReadyTaskIdentity& identity(std::size_t) const noexcept;
    void release(std::size_t,bool publish) noexcept;
    // Owner teardown. Retire queued work and let running workers release their
    // final slot without calling back into the destroyed graph.
    void abandon() noexcept;
private:
    enum class Phase : unsigned char {Free,Ready,Running,Complete,Retiring,Retired};
    struct Slot {
        std::atomic<Phase> phase{Phase::Free};
        ReadyTaskIdentity identity;
        Work work=nullptr;
        void* context=nullptr;
        std::shared_ptr<const void> lifetime;
    };
    bool run(Slot&) noexcept;
    bool run_next() noexcept;
    void retire(Slot&,Phase) noexcept;
    ReadyTaskExecutor& executor_;
    const std::size_t capacity_,maximum_workers_;
    std::atomic<std::size_t> active_workers_{0};
    std::array<Slot,maximum_slots> slots_{};
    std::size_t head_=0,pending_=0;
};
}
