#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <application/compute_settings.h>
#include <QDeadlineTimer>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <array>
#include "numeric_thread_environment.h"
#include <functional>
#include <memory>
#include <stdexcept>

namespace pipeline::numeric_engine_detail {
// Queue publication precedes wake. The adapter lock protects only wait predicates;
// Core claims and kernels execute without this lock. Stop joins before target death.
class NumericReadyWorkers final : public dataflow_runtime::ReadyTaskExecutor {
public:
    using Queue=dataflow_runtime::ReadyTaskQueue;
    static constexpr unsigned stack_bytes=2*1024*1024;
    explicit NumericReadyWorkers(std::function<void()> notify,std::function<bool(unsigned,unsigned)> setup={})
        :notify_(std::move(notify)),setup_(std::move(setup)){}
    ~NumericReadyWorkers() override {stop();}
    void stop() noexcept {
        {QMutexLocker lock(&mutex_);stopping_=true;ready_.wakeAll();completed_.wakeAll();}
        for(auto& worker:workers_)if(worker){worker->wait();worker.reset();}
        QMutexLocker lock(&mutex_);queue_.reset();count_=0;
    }
    void start(unsigned count) {
        if(!valid_compute_workers(count))throw std::invalid_argument("Compute worker count must be1..16");
        {QMutexLocker lock(&mutex_);stopping_=false;started_=0;failed_=false;count_=count;ready_generation_=0;}
        try {create_workers(count);await_start(count);}
        catch(...){stop();throw;}
    }
    unsigned count() const noexcept {return count_;}
    void ready(Queue& queue) noexcept override {
        QMutexLocker lock(&mutex_);
        if(stopping_)return;
        // The queue publishes one slot per call. Each further publication can
        // wake another worker while the current worker claims this slot.
        queue_=queue.lease();++ready_generation_;ready_.wakeOne();
    }
    void completed() noexcept override {
        {QMutexLocker lock(&mutex_);++completions_;completed_.wakeAll();}
        notify_();
    }
    std::uint64_t completions() {
        QMutexLocker lock(&mutex_);return completions_;
    }
    void wait_after(std::uint64_t observed) {
        QMutexLocker lock(&mutex_);
        while(!stopping_ && completions_==observed)completed_.wait(&mutex_);
    }
    bool wait_after(std::uint64_t observed,QDeadlineTimer deadline) {
        QMutexLocker lock(&mutex_);
        while(!stopping_ && completions_==observed){if(!completed_.wait(&mutex_,deadline))return false;}
        return completions_!=observed;
    }
private:
    void create_workers(unsigned count) {
        for(unsigned i=0;i<count;++i){
            workers_[i].reset(QThread::create([this,i,count]{run(i,count);}));
            workers_[i]->setStackSize(stack_bytes);workers_[i]->start();
        }
    }
    void await_start(unsigned count) {
        QMutexLocker lock(&mutex_);
        QDeadlineTimer deadline(5000);
        while(started_!=count && !failed_){
            if(!completed_.wait(&mutex_,deadline))throw std::runtime_error("Compute worker startup timed out");
        }
        if(failed_)throw std::runtime_error("Compute worker initialization failed");
    }
    bool initialize_worker(unsigned index,unsigned count) noexcept {
        const bool valid=initialize_environment(index,count);
        QMutexLocker lock(&mutex_);++started_;failed_=failed_ || !valid;completed_.wakeAll();return valid;
    }
    bool initialize_environment(unsigned index,unsigned count) const noexcept {
        if(!initialize_numeric_thread())return false;
        try {return !setup_ || setup_(index,count);}
        catch(...){return false;}
    }
    void run(unsigned index,unsigned count) noexcept {
        if(!initialize_worker(index,count))return;
        std::uint64_t observed=0;
        while(auto queue=await_queue(observed))while(queue->run_one()){}
    }
    std::shared_ptr<Queue> await_queue(std::uint64_t& observed) {
        QMutexLocker lock(&mutex_);
        while(!stopping_ && observed==ready_generation_)ready_.wait(&mutex_);
        observed=ready_generation_;
        return stopping_?nullptr:queue_;
    }
    const std::function<void()> notify_;
    const std::function<bool(unsigned,unsigned)> setup_;
    QMutex mutex_;
    QWaitCondition ready_,completed_;
    std::array<std::unique_ptr<QThread>,MaximumComputeWorkers> workers_;
    std::shared_ptr<Queue> queue_;
    std::uint64_t ready_generation_=0,completions_=0;
    unsigned count_=0,started_=0;
    bool stopping_=false,failed_=false;
};
}
