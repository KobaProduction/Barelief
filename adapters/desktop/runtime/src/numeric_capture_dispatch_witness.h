#pragma once
#include "numeric_engine_execution.h"
#include <QAbstractEventDispatcher>
#include <QThread>
#include <atomic>

namespace pipeline::numeric_engine_detail {
class NumericCaptureDispatchWitness {
public:
    enum class Edge {None,AboutToBlock,Awake};
    enum class Quality {Coherent,Empty,Concurrent,CrossedTrigger};
    struct Snapshot {
        std::uint64_t sampled_ns=0,about_to_block_ns=0,awake_ns=0,entry_post_ns=0,entry_ns=0;
        Edge last_edge=Edge::None;
        Quality quality=Quality::Concurrent;
    };

    explicit NumericCaptureDispatchWitness(QObject& owner) :owner_(owner),thread_(owner.thread()) {
        if(thread_!=QThread::currentThread())return;
        auto* dispatcher=QAbstractEventDispatcher::instance(thread_);
        if(!dispatcher)return;
        block_=QObject::connect(dispatcher,&QAbstractEventDispatcher::aboutToBlock,&owner_,
            [this]{edge(Edge::AboutToBlock);},Qt::DirectConnection);
        awake_=QObject::connect(dispatcher,&QAbstractEventDispatcher::awake,&owner_,
            [this]{edge(Edge::Awake);},Qt::DirectConnection);
        attached_=bool(block_) && bool(awake_);
        if(!attached_)disconnect();
    }
    ~NumericCaptureDispatchWitness(){disconnect();}
    void disconnect() noexcept {QObject::disconnect(block_);QObject::disconnect(awake_);}
    bool attached() const noexcept {return attached_ && owner_.thread()==thread_;}

    void callback_entry(std::uint64_t post,std::uint64_t entry) noexcept {
        if(!post || !on_owner_thread())return;
        ++version_;
        entry_post_=post;
        entry_=entry;
        ++version_;
    }
    Snapshot observe(std::uint64_t trigger) const noexcept {
        for(unsigned attempt=0;attempt<2;++attempt){
            const auto before=version_.load();
            if(before%2)continue;
            auto snapshot=read_snapshot();
            if(version_.load()==before){
                snapshot.sampled_ns=steady_ns();
                snapshot.quality=quality(snapshot,trigger);
                return snapshot;
            }
        }
        Snapshot partial;
        partial.sampled_ns=steady_ns();
        return partial;
    }
private:
    bool on_owner_thread() const noexcept {
        return QThread::currentThread()==thread_ && owner_.thread()==thread_;
    }
    void edge(Edge value) noexcept {
        if(!on_owner_thread())return;
        const auto now=steady_ns();
        ++version_;
        if(value==Edge::AboutToBlock)about_to_block_=now;
        else awake_at_=now;
        last_edge_=value;
        ++version_;
    }
    Snapshot read_snapshot() const noexcept {
        Snapshot snapshot;
        snapshot.about_to_block_ns=about_to_block_.load();
        snapshot.awake_ns=awake_at_.load();
        snapshot.entry_post_ns=entry_post_.load();
        snapshot.entry_ns=entry_.load();
        snapshot.last_edge=last_edge_.load();
        return snapshot;
    }
    static Quality quality(const Snapshot& snapshot,std::uint64_t trigger) noexcept {
        if(snapshot.about_to_block_ns>trigger || snapshot.awake_ns>trigger || snapshot.entry_ns>trigger)
            return Quality::CrossedTrigger;
        if(!snapshot.about_to_block_ns && !snapshot.awake_ns && !snapshot.entry_ns)return Quality::Empty;
        return Quality::Coherent;
    }

    QObject& owner_;
    QThread* const thread_;
    QMetaObject::Connection block_,awake_;
    bool attached_=false;
    // The dispatcher and the drain callback write only on this owner thread.
    // All fields participate in the same seq-cst version check at first overflow.
    std::atomic_uint64_t version_{0},about_to_block_{0},awake_at_{0},entry_post_{0},entry_{0};
    std::atomic<Edge> last_edge_{Edge::None};
};
}
