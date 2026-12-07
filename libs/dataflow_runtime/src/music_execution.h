#pragma once
#include <domain/processing_contracts.h>
#include <dataflow_runtime/ready_tasks.h>
#include <graph_core/frame_runtime.h>
#include <dsp_kernels/prepared_resampler.h>
#include <dsp_kernels/energy_phase.h>
#include <memory>
#include <signal_contracts/data_frame.h>

namespace dataflow_runtime { struct NumericRuntimeProfile;using NodeStats=graph_core::frames::NodeStats; }
namespace dataflow_runtime::detail {
struct PlanNode;struct State;struct OperationKernelState;
struct StreamingRhythmAccess;
struct FourierTrace {
    ReadyTaskExecutor* executor=nullptr;
    ReadyTaskIdentity identity;
    void record(ReadyTaskEvent event) const noexcept {if(executor)executor->trace(event,identity);}
};
// Cold-owned prepared operation state; numeric, signal and music handlers are separate.
class PreparedOperationKernel {
public:
    PreparedOperationKernel();~PreparedOperationKernel();
    PreparedOperationKernel(const PreparedOperationKernel&);PreparedOperationKernel& operator=(const PreparedOperationKernel&);
    PreparedOperationKernel(PreparedOperationKernel&&) noexcept;PreparedOperationKernel& operator=(PreparedOperationKernel&&) noexcept;
    void reset() noexcept;
    void invalidate_product_lane(std::size_t lane) noexcept;
    bool copy_state_from(const PreparedOperationKernel&) noexcept;
    void copy_rhythm_clipping_stats(NodeStats&) const noexcept;
    void bind_sample_phase(const dsp_kernels::rhythm::SampleRelativeEnergyPhaseInput*) noexcept;
private:
    std::unique_ptr<OperationKernelState> value_;
    friend struct StreamingRhythmAccess;
    friend struct StreamingRhythmTestAccess;
    friend bool music_support(const domain::ResolvedProcessingNode&,domain::ProcessingResources&,const NumericRuntimeProfile&) noexcept;
    friend signal_contracts::Status prepare_music(PlanNode&,State&,const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
    friend signal_contracts::Status execute_music(const PlanNode&,State&,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
    friend signal_contracts::Status accept_paired_operation(const PlanNode&,State&,std::size_t,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&,const FourierTrace&) noexcept;
};
bool spectral_frontend_resources(const domain::ResolvedProcessingNode&,domain::ProcessingResources&) noexcept;
bool music_support(const domain::ResolvedProcessingNode&,domain::ProcessingResources&,const NumericRuntimeProfile&) noexcept;
signal_contracts::Status prepare_music(PlanNode&,State&,const domain::ResolvedProcessingNode&,const NumericRuntimeProfile&);
signal_contracts::Status execute_music(const PlanNode&,State&,const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&) noexcept;
bool resampler_config(const domain::ResolvedProcessingNode&,dsp_kernels::ResamplerConfig&) noexcept;
// Copies each borrowed plane into bounded owning storage. Emits only matching
// signal intervals; would_block means one of the connected planes is pending.
signal_contracts::Status accept_paired_operation(const PlanNode&,State&,std::size_t,
    const signal_contracts::DataFrameView&,const signal_contracts::FrameLimits&,const FourierTrace&) noexcept;
}
