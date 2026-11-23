#pragma once

#include <graph_core/frame.h>
#include <span>
#include <vector>

namespace domain {
struct ConverterProcessingParameters;
struct ReduceProcessingParameters;
struct SignalGeneratorProcessingParameters;
struct ProcessingAdmissionLimits;
struct NumericProcessingGraph;
struct ConfiguredProcessingNode;
struct ResolvedProcessingNode;
struct ProcessingDiagnostic;
class OwnedProcessingContract;
}

namespace graph_core::processing_values {
enum class Rounding {TowardZero,NearestTiesEven};
enum class Overflow {Reject,Saturate};
enum class PrecisionLoss {RejectInexact,AllowDeclared};
enum class NonFinite {Reject,ReplaceFinite,ClampFinite};
enum class ScaleMode {Identity,IntegerAffine,DyadicAffine,PcmNormalize,PcmDenormalize,Binary64Affine};
struct Dyadic {frames::Number numerator=std::int64_t{0};std::int16_t exponent2=0;};
struct Scaling {ScaleMode mode=ScaleMode::Identity;Dyadic gain{std::int64_t{1},0},offset{};};
struct ConversionPolicy {
    Rounding rounding=Rounding::NearestTiesEven;
    Overflow overflow=Overflow::Reject;
    PrecisionLoss precision_loss=PrecisionLoss::RejectInexact;
    NonFinite nonfinite=NonFinite::Reject;
    Scaling scaling;
    frames::Number nan_replacement=std::int64_t{0},negative_inf_replacement=std::int64_t{0},positive_inf_replacement=std::int64_t{0};
};
struct ReductionConversion {
    PrecisionLoss precision_loss=PrecisionLoss::RejectInexact;
    Rounding rounding=Rounding::NearestTiesEven;
};
struct OscillatorParameters {
    std::uint64_t id=1;
    bool enabled=true;
    double frequency_hz=440,amplitude=.5,phase_radians=0;
    double attack_seconds=0,release_seconds=0;
};

domain::ProcessingDiagnostic configure_input(domain::ConfiguredProcessingNode&,const frames::DataContract&,
    const domain::ProcessingAdmissionLimits&);
frames::Status musical_spectrogram_outputs(const domain::ConfiguredProcessingNode&,const frames::NumericContract&,
    std::array<domain::OwnedProcessingContract,4>&,std::array<std::size_t,4>* sections) noexcept;
frames::Status resolve_parameter(const domain::ResolvedProcessingNode&,std::string_view,
    std::variant<frames::Number,bool,std::string_view,std::span<const float>>&) noexcept;
frames::Status attach_parameter_ports(domain::ConfiguredProcessingNode&,const domain::ProcessingAdmissionLimits&) noexcept;
frames::Status owned_graph_bytes(const domain::NumericProcessingGraph&,const domain::ProcessingAdmissionLimits&,std::size_t&) noexcept;
frames::Status copy_admitted_execution_graph(const domain::NumericProcessingGraph&,const domain::ProcessingAdmissionLimits&,domain::NumericProcessingGraph&);
frames::Status array_values(const domain::ConfiguredProcessingNode&,std::span<float>,std::size_t&) noexcept;
ConversionPolicy edge_conversion_policy(std::uint8_t) noexcept;
ConversionPolicy converter_policy(const domain::ConverterProcessingParameters&) noexcept;
void set_converter_policy(domain::ConverterProcessingParameters&,const ConversionPolicy&) noexcept;
ReductionConversion reduction_policy(const domain::ReduceProcessingParameters&) noexcept;
void set_reduction_policy(domain::ReduceProcessingParameters&,ReductionConversion) noexcept;
std::vector<OscillatorParameters> oscillators(const domain::SignalGeneratorProcessingParameters&);
void set_oscillators(domain::SignalGeneratorProcessingParameters&,std::span<const OscillatorParameters>);
std::size_t oscillator_capacity() noexcept;

enum class ResamplerMode {Bypass,ExistingFir,CompactFir,SpeexDsp,IirExperimental,LinearDiagnostic,SpeexDspQ15};
struct ResamplerPolicy {ResamplerMode mode;std::string_view id;};
inline constexpr std::size_t resampler_policy_count=7;
std::span<const ResamplerPolicy,resampler_policy_count> resampler_policies() noexcept;
bool dtype_conversion_is_exact(frames::DType,frames::DType) noexcept;
bool valid_execution_interval(frames::Ratio) noexcept;
frames::Ratio execution_interval(const domain::NumericProcessingGraph&) noexcept;
void set_execution_interval(domain::NumericProcessingGraph&,frames::Ratio) noexcept;
void set_frame_limits(domain::ProcessingAdmissionLimits&,const frames::Limits&) noexcept;
}
