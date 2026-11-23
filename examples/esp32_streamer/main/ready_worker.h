#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <array>
#include <atomic>
#include <mutex>

class FreeRtosReadyWorker final : public dataflow_runtime::ReadyTaskExecutor {
public:
    using Queue=dataflow_runtime::ReadyTaskQueue;
    static constexpr std::size_t stack_bytes=32*1024;
    ~FreeRtosReadyWorker() override {stop();}
    void stop() noexcept {
        if(!worker_)return;
        stopping_.store(true,std::memory_order_release);xTaskNotifyGive(worker_);
        while(!stopped_.load(std::memory_order_acquire))vTaskDelay(1);
        vTaskDelete(worker_);
        worker_=nullptr;
        owner_.store(nullptr,std::memory_order_release);
    }
    bool start() noexcept {
        worker_=xTaskCreateStatic([](void* self){static_cast<FreeRtosReadyWorker*>(self)->run();},
            "numeric-dsp",stack_bytes,this,5,stack_.data(),&task_);
        return worker_!=nullptr;
    }
    void attach_owner() noexcept {owner_.store(xTaskGetCurrentTaskHandle(),std::memory_order_release);}
    void ready(Queue& queue) noexcept override {
        {std::lock_guard lock(mutex_);queue_=queue.lease();}
        xTaskNotifyGive(worker_);
    }
    void completed() noexcept override {
        if(auto owner=owner_.load(std::memory_order_acquire))xTaskNotifyGive(owner);
    }
private:
    std::shared_ptr<Queue> lease() {
        std::lock_guard lock(mutex_);
        return queue_;
    }
    void run() noexcept {
        while(!stopping_.load(std::memory_order_acquire)){
            ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
            if(auto queue=lease())while(queue->run_one()){}
        }
        stopped_.store(true,std::memory_order_release);
        vTaskSuspend(nullptr);
    }
    std::mutex mutex_;
    std::shared_ptr<Queue> queue_;
    std::array<StackType_t,stack_bytes/sizeof(StackType_t)> stack_{};
    StaticTask_t task_{};
    TaskHandle_t worker_=nullptr;
    std::atomic<TaskHandle_t> owner_=nullptr;
    std::atomic_bool stopping_=false,stopped_=false;
};
