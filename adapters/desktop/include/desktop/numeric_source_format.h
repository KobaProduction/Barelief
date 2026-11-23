#pragma once
#include <domain/processing_contracts.h>
#include <QString>
#include <desktop/numeric_source_format_types.h>
#include <optional>
namespace desktop {
std::uint32_t numeric_source_output_count(const domain::ConfiguredProcessingNode&,std::uint32_t native_outputs) noexcept;
// Device discovery declares only the native source. Domain derives dependent
// contracts; generators, clocks, cadence and other source settings stay explicit.
bool resolve_numeric_source_format(domain::NumericProcessingGraph&,domain::NodeId,
    std::uint32_t sample_rate,std::uint32_t outputs,const domain::ProcessingAdmissionLimits& admission,
    QString* error=nullptr,
    NumericSourceFormatDiagnostic* diagnostic=nullptr);
}
