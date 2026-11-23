#include <application/display_analysis.h>
#include <graph_core/offline_analysis.h>

namespace application::display_analysis {
namespace analysis = graph_core::offline_analysis;

double note_frequency_hz(double midi, double a4_hz) noexcept {
    return analysis::note_frequency_hz(midi, a4_hz);
}

std::optional<double> normalized_weight_fraction(std::span<const double> weights, std::size_t index) noexcept {
    return analysis::normalized_weight_fraction(weights, index);
}

std::vector<SpectrumProjection> amplitude_spectrum_projections() {
    const auto projections = analysis::amplitude_spectrum_projections();
    std::vector<SpectrumProjection> result;
    result.reserve(projections.size());
    for (const auto value : projections) {
        result.push_back(static_cast<SpectrumProjection>(static_cast<int>(value)));
    }
    return result;
}

std::string_view spectrum_projection_name(SpectrumProjection value) noexcept {
    return analysis::spectrum_projection_name(static_cast<analysis::SpectrumProjection>(static_cast<int>(value)));
}
}
