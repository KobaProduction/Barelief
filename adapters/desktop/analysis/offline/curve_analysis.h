#pragma once
#include <application/frequency_analysis.h>
#include <memory>

namespace desktop_analysis::offline {
// Immutable, lightweight analysis inputs: no RMS groups or temporal previews.
struct CurveCorpus {
    application::frequency_analysis::ProfileCompatibility calibration;
    std::vector<application::frequency_analysis::CompositionStatistics> tracks;
    // A ready .brprofile stores aggregate measured arrays but not per-track data.
    // These measurements allow re-fitting; aggregation itself cannot be changed.
    std::shared_ptr<const application::frequency_analysis::FrequencyMeasurements> saved_measurements;
    application::frequency_analysis::FrequencyCurveOptions saved_options;
};
struct CurveAnalysis {
    std::shared_ptr<const CurveCorpus> corpus;
    std::shared_ptr<const application::frequency_analysis::FrequencyMeasurements> measurements;
    application::frequency_analysis::FrequencyCurveOptions settings;
    application::frequency_analysis::FrequencyProfile polynomial,piecewise;
    std::string polynomial_error,piecewise_error,error;
    const application::frequency_analysis::FrequencyProfile& selected()const;
};
std::shared_ptr<const CurveCorpus> curve_corpus(const application::frequency_analysis::FrequencyProfile&,
    std::span<const std::uint8_t> included={});
// Large scan summaries retain frequency-aligned mean track maxima, not individual
// track statistics. Only their original aggregation can be refitted.
std::shared_ptr<const CurveCorpus> curve_corpus_summary(
    const application::frequency_analysis::FrequencyProfile&,std::span<const double> contributors);
CurveAnalysis analyze_frequency_curves(std::shared_ptr<const CurveCorpus>,
    const application::frequency_analysis::FrequencyCurveOptions&,std::shared_ptr<const CurveAnalysis> previous={});
}
