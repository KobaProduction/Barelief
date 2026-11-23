#pragma once

#include <graph_core/frame_contract.h>
#include <domain/graph/node_factory.h>
#include <domain/processing_contracts.h>

namespace graph_core::preset_graph {
domain::ProcessingParameterValue literal(std::int64_t) noexcept;
domain::ProcessingParameterValue literal(std::uint64_t) noexcept;
domain::ProcessingParameterValue literal(float) noexcept;
domain::ProcessingParameterValue literal(double) noexcept;
bool equals_number(const domain::ProcessingParameterValue*,double) noexcept;

frames::Status own_contract(const frames::DataContract&,const domain::ProcessingAdmissionLimits&,
                            domain::OwnedProcessingContract&);
domain::ProcessingDiagnostic configure_input(domain::ConfiguredProcessingNode&,
    const domain::OwnedProcessingContract&,const domain::ProcessingAdmissionLimits&);
bool install_parameter_ports(domain::ConfiguredProcessingNode&,const domain::ProcessingAdmissionLimits&);
void configure_pcm_conversion(domain::ConverterProcessingParameters&,bool integer) noexcept;
void allow_declared_precision(domain::ConverterProcessingParameters&) noexcept;
void configure_dyadic_gain(domain::ConverterProcessingParameters&,std::uint64_t mantissa,std::int16_t shift) noexcept;
std::uint64_t direct_window_parameter() noexcept;
std::optional<std::array<std::size_t,4>> musical_section_counts(const domain::ConfiguredProcessingNode&);
}
