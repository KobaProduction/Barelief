#pragma once
#include <graph_core/offline_analysis.h>
#include <dsp_kernels/frequency_profile.h>
#include <utility>

namespace graph_core::offline_analysis::detail {
namespace sdk = dsp_kernels;

template<class To, class Range, class Convert>
std::vector<To> convert_vector(Range&& values, Convert convert) {
    std::vector<To> result;
    result.reserve(values.size());
    for (auto&& value : values) {
        result.push_back(convert(value));
    }
    return result;
}

inline sdk::SpectrumProjectionOptions to_sdk(const SpectrumProjectionOptions& input) {
    return {
        .representation = static_cast<decltype(sdk::SpectrumProjectionOptions::representation)>(input.representation),
        .compensate = input.compensate,
        .magnitude_norm = static_cast<decltype(sdk::SpectrumProjectionOptions::magnitude_norm)>(input.magnitude_norm),
        .zero_phase = static_cast<decltype(sdk::SpectrumProjectionOptions::zero_phase)>(input.zero_phase),
        .magnitude_exponent = input.magnitude_exponent,
        .real_endpoints = input.real_endpoints
    };
}

inline SpectrumProjectionOptions from_sdk(const sdk::SpectrumProjectionOptions& input) {
    return {
        .representation = static_cast<decltype(SpectrumProjectionOptions::representation)>(input.representation),
        .compensate = input.compensate,
        .magnitude_norm = static_cast<decltype(SpectrumProjectionOptions::magnitude_norm)>(input.magnitude_norm),
        .zero_phase = static_cast<decltype(SpectrumProjectionOptions::zero_phase)>(input.zero_phase),
        .magnitude_exponent = input.magnitude_exponent,
        .real_endpoints = input.real_endpoints
    };
}

inline sdk::ProfileCompatibility to_sdk(const ProfileCompatibility& input) {
    return {
        .sample_rate = input.sample_rate,
        .fft_size = input.fft_size,
        .window = static_cast<decltype(sdk::ProfileCompatibility::window)>(input.window),
        .coherent_gain = input.coherent_gain,
        .power_gain = input.power_gain,
        .include_dc = input.include_dc,
        .include_nyquist = input.include_nyquist,
        .channel_policy = static_cast<decltype(sdk::ProfileCompatibility::channel_policy)>(input.channel_policy),
        .channel_index = input.channel_index,
        .projection = to_sdk(input.projection),
        .reference = input.reference,
        .floor_db = input.floor_db,
        .resampler_mode = static_cast<decltype(sdk::ProfileCompatibility::resampler_mode)>(input.resampler_mode),
        .resampler_quality = input.resampler_quality,
        .resampler_design_version = input.resampler_design_version
    };
}

inline ProfileCompatibility from_sdk(const sdk::ProfileCompatibility& input) {
    return {
        .sample_rate = input.sample_rate,
        .fft_size = input.fft_size,
        .window = static_cast<decltype(ProfileCompatibility::window)>(input.window),
        .coherent_gain = input.coherent_gain,
        .power_gain = input.power_gain,
        .include_dc = input.include_dc,
        .include_nyquist = input.include_nyquist,
        .channel_policy = static_cast<decltype(ProfileCompatibility::channel_policy)>(input.channel_policy),
        .channel_index = input.channel_index,
        .projection = from_sdk(input.projection),
        .reference = input.reference,
        .floor_db = input.floor_db,
        .resampler_mode = static_cast<decltype(ProfileCompatibility::resampler_mode)>(input.resampler_mode),
        .resampler_quality = input.resampler_quality,
        .resampler_design_version = input.resampler_design_version
    };
}

inline sdk::ProfileTraining to_sdk(const ProfileTraining& input) {
    return {
        .gain_mode = static_cast<decltype(sdk::ProfileTraining::gain_mode)>(input.gain_mode),
        .silence_rms = input.silence_rms,
        .min_gain = input.min_gain,
        .max_gain = input.max_gain,
        .smoothing_radius = input.smoothing_radius,
        .hop = input.hop,
        .interval_numerator = input.interval_numerator,
        .interval_denominator = input.interval_denominator
    };
}

inline ProfileTraining from_sdk(const sdk::ProfileTraining& input) {
    return {
        .gain_mode = static_cast<decltype(ProfileTraining::gain_mode)>(input.gain_mode),
        .silence_rms = input.silence_rms,
        .min_gain = input.min_gain,
        .max_gain = input.max_gain,
        .smoothing_radius = input.smoothing_radius,
        .hop = input.hop,
        .interval_numerator = input.interval_numerator,
        .interval_denominator = input.interval_denominator
    };
}

inline sdk::CompositionStatistics::RmsBand to_sdk(const CompositionStatistics::RmsBand& input) {
    return {
        .index = input.index,
        .frames = input.frames,
        .square_sum = input.square_sum,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum
    };
}

inline CompositionStatistics::RmsBand from_sdk(const sdk::CompositionStatistics::RmsBand& input) {
    return {
        .index = input.index,
        .frames = input.frames,
        .square_sum = input.square_sum,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum
    };
}

inline sdk::CompositionStatistics to_sdk(const CompositionStatistics& input) {
    return {
        .source = input.source,
        .frames = input.frames,
        .active_frames = input.active_frames,
        .samples = input.samples,
        .rms = input.rms,
        .digital_silence_frames = input.digital_silence_frames,
        .quiet_frames = input.quiet_frames,
        .quiet_rms = input.quiet_rms,
        .minimum_frame_rms = input.minimum_frame_rms,
        .maximum_frame_rms = input.maximum_frame_rms,
        .measured_max_hz = input.measured_max_hz,
        .quiet_mean_spectrum = input.quiet_mean_spectrum,
        .quiet_peak_spectrum = input.quiet_peak_spectrum,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum,
        .frequency_presence = input.frequency_presence,
        .source_sample_rate = input.source_sample_rate,
        .sample_rate = input.sample_rate,
        .rms_statistics_version = input.rms_statistics_version,
        .rms_bands = convert_vector<sdk::CompositionStatistics::RmsBand>(input.rms_bands, [](const auto& entry) { return to_sdk(entry); })
    };
}

inline CompositionStatistics from_sdk(const sdk::CompositionStatistics& input) {
    return {
        .source = input.source,
        .frames = input.frames,
        .active_frames = input.active_frames,
        .samples = input.samples,
        .rms = input.rms,
        .digital_silence_frames = input.digital_silence_frames,
        .quiet_frames = input.quiet_frames,
        .quiet_rms = input.quiet_rms,
        .minimum_frame_rms = input.minimum_frame_rms,
        .maximum_frame_rms = input.maximum_frame_rms,
        .measured_max_hz = input.measured_max_hz,
        .quiet_mean_spectrum = input.quiet_mean_spectrum,
        .quiet_peak_spectrum = input.quiet_peak_spectrum,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum,
        .frequency_presence = input.frequency_presence,
        .source_sample_rate = input.source_sample_rate,
        .sample_rate = input.sample_rate,
        .rms_statistics_version = input.rms_statistics_version,
        .rms_bands = convert_vector<CompositionStatistics::RmsBand>(input.rms_bands, [](const auto& entry) { return from_sdk(entry); })
    };
}

inline sdk::FrequencyCurveOptions to_sdk(const FrequencyCurveOptions& input) {
    return {
        .aggregation = static_cast<decltype(sdk::FrequencyCurveOptions::aggregation)>(input.aggregation),
        .approximation = static_cast<decltype(sdk::FrequencyCurveOptions::approximation)>(input.approximation),
        .percentile = input.percentile,
        .regularization_db = input.regularization_db,
        .max_gain = input.max_gain,
        .polynomial_degree = input.polynomial_degree,
        .segments = input.segments,
        .knot_spacing = static_cast<decltype(sdk::FrequencyCurveOptions::knot_spacing)>(input.knot_spacing),
        .level_reference = static_cast<decltype(sdk::FrequencyCurveOptions::level_reference)>(input.level_reference)
    };
}

inline FrequencyCurveOptions from_sdk(const sdk::FrequencyCurveOptions& input) {
    return {
        .aggregation = static_cast<decltype(FrequencyCurveOptions::aggregation)>(input.aggregation),
        .approximation = static_cast<decltype(FrequencyCurveOptions::approximation)>(input.approximation),
        .percentile = input.percentile,
        .regularization_db = input.regularization_db,
        .max_gain = input.max_gain,
        .polynomial_degree = input.polynomial_degree,
        .segments = input.segments,
        .knot_spacing = static_cast<decltype(FrequencyCurveOptions::knot_spacing)>(input.knot_spacing),
        .level_reference = static_cast<decltype(FrequencyCurveOptions::level_reference)>(input.level_reference)
    };
}

inline sdk::FrequencyCurve to_sdk(const FrequencyCurve& input) {
    return {
        .options = to_sdk(input.options),
        .minimum_hz = input.minimum_hz,
        .maximum_hz = input.maximum_hz,
        .fit_rmse_db = input.fit_rmse_db,
        .coefficients = input.coefficients,
        .knot_hz = input.knot_hz,
        .log_amplitude = input.log_amplitude,
        .slopes = input.slopes,
        .measured_spectrum = input.measured_spectrum,
        .measurement_hz = input.measurement_hz,
        .mean_amplitude = input.mean_amplitude,
        .contributors = input.contributors,
        .edge_hz = input.edge_hz
    };
}

inline FrequencyCurve from_sdk(const sdk::FrequencyCurve& input) {
    return {
        .options = from_sdk(input.options),
        .minimum_hz = input.minimum_hz,
        .maximum_hz = input.maximum_hz,
        .fit_rmse_db = input.fit_rmse_db,
        .coefficients = input.coefficients,
        .knot_hz = input.knot_hz,
        .log_amplitude = input.log_amplitude,
        .slopes = input.slopes,
        .measured_spectrum = input.measured_spectrum,
        .measurement_hz = input.measurement_hz,
        .mean_amplitude = input.mean_amplitude,
        .contributors = input.contributors,
        .edge_hz = input.edge_hz
    };
}

inline sdk::FrequencyMeasurements to_sdk(const FrequencyMeasurements& input) {
    return {
        .hz = input.hz,
        .mean_amplitude = input.mean_amplitude,
        .maxima = input.maxima,
        .contributors = input.contributors,
        .edge_hz = input.edge_hz
    };
}

inline FrequencyMeasurements from_sdk(const sdk::FrequencyMeasurements& input) {
    return {
        .hz = input.hz,
        .mean_amplitude = input.mean_amplitude,
        .maxima = input.maxima,
        .contributors = input.contributors,
        .edge_hz = input.edge_hz
    };
}

inline sdk::FrequencyProfile to_sdk(const FrequencyProfile& input) {
    return {
        .compatibility = to_sdk(input.compatibility),
        .training = to_sdk(input.training),
        .gains = input.gains,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum,
        .frequency_presence = input.frequency_presence,
        .compositions = convert_vector<sdk::CompositionStatistics>(input.compositions, [](const auto& entry) { return to_sdk(entry); }),
        .curve = input.curve ? std::optional<sdk::FrequencyCurve>(to_sdk(*input.curve)) : std::nullopt
    };
}

inline FrequencyProfile from_sdk(const sdk::FrequencyProfile& input) {
    return {
        .compatibility = from_sdk(input.compatibility),
        .training = from_sdk(input.training),
        .gains = input.gains,
        .mean_spectrum = input.mean_spectrum,
        .peak_spectrum = input.peak_spectrum,
        .frequency_presence = input.frequency_presence,
        .compositions = convert_vector<CompositionStatistics>(input.compositions, [](const auto& entry) { return from_sdk(entry); }),
        .curve = input.curve ? std::optional<FrequencyCurve>(from_sdk(*input.curve)) : std::nullopt
    };
}
}
