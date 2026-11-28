#pragma once
#include <domain/processing_contracts.h>
#include <graph_core/frame.h>
#include <cstddef>
#include <memory>
#include <optional>

namespace graph_core {
using Status=signal_contracts::Status;
struct NumericRuntimeLimits {
    domain::ProcessingAdmissionLimits admission;
    domain::ProcessingResourceProfile resources;
    domain::PreparationValueProvider preparation_values;
};
// Both portable preparations and platform checks use this normalized,
// allocation-owning definition. Configured is the graph exposed by Apply.
struct LifecycleResult;
class ProcessingPreparationDefinition {
public:
    const domain::NumericProcessingGraph& configured() const noexcept {return configured_;}
    const domain::NumericProcessingGraph& resolved() const noexcept {return bound_;}
    const domain::NumericProcessingGraph& lowered() const noexcept {return lowered_;}
    const std::vector<domain::RoutingAlias>& aliases() const noexcept {return aliases_;}
private:
    domain::NumericProcessingGraph configured_,bound_,lowered_;
    std::vector<domain::RoutingAlias> aliases_;
    friend LifecycleResult resolve_processing_graph(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&,
        ProcessingPreparationDefinition&);
};
LifecycleResult resolve_processing_graph(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&,
    ProcessingPreparationDefinition&);
LifecycleResult validate_processing_graph(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&,
    domain::NumericDeviceCapabilities);
LifecycleResult validate_processing_graph(const ProcessingPreparationDefinition&,const NumericRuntimeLimits&,
    domain::NumericDeviceCapabilities);
LifecycleResult resolve_preparation_capabilities(const domain::NumericDeviceCapabilities&,
    const NumericRuntimeLimits&,const NumericRuntimeLimits&,domain::NumericDeviceCapabilities&);
bool same_numeric_processing_graph(const domain::NumericProcessingGraph&,const domain::NumericProcessingGraph&) noexcept;
struct MemoryRequirements {
    std::size_t state_bytes=0,buffer_bytes=0,scratch_bytes=0;
    bool fits(std::size_t budget) const noexcept;
};
class PreparedPlan {
public:
    virtual ~PreparedPlan()=default;
    virtual const domain::NumericProcessingGraph* numeric_definition() const noexcept=0;
    // DTO-only owner, created during Prepare; replay must not retain kernels/context.
    virtual std::shared_ptr<const domain::NumericProcessingGraph> numeric_snapshot() const noexcept=0;
    virtual MemoryRequirements memory_requirements() const noexcept=0;
    virtual std::optional<domain::ProcessingGraphAdmission> numeric_admission() const noexcept=0;
};
class RuntimeContext {public:virtual ~RuntimeContext()=default;};
struct PreparedExecution {
    std::shared_ptr<const PreparedPlan> plan;
    std::shared_ptr<RuntimeContext> context;
    PreparedExecution()=default;
    PreparedExecution(PreparedExecution&&) noexcept=default;
    PreparedExecution& operator=(PreparedExecution&&) noexcept=default;
    PreparedExecution(const PreparedExecution&)=delete;
    PreparedExecution& operator=(const PreparedExecution&)=delete;
    explicit operator bool() const noexcept {return plan&&context;}
};
struct LifecycleResult {
    Status status=Status::ok;
    domain::ProcessingDiagnostic numeric_validation{};
    bool preparation_retained=false;
    static LifecycleResult from_platform_status(frames::Status value) noexcept {return {Status(value),{}};}
    // The preparation adapter owns this request and can resume the same transaction.
    static LifecycleResult deferred_preparation() noexcept {return {Status::would_block,{},true};}
    frames::Status platform_status() const noexcept {return frames::Status(status);}
    explicit operator bool() const noexcept {return status==Status::ok&&bool(numeric_validation);}
};
class NumericGraphPreparationPort {
public:
    virtual ~NumericGraphPreparationPort()=default;
    virtual void discard_prepared() noexcept {}
    // Optional cold-job seam. A handled request performs resolution, validation,
    // adjusted capability admission and canonical identity checks off-owner.
    // would_block keeps the previous prepared and working bundles untouched.
    virtual std::optional<LifecycleResult> prepare_requested(const domain::NumericProcessingGraph&,
        const NumericRuntimeLimits&,const NumericRuntimeLimits&,domain::NumericDeviceCapabilities,
        PreparedExecution&) {return {};}
    // Allocate here. Failure preserves the previous prepared bundle/working state.
    virtual Status prepare_numeric(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&,PreparedExecution&)=0;
    virtual Status prepare_resolved(const ProcessingPreparationDefinition& graph,
        const NumericRuntimeLimits& limits,PreparedExecution& out) {
        return prepare_numeric(graph.configured(),limits,out);
    }
};
class GraphRuntimePort {
public:
    virtual ~GraphRuntimePort()=default;
    // Atomic frame-boundary commit: only success consumes the caller's bundle.
    virtual Status apply(PreparedExecution&&)=0;
    // Owner teardown only; not a user processing command.
    virtual Status shutdown()=0;
};
// Platform composition uses Core status values at the serialized lifecycle seam.
class PlatformGraphRuntime : public NumericGraphPreparationPort,public GraphRuntimePort {
protected:
    virtual void discard_platform_graph() noexcept {}
    virtual std::optional<LifecycleResult> stage_requested_graph(const domain::NumericProcessingGraph&,
        const NumericRuntimeLimits&,const NumericRuntimeLimits&,domain::NumericDeviceCapabilities,
        PreparedExecution&) {return {};}
    virtual frames::Status stage_platform_graph(const ProcessingPreparationDefinition&,
        const NumericRuntimeLimits&,PreparedExecution&)=0;
    virtual frames::Status apply_platform_graph(PreparedExecution&&)=0;
    virtual frames::Status shutdown_platform_graph()=0;
private:
    void discard_prepared() noexcept final {discard_platform_graph();}
    std::optional<LifecycleResult> prepare_requested(const domain::NumericProcessingGraph&,
        const NumericRuntimeLimits&,const NumericRuntimeLimits&,domain::NumericDeviceCapabilities,
        PreparedExecution&) final;
    Status prepare_numeric(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&,PreparedExecution&) final;
    Status prepare_resolved(const ProcessingPreparationDefinition&,const NumericRuntimeLimits&,PreparedExecution&) final;
    Status apply(PreparedExecution&&) final;
    Status shutdown() final;
};
enum class LifecycleState {Empty,Ready,Running,Stopped};
// Composition serializes calls; one pending bundle and continuously active working plan.
class GraphLifecycle {
public:
    GraphLifecycle(NumericGraphPreparationPort&,GraphRuntimePort&,domain::NumericDeviceCapabilities,NumericRuntimeLimits);
    LifecycleResult prepare_numeric_transactional(const domain::NumericProcessingGraph&,const NumericRuntimeLimits&);
    LifecycleResult prepare_transactional(const domain::NumericProcessingGraph&);
    LifecycleResult apply_transactional();
    LifecycleResult connect(const domain::Edge&);
    LifecycleResult disconnect(domain::NodeId,std::uint16_t input_port=0);
    Status shutdown_transactional();
    void discard_prepared() noexcept {pending_={};preparation_.discard_prepared();}
    MemoryRequirements pending_memory_requirements() const noexcept {return pending_?pending_.plan->memory_requirements():MemoryRequirements{};}
    std::optional<domain::ProcessingGraphAdmission> pending_numeric_admission() const noexcept {return pending_?pending_.plan->numeric_admission():std::nullopt;}
    std::optional<domain::ProcessingGraphAdmission> working_numeric_admission() const noexcept {return working_?working_->numeric_admission():std::nullopt;}
    LifecycleState state() const noexcept {return state_;}
    const domain::NumericProcessingGraph* working_numeric_graph() const noexcept {return working_?working_->numeric_definition():nullptr;}
    std::shared_ptr<const domain::NumericProcessingGraph> working_numeric_snapshot() const noexcept {
        return working_?working_->numeric_snapshot():nullptr;
    }
    bool has_prepared() const noexcept {return bool(pending_);}
private:
    NumericGraphPreparationPort& preparation_;
    GraphRuntimePort& runtime_;
    domain::NumericDeviceCapabilities capabilities_;
    NumericRuntimeLimits limits_;
    PreparedExecution pending_;
    std::shared_ptr<const PreparedPlan> working_;
    LifecycleState state_=LifecycleState::Empty;
};
} // namespace graph_core
