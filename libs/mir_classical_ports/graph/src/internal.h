// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_classical_graph/factory.h>
#include <mir_classical_ports/aubio/pitch.h>
#include <mir_classical_ports/aubio/onset.h>
#include <mir_classical_ports/aubio/fourier.h>
#include <mir_classical_ports/aubio/spectral.h>
#include <mir_native_binding_support/typed_io.h>
#include <dataflow_runtime/runtime.h>
#include <array>
#include <variant>
namespace mir_classical_graph::detail {
namespace a=mir_classical_ports::aubio;
namespace b=mir_native_binding_support;
using namespace dataflow_runtime;
using namespace signal_contracts;
enum class Kind {Pitch,Onset,Descriptor,Statistic,Whitening,Picker,Tss};
struct Plan {
    Kind kind=Kind::Statistic;std::string_view method,unit="default";
    std::size_t frame=0,hop=0,rate=0,bins=0,input_count=0,output_count=0,kernel_bytes=0,buffer_bytes=0;
    std::array<NumericBufferContract,2> inputs;std::array<NumericBufferContract,6> outputs;
    std::array<std::size_t,2> input_rows{};std::array<std::size_t,6> output_rows{};
    a::OnsetConfig onset;rhythm_reference_ports::OnsetRecipe descriptor;
    a::SpectralStatistic statistic=a::SpectralStatistic::Centroid;
    a::PitchOutputUnit pitch_unit=a::PitchOutputUnit::Hertz;
    float threshold=.1f,silence=a::pitch_default_silence,compression=0,relax=250,floor=1.e-4f,alpha=3,beta=4,tolerance=0;
    std::uint32_t whitening=0,delay=0,interval=0;bool has_tolerance=false;
};
using Kernel=std::variant<std::monostate,a::PitchPipeline,a::OnsetPipeline,a::OnsetDescriptor,a::AdaptiveWhitening,a::PeakPicker,a::TransientSteadySeparation>;
std::size_t input_count(Kind) noexcept;
std::size_t output_count(Kind) noexcept;
bool identify(std::string_view,Plan&) noexcept;
bool plan(const NumericOperationNodeView&,const NumericOperationProfile&,Plan&) noexcept;
bool geometry(const NumericOperationNodeView&,Plan&) noexcept;
bool controls(const NumericOperationNodeView&,Plan&) noexcept;
bool storage(Plan&) noexcept;
Kernel prepare_kernel(const Plan&);
std::size_t kernel_bytes(const Kernel&) noexcept;
std::size_t factory_bytes() noexcept;
bool copy_kernel(Kernel&,const Kernel&) noexcept;
void reset_kernel(Kernel&) noexcept;
bool advance(Kernel&,const Plan&,std::array<std::vector<float>,6>&,std::array<float,6>&,std::uint32_t&) noexcept;
class Operation final:public PreparedNumericOperation {
public:
    Operation(std::shared_ptr<const NumericOperationDescriptor>,std::shared_ptr<const NumericOperationFactory>,const NumericOperationProfile&,Plan);
    std::unique_ptr<PreparedNumericOperation> clone() const override;
    Status copy_state_from(const PreparedNumericOperation&) noexcept override;
    void reset() noexcept override;
    bool owned_resources(domain::ProcessingResources&) const noexcept override;
    Status process(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>,NumericOperationControl) noexcept override;
private:
    Status preflight(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>) noexcept;
    Status stage(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>,NumericOperationControl) noexcept;
    std::span<const float> output_data(std::size_t,const std::array<float,6>&) const noexcept;
    Status write_one(std::size_t,NumericOperationOutput&,const NumericOperationOrigin&,const std::array<float,6>&,std::uint32_t) noexcept;
    Status read(std::span<const NumericOperationInput>) noexcept;
    Status validate(std::span<NumericOperationOutput>) noexcept;
    Status write(std::span<NumericOperationOutput>,const NumericOperationOrigin&,const std::array<float,6>&,std::uint32_t) noexcept;
    std::shared_ptr<const NumericOperationDescriptor> descriptor_;
    std::shared_ptr<const NumericOperationFactory> factory_;
    domain::ProcessingAdmissionLimits limits_;Plan plan_;Kernel kernel_;
    std::array<std::vector<float>,6> buffers_;
};
domain::ProcessingSupport assess(const NumericOperationNodeView&,const NumericOperationProfile&) noexcept;
NumericOperationPolicy policy(const Plan&);
}
