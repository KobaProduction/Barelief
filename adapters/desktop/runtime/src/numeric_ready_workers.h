#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <array>
#include <functional>
#include <memory>

namespace pipeline::numeric_engine_detail {
class NumericReadyWorkers final : public dataflow_runtime::ReadyTaskExecutor {
public:
    using Queue=dataflow_runtime::ReadyTaskQueue;

    explicit NumericReadyWorkers(std::function<void()> notify):notify_(std::move(notify)){}
    ~NumericReadyWorkers() override {stop();}
    void stop() {
        {QMutexLocker lock(&mutex_);stopping_=true;ready_.wakeAll();}
        for(auto& worker:workers_)if(worker){worker->wait();worker.reset();}
    }
    void start(unsigned count) {
        for(unsigned i=0;i<count;++i){workers_[i].reset(QThread::create([this]{run();}));workers_[i]->start();}
    }
    void ready(Queue& queue) noexcept override {
        QMutexLocker lock(&mutex_);
        queue_=queue.lease();++ready_generation_;ready_.wakeAll();
    }
    void completed() noexcept override {
        {QMutexLocker lock(&mutex_);++completions_;completed_.wakeAll();}
        notify_();
    }
    std::uint64_t completions() {
        QMutexLocker lock(&mutex_);
        return completions_;
    }
    void wait_after(std::uint64_t observed) {
        QMutexLocker lock(&mutex_);
        while(completions_==observed)completed_.wait(&mutex_);
    }
private:
    void run() noexcept {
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
    QMutex mutex_;
    QWaitCondition ready_,completed_;
    std::array<std::unique_ptr<QThread>,3> workers_;
    std::shared_ptr<Queue> queue_;
    std::uint64_t ready_generation_=0,completions_=0;
    bool stopping_=false;
};
}
