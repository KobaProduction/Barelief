#pragma once
#include <dataflow_runtime/numeric_operation.h>
#include <QThread>
#include <atomic>
#include <condition_variable>
#include <mutex>

namespace cold_fixture {
struct Gate {
    std::mutex mutex;
    std::condition_variable changed;
    bool released=false;
    std::atomic_bool entered=false,timed_out=false;
    std::atomic<quintptr> thread=0;
    bool pause() {
        thread=reinterpret_cast<quintptr>(QThread::currentThreadId());
        if(entered.exchange(true))return true;
        std::unique_lock lock(mutex);
        if(changed.wait_for(lock,std::chrono::seconds(5),[this]{return released;}))return true;
        timed_out=true;return false;
    }
    void release(){std::lock_guard lock(mutex);released=true;changed.notify_all();}
};
struct Release {std::shared_ptr<Gate> gate;~Release(){gate->release();}};
struct Retirement {
    std::shared_ptr<Gate> gate=std::make_shared<Gate>();
    std::atomic_bool armed=false;
    std::atomic_uint64_t created=0,target_generation=0;
    void observe(std::uint64_t generation) {
        if(target_generation && target_generation!=generation)return;
        if(armed.exchange(false))gate->pause();
    }
};
class Factory final:public dataflow_runtime::NumericOperationFactory {
    std::shared_ptr<const NumericOperationFactory> inner_;
    std::shared_ptr<Gate> gate_;
    bool fail_;
public:
    Factory(std::shared_ptr<const NumericOperationFactory> inner,std::shared_ptr<Gate> gate,bool fail=false):inner_(std::move(inner)),gate_(std::move(gate)),fail_(fail){}
    signal_contracts::Status describe(const dataflow_runtime::NumericOperationNodeView& node,
        std::shared_ptr<const dataflow_runtime::NumericOperationDescriptor>& out) const override {return inner_->describe(node,out);}
    domain::ProcessingSupport assess(const dataflow_runtime::NumericOperationNodeView& node,
        const dataflow_runtime::NumericOperationProfile& profile) const noexcept override {return inner_->assess(node,profile);}
    signal_contracts::Status prepare(std::shared_ptr<const dataflow_runtime::NumericOperationDescriptor> descriptor,
        const dataflow_runtime::NumericOperationProfile& profile,std::unique_ptr<dataflow_runtime::PreparedNumericOperation>& out) const override {
        if(!gate_->pause())return signal_contracts::Status::exhausted;
        const auto status=inner_->prepare(std::move(descriptor),profile,out);
        return fail_ && status==signal_contracts::Status::ok?signal_contracts::Status::invalid_argument:status;
    }
};
class ProcessOperation final:public dataflow_runtime::PreparedNumericOperation {
    std::unique_ptr<PreparedNumericOperation> inner_;
    std::shared_ptr<Gate> gate_;
    std::shared_ptr<Retirement> retirement_;
    std::uint64_t generation_=0;
public:
    ProcessOperation(std::unique_ptr<PreparedNumericOperation> inner,std::shared_ptr<Gate> gate,std::shared_ptr<Retirement> retirement={},std::uint64_t generation=0):inner_(std::move(inner)),gate_(std::move(gate)),retirement_(std::move(retirement)),generation_(generation?generation:retirement_?retirement_->created.fetch_add(1)+1:0){}
    ~ProcessOperation() override {if(retirement_)retirement_->observe(generation_);}
    std::unique_ptr<PreparedNumericOperation> clone() const override {return std::make_unique<ProcessOperation>(inner_->clone(),gate_,retirement_,generation_);}
    signal_contracts::Status copy_state_from(const PreparedNumericOperation& other) noexcept override {
        const auto* source=dynamic_cast<const ProcessOperation*>(&other);
        return source?inner_->copy_state_from(*source->inner_):signal_contracts::Status::incompatible_contract;
    }
    void reset() noexcept override {inner_->reset();}
    bool owned_resources(domain::ProcessingResources& out) const noexcept override {
        return inner_->owned_resources(out) && dataflow_runtime::numeric_operation_add_bytes(out.plan_bytes,sizeof(*this));
    }
    signal_contracts::Status process(std::span<const dataflow_runtime::NumericOperationInput> inputs,
        std::span<dataflow_runtime::NumericOperationOutput> outputs,dataflow_runtime::NumericOperationControl control) noexcept override {
        if(!gate_->pause())return signal_contracts::Status::exhausted;
        return inner_->process(inputs,outputs,control);
    }
};
class ProcessFactory final:public dataflow_runtime::NumericOperationFactory {
    std::shared_ptr<const NumericOperationFactory> inner_;
    std::shared_ptr<Gate> gate_;
    std::shared_ptr<Retirement> retirement_;
public:
    ProcessFactory(std::shared_ptr<const NumericOperationFactory> inner,std::shared_ptr<Gate> gate,std::shared_ptr<Retirement> retirement={}):inner_(std::move(inner)),gate_(std::move(gate)),retirement_(std::move(retirement)){}
    signal_contracts::Status describe(const dataflow_runtime::NumericOperationNodeView& node,
        std::shared_ptr<const dataflow_runtime::NumericOperationDescriptor>& out) const override {return inner_->describe(node,out);}
    domain::ProcessingSupport assess(const dataflow_runtime::NumericOperationNodeView& node,
        const dataflow_runtime::NumericOperationProfile& profile) const noexcept override {
        auto result=inner_->assess(node,profile);
        if(result.supported && !dataflow_runtime::numeric_operation_add_bytes(result.resources.plan_bytes,sizeof(ProcessOperation)))result.supported=false;
        return result;
    }
    signal_contracts::Status prepare(std::shared_ptr<const dataflow_runtime::NumericOperationDescriptor> descriptor,
        const dataflow_runtime::NumericOperationProfile& profile,std::unique_ptr<dataflow_runtime::PreparedNumericOperation>& out) const override {
        const auto status=inner_->prepare(std::move(descriptor),profile,out);
        if(status==signal_contracts::Status::ok)out=std::make_unique<ProcessOperation>(std::move(out),gate_,retirement_);
        return status;
    }
};
}
