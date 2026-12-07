#pragma once
#include <dsp_kernels/rhythm.h>
#include <memory>
#include <domain/music/contracts.h>

namespace dsp_kernels {struct ControlledAccentConfig;}
namespace domain {struct ResolvedProcessingNode;struct ProcessingResources;}
namespace dataflow_runtime::detail {
struct OperationKernelState;
struct RhythmAccentSourceData;
// Optional cold-owned state: disabled operations pay one pointer, not a detector.
class RhythmAccentSourceSlot {
public:
    RhythmAccentSourceSlot();
    ~RhythmAccentSourceSlot();
    RhythmAccentSourceSlot(RhythmAccentSourceSlot&&) noexcept;
    RhythmAccentSourceSlot& operator=(RhythmAccentSourceSlot&&) noexcept;
    RhythmAccentSourceSlot(const RhythmAccentSourceSlot&);
    RhythmAccentSourceSlot& operator=(const RhythmAccentSourceSlot&);
    bool prepare(const dsp_kernels::ControlledAccentConfig&,unsigned hop);
    void reset() noexcept;
    RhythmAccentSourceData* get() noexcept {return value_.get();}
    const RhythmAccentSourceData* get() const noexcept {return value_.get();}
    static std::size_t reservation_bytes() noexcept;
private:
    std::unique_ptr<RhythmAccentSourceData> value_;
};
signal_contracts::Status prepare_rhythm_accent_source(OperationKernelState&,const domain::ResolvedProcessingNode&,
                                                     unsigned features,unsigned hop);
bool rhythm_accent_source_resources(const domain::ResolvedProcessingNode&,domain::ProcessingResources&) noexcept;
signal_contracts::Status materialize_rhythm_accents(OperationKernelState&,dsp_kernels::rhythm::Frame&) noexcept;
void finish_rhythm_accents(OperationKernelState&,bool accepted) noexcept;
bool rhythm_accent_copy_compatible(const OperationKernelState&,const OperationKernelState&) noexcept;
void copy_rhythm_accent_state(OperationKernelState&,const OperationKernelState&) noexcept;
std::span<const std::uint16_t> rhythm_accent_contributions(const OperationKernelState&) noexcept;
std::span<const dsp_kernels::rhythm::Accent> rhythm_accent_observations(const OperationKernelState&) noexcept;
}
