#include <graph_core/preset_graph.h>

#include <domain/music/contracts.h>
#include <graph_core/detail/frame_bridge.h>
#include <signal_contracts/window_policy.h>
#include <cmath>
#include <type_traits>

namespace graph_core::preset_graph {
namespace sc=signal_contracts;
domain::ProcessingParameterValue literal(std::int64_t value) noexcept {return sc::NumericLiteral{value};}
domain::ProcessingParameterValue literal(std::uint64_t value) noexcept {return sc::NumericLiteral{value};}
domain::ProcessingParameterValue literal(float value) noexcept {return sc::NumericLiteral{value};}
domain::ProcessingParameterValue literal(double value) noexcept {return sc::NumericLiteral{value};}
bool equals_number(const domain::ProcessingParameterValue* parameter,double expected) noexcept {
    const auto* number=parameter?std::get_if<sc::NumericLiteral>(parameter):nullptr;
    return number && std::visit([expected](auto value) {
        if constexpr(std::is_floating_point_v<decltype(value)>)
            return std::isfinite(value) && value==decltype(value)(expected);
        else
            return double(value)==expected;
    },*number);
}
frames::Status own_contract(const frames::DataContract& contract,const domain::ProcessingAdmissionLimits& limits,
                            domain::OwnedProcessingContract& result) {
    return frames::Status(domain::own_processing_contract(frames::detail::wire_contract(contract),
        limits.frame,limits.max_owned_metadata_bytes,result));
}
domain::ProcessingDiagnostic configure_input(domain::ConfiguredProcessingNode& node,
    const domain::OwnedProcessingContract& input,const domain::ProcessingAdmissionLimits& limits) {
    return domain::configure_processing_input(node,input.view(),limits);
}
bool install_parameter_ports(domain::ConfiguredProcessingNode& node,const domain::ProcessingAdmissionLimits& limits) {
    return domain::attach_numeric_parameter_ports(node,limits)==sc::Status::ok;
}
void configure_pcm_conversion(domain::ConverterProcessingParameters& parameters,bool integer) noexcept {
    parameters.policy.scaling.mode=integer?sc::ScaleMode::PcmDenormalize:sc::ScaleMode::PcmNormalize;
    allow_declared_precision(parameters);
    parameters.policy.overflow=sc::Overflow::Saturate;
}
void allow_declared_precision(domain::ConverterProcessingParameters& parameters) noexcept {
    parameters.policy.precision_loss=sc::PrecisionLoss::AllowDeclared;
}
void configure_dyadic_gain(domain::ConverterProcessingParameters& parameters,std::uint64_t mantissa,std::int16_t shift) noexcept {
    allow_declared_precision(parameters);
    parameters.policy.scaling.mode=sc::ScaleMode::DyadicAffine;
    parameters.policy.scaling.gain={mantissa,shift};
}
std::uint64_t direct_window_parameter() noexcept {return std::uint64_t(sc::WindowEvaluation::Direct);}
std::optional<std::array<std::size_t,4>> musical_section_counts(const domain::ConfiguredProcessingNode& node) {
    if(node.inputs.empty())return std::nullopt;
    const auto contract=node.inputs.front().contract.view();
    const auto* numeric=std::get_if<sc::NumericContract>(&contract);
    std::array<domain::OwnedProcessingContract,4> outputs;
    std::array<std::size_t,4> counts{};
    if(!numeric || domain::musical_spectrogram_output_contracts(node,*numeric,outputs,&counts)!=sc::Status::ok)
        return std::nullopt;
    return counts;
}
}
