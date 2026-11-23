// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_graph_adapters/preset_geometry.h>

#include <dsp_kernels/sequence_statistics.h>
#include <dsp_kernels/vector_normalization.h>
#include <rhythm_reference_ports/adaptive_peak_picker.h>
#include <rhythm_reference_ports/context_beat_tracker.h>
#include <rhythm_reference_ports/onset_recipes.h>
#include <rhythm_reference_ports/reference_window.h>
#include <rhythm_reference_ports/spectral_window.h>
#include <rhythm_reference_ports/triangular_spectral_bands.h>

namespace rhythm_graph_adapters::preset {
namespace reference=rhythm_reference_ports;

std::optional<std::vector<float>> essentia_window(std::size_t size) {
    std::vector<float> values(size);
    reference::SpectralWindowConfig config;
    config.precision=dsp_kernels::NumericalPrecision::DesktopReference;
    if(!reference::spectral_window(values,config))return std::nullopt;
    return values;
}
std::optional<std::vector<float>> essentia_mel_weights(std::size_t bins,std::size_t bands,float low,float high) {
    if(!bands || bands>SIZE_MAX-2)return std::nullopt;
    std::vector<float> edges(bands+2);
    reference::TriangularSpectralBandConfig config;
    config.weighting=reference::TriangleWarp::Log10Mel;
    reference::PreparedTriangularSpectralBands projection;
    if(!reference::warped_band_edges(edges,low,high,config.weighting) || !projection.prepare(bins,edges,config))
        return std::nullopt;
    const auto weights=projection.weights();
    return std::vector<float>(weights.begin(),weights.end());
}
std::optional<std::vector<float>> essentia_rayleigh(std::size_t count,float scale,bool normalized) {
    std::vector<float> result(count);
    if(!dsp_kernels::rayleigh_weights(result,scale) ||
        (normalized && !dsp_kernels::normalize_vector(result,dsp_kernels::VectorNormalization::Sum)))
        return std::nullopt;
    return result;
}
std::optional<std::vector<float>> aubio_window(std::size_t size) {
    std::vector<float> result(size);
    if(!reference::analysis_window(result,reference::AnalysisWindowShape::PeriodicHann))return std::nullopt;
    return result;
}
namespace {
std::optional<std::vector<float>> context_weights(reference::ContextBeatTrackerConfig config) {
    std::vector<float> result(config.window);
    if(!reference::context_detection_weights(config,result))return std::nullopt;
    return result;
}
}
std::optional<std::vector<float>> aubio_context_weights(std::size_t window,float rate,float preferred_bpm) {
    reference::ContextBeatTrackerConfig config;
    config.window=window;
    config.frame_rate=rate;
    config.preferred_bpm=preferred_bpm;
    return context_weights(config);
}
std::optional<std::vector<float>> aubio_default_context_weights() {return context_weights({});}

static_assert(unsigned(AubioDescriptor::SpectralFlux)==unsigned(reference::OnsetRecipe::SpectralFlux));
static_assert(unsigned(AubioDescriptor::OldDefault)==unsigned(reference::OnsetRecipe::OldDefault));
static_assert(unsigned(BTrackDescriptor::PositiveComplexDifference)==unsigned(reference::PredictiveOnsetMethod::PositiveComplexDifference));
static_assert(unsigned(BTrackDescriptor::PositiveFrequencyDifference)==unsigned(reference::PredictiveOnsetMethod::PositiveFrequencyDifference));

AubioRecipe aubio_descriptor_recipe(AubioDescriptor descriptor) noexcept {
    const auto recipe=reference::onset_recipe_parameters(reference::OnsetRecipe(descriptor));
    return {recipe.threshold,recipe.compression,recipe.delay_hops,recipe.minimum_interval_s,recipe.silence_db,
        recipe.whitening,{recipe.whitening_config.frame_period_s,recipe.whitening_config.relax_time_s,recipe.whitening_config.floor}};
}
std::optional<AubioOnsetTiming> aubio_onset_timing(AubioRecipe recipe,std::uint32_t hop,float rate) noexcept {
    reference::OnsetDecisionConfig config;
    if(!reference::onset_decision_parameters(recipe.delay_hops,recipe.minimum_interval_s,hop,rate,config))
        return std::nullopt;
    return AubioOnsetTiming{config.delay_samples,config.minimum_interval_samples};
}
AubioSmoothing aubio_smoothing() noexcept {return {reference::adaptive_peak_numerator,reference::adaptive_peak_denominator};}
std::uint64_t descriptor_parameter(AubioDescriptor descriptor) noexcept {return std::uint64_t(reference::OnsetRecipe(descriptor));}
std::uint64_t descriptor_parameter(BTrackDescriptor descriptor) noexcept {return std::uint64_t(reference::PredictiveOnsetMethod(descriptor));}
}
