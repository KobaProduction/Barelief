#pragma once
#include <dataflow_runtime/runtime.h>
#include <dsp_kernels/rhythm.h>

namespace dataflow_runtime::detail {
struct OperationKernelState;
struct PlanNode;
struct State;
struct GraphTask;
struct StreamingRhythmPending;
class StreamingPcmEnergy;
class StreamingAlternateGrid;
class StreamingSelectedTempo;
// Only corrected streaming rhythm nodes allocate this cold-owned slot. A clone owns its
// own slot and never inherits an active task/borrow or an issued token scope.
class StreamingRhythmSlot final {
public:
    StreamingRhythmSlot();
    ~StreamingRhythmSlot();
    StreamingRhythmSlot(StreamingRhythmSlot&&) noexcept;
    StreamingRhythmSlot& operator=(StreamingRhythmSlot&&) noexcept;
    StreamingRhythmSlot(const StreamingRhythmSlot&);
    StreamingRhythmSlot& operator=(const StreamingRhythmSlot&);
    StreamingRhythmPending* get() noexcept {return value_.get();}
    const StreamingRhythmPending* get() const noexcept {return value_.get();}
    bool prepare(std::shared_ptr<const StreamingRhythmTimingPort>);
    std::size_t owned_bytes() const noexcept;
    static std::size_t reservation_bytes() noexcept;
    bool busy() const noexcept;
private:
    std::unique_ptr<StreamingRhythmPending> value_;
};
bool corrected_streaming(const State&) noexcept;
bool corrected_streaming_pending(const State&) noexcept;
bool streaming_copy_target_fresh(const State&) noexcept;
Status reprepare_streaming_copy_target(State&);
bool copy_streaming_rhythm_state(OperationKernelState&,const OperationKernelState&) noexcept;
const StreamingRhythmTimingPort* streaming_timing(const OperationKernelState&) noexcept;
Status prepare_streaming_rhythm(OperationKernelState&,const NumericRuntimeProfile&,
    const dsp_kernels::rhythm::Config&,dsp_kernels::rhythm::TempoRefinementMode,const signal_contracts::NumericContract&);
Status execute_streaming_rhythm(OperationKernelState&,const PlanNode&,State&,
    const signal_contracts::DataFrameView&,bool boundary) noexcept;
Status prepare_streaming_task(GraphTask&);
Status begin_streaming_task(GraphTask&,std::optional<std::uint64_t> context_generation,bool source_unavailable,
    dsp_kernels::rhythm::StreamingReason clock_failure,dsp_kernels::rhythm::StageReceipt dispatch_fence,
    StreamingPcmEnergy*,StreamingAlternateGrid*,StreamingSelectedTempo*) noexcept;
void release_streaming_dispatch(GraphTask&) noexcept;
// Called by the serialized owner under the still-held streaming worker strand.
// Returns false for a complete discard; generic retention/history/routes must
// not run for that task. RAW accepted analysis is never reset here.
bool finalize_streaming_task(GraphTask&,bool current,bool output_observer,bool failure_observer,
    dsp_kernels::rhythm::StreamingReason clock_failure,dsp_kernels::rhythm::StageReceipt& owner_fence) noexcept;
dsp_kernels::rhythm::StreamingReason streaming_clock_failure(const GraphTask&) noexcept;
void invalidate_streaming_public(State&) noexcept;
void invalidate_corrected_public(std::span<State>) noexcept;
bool streaming_task_preserves_raw(const GraphTask&) noexcept;
bool streaming_task_suppresses_routing(const GraphTask&) noexcept;
}
