#include <graph_core/processing_values.h>

#include <domain/processing_contracts.h>
#include <domain/graph/node_factory.h>
#include <graph_core/detail/frame_bridge.h>
#include <signal_contracts/resampling_policy.h>
#include <algorithm>
#include <iterator>

namespace graph_core::processing_values {
namespace {
signal_contracts::Dyadic sdk_value(const Dyadic& value) noexcept {return {value.numerator,value.exponent2};}
Dyadic from_sdk(const signal_contracts::Dyadic& value) noexcept {return {value.numerator,value.exponent2};}
ConversionPolicy from_sdk(const signal_contracts::ConversionPolicy& value) noexcept {
    return {Rounding(value.rounding),Overflow(value.overflow),PrecisionLoss(value.precision_loss),NonFinite(value.nonfinite),
        {ScaleMode(value.scaling.mode),from_sdk(value.scaling.gain),from_sdk(value.scaling.offset)},
        value.nan_replacement,value.negative_inf_replacement,value.positive_inf_replacement};
}
}

domain::ProcessingDiagnostic configure_input(domain::ConfiguredProcessingNode& node,const frames::DataContract& contract,
    const domain::ProcessingAdmissionLimits& limits) {
    return domain::configure_processing_input(node,frames::detail::wire_contract(contract),limits);
}
frames::Status musical_spectrogram_outputs(const domain::ConfiguredProcessingNode& node,const frames::NumericContract& contract,
    std::array<domain::OwnedProcessingContract,4>& out,std::array<std::size_t,4>* sections) noexcept {
    return frames::Status(domain::musical_spectrogram_output_contracts(node,frames::detail::wire_contract(contract),out,sections));
}
frames::Status resolve_parameter(const domain::ResolvedProcessingNode& node,std::string_view key,
    std::variant<frames::Number,bool,std::string_view,std::span<const float>>& out) noexcept {
    return frames::Status(domain::resolve_processing_parameter(node,key,out));
}
frames::Status attach_parameter_ports(domain::ConfiguredProcessingNode& node,const domain::ProcessingAdmissionLimits& admission) noexcept {
    return frames::Status(domain::attach_numeric_parameter_ports(node,admission));
}
frames::Status owned_graph_bytes(const domain::NumericProcessingGraph& graph,const domain::ProcessingAdmissionLimits& admission,std::size_t& out) noexcept {
    return frames::Status(domain::processing_graph_owned_bytes(graph,admission,out));
}
frames::Status copy_admitted_execution_graph(const domain::NumericProcessingGraph& source,
    const domain::ProcessingAdmissionLimits& admission,domain::NumericProcessingGraph& out) {
    std::size_t owned=0;
    const auto status=owned_graph_bytes(source,admission,owned);
    if(status!=frames::Status::ok)return status;
    out=domain::copy_executable_processing_graph(source);
    return frames::Status::ok;
}
frames::Status array_values(const domain::ConfiguredProcessingNode& node,std::span<float> out,std::size_t& count) noexcept {
    return frames::Status(domain::array_generator_values(node,out,count));
}
ConversionPolicy edge_conversion_policy(std::uint8_t mode) noexcept {return from_sdk(domain::edge_conversion_policy(mode));}
ConversionPolicy converter_policy(const domain::ConverterProcessingParameters& parameters) noexcept {
    return from_sdk(parameters.policy);
}
void set_converter_policy(domain::ConverterProcessingParameters& parameters,const ConversionPolicy& value) noexcept {
    namespace sdk=signal_contracts;
    parameters.policy={sdk::Rounding(value.rounding),sdk::Overflow(value.overflow),sdk::PrecisionLoss(value.precision_loss),
        sdk::NonFinite(value.nonfinite),{sdk::ScaleMode(value.scaling.mode),sdk_value(value.scaling.gain),sdk_value(value.scaling.offset)},
        value.nan_replacement,value.negative_inf_replacement,value.positive_inf_replacement};
}
ReductionConversion reduction_policy(const domain::ReduceProcessingParameters& input) noexcept {
    return {PrecisionLoss(input.precision_loss),Rounding(input.rounding)};
}
void set_reduction_policy(domain::ReduceProcessingParameters& out,ReductionConversion value) noexcept {
    out.precision_loss=signal_contracts::PrecisionLoss(value.precision_loss);
    out.rounding=signal_contracts::Rounding(value.rounding);
}
std::vector<OscillatorParameters> oscillators(const domain::SignalGeneratorProcessingParameters& input) {
    std::vector<OscillatorParameters> result;
    result.reserve(input.oscillators.size());
    std::transform(input.oscillators.begin(),input.oscillators.end(),std::back_inserter(result),[](const auto& item){
        return OscillatorParameters{item.id,item.enabled,item.frequency_hz,item.amplitude,item.phase_radians,
            item.attack_seconds,item.release_seconds};
    });
    return result;
}
void set_oscillators(domain::SignalGeneratorProcessingParameters& out,std::span<const OscillatorParameters> input) {
    out.oscillators.clear();
    out.oscillators.reserve(input.size());
    std::transform(input.begin(),input.end(),std::back_inserter(out.oscillators),[](const auto& item){
        return signal_contracts::OscillatorParameters{item.id,item.enabled,item.frequency_hz,item.amplitude,item.phase_radians,
            item.attack_seconds,item.release_seconds};
    });
}
std::size_t oscillator_capacity() noexcept {return signal_contracts::max_oscillators;}
std::span<const ResamplerPolicy,resampler_policy_count> resampler_policies() noexcept {
    static_assert(resampler_policy_count==signal_contracts::resampler_policy_registry.size());
    static const auto policies=[] {
        std::array<ResamplerPolicy,resampler_policy_count> result;
        const auto source=signal_contracts::resampler_policies();
        std::transform(source.begin(),source.end(),result.begin(),[](const auto& item){
            return ResamplerPolicy{ResamplerMode(item.mode),item.id};
        });
        return result;
    }();
    return policies;
}
bool dtype_conversion_is_exact(frames::DType from,frames::DType to) noexcept {
    return domain::dtype_conversion_is_exact(signal_contracts::DType(from),signal_contracts::DType(to));
}
bool valid_execution_interval(frames::Ratio interval) noexcept {
    return domain::valid_execution_interval({interval.numerator,interval.denominator});
}
frames::Ratio execution_interval(const domain::NumericProcessingGraph& graph) noexcept {
    return {graph.execution_interval.numerator,graph.execution_interval.denominator};
}
void set_execution_interval(domain::NumericProcessingGraph& graph,frames::Ratio interval) noexcept {
    graph.execution_interval={interval.numerator,interval.denominator};
}
void set_frame_limits(domain::ProcessingAdmissionLimits& limits,const frames::Limits& frame) noexcept {
    limits.frame=frames::detail::wire_limits(frame);
}
}
