#pragma once
#include <application/frequency_analysis.h>
#include <string>

namespace desktop_analysis::offline {
// Evaluate a saved frequency function on an explicit FFT grid and render a
// portable constexpr float table. The caller owns the output file location.
bool frequency_coefficients_cpp_header(const application::frequency_analysis::FrequencyProfile& source,
    const application::frequency_analysis::ProfileCompatibility& target,std::string& header,std::string& error);
}
