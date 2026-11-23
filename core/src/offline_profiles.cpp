#include "offline_profile_bridge.h"
#include <dsp_kernels/frequency_measurements.h>
#include <signal_contracts/spectral_calibration.h>
#include <utility>

namespace graph_core::offline_analysis {
namespace sdk = dsp_kernels;
using detail::to_sdk;
using detail::from_sdk;

namespace {
std::vector<sdk::CompositionStatistics> to_tracks(std::span<const CompositionStatistics> tracks) {
    return detail::convert_vector<sdk::CompositionStatistics>(tracks, [](const auto& track) { return to_sdk(track); });
}
sdk::CompositionStatistics to_grid(const CompositionStatistics& input) noexcept {
    sdk::CompositionStatistics data;
    data.sample_rate = input.sample_rate;
    data.measured_max_hz = input.measured_max_hz;
    return data;
}
sdk::FrequencyProfile to_curve(const FrequencyProfile& input) {
    sdk::FrequencyProfile data;
    data.compatibility = to_sdk(input.compatibility);
    if (input.curve) {
        data.curve = to_sdk(*input.curve);
    }
    return data;
}
}

const std::size_t max_fft_samples = sdk::max_fft_samples;
static_assert(rms_overflow_band == sdk::rms_overflow_band);
static_assert(resampler_design_version == sdk::PreparedResampler::design_version);

bool combine_frequency_measurements(const ProfileCompatibility& frontend,
    std::span<const CompositionStatistics> tracks, const FrequencyCurveOptions& options,
    FrequencyMeasurements& output, std::string& error) {
    sdk::FrequencyMeasurements result;
    if (!sdk::combine_frequency_measurements(to_sdk(frontend), to_tracks(tracks), to_sdk(options), result, error)) {
        return false;
    }
    output = from_sdk(result);
    return true;
}
bool fit_frequency_measurements(const ProfileCompatibility& frontend, const FrequencyMeasurements& measurements,
    const FrequencyCurveOptions& options, FrequencyProfile& output, std::string& error) {
    sdk::FrequencyProfile result;
    if (!sdk::fit_frequency_measurements(to_sdk(frontend), to_sdk(measurements), to_sdk(options), result, error)) {
        return false;
    }
    output = from_sdk(result);
    return true;
}
bool update_frequency_curve_gains(FrequencyProfile& profile, std::string& error) {
    auto next = to_sdk(profile);
    if (!sdk::update_frequency_curve_gains(next, error)) {
        return false;
    }
    profile = from_sdk(next);
    return true;
}
bool build_frequency_curve(const ProfileCompatibility& frontend, std::span<const CompositionStatistics> tracks,
    const FrequencyCurveOptions& options, FrequencyProfile& output, std::string& error) {
    sdk::FrequencyProfile result;
    if (!sdk::build_frequency_curve(to_sdk(frontend), to_tracks(tracks), to_sdk(options), result, error)) {
        return false;
    }
    output = from_sdk(result);
    return true;
}
bool build_frequency_profile(const ProfileCompatibility& frontend, const ProfileTraining& training,
    std::span<const CompositionStatistics> tracks, FrequencyProfile& output, std::string& error) {
    sdk::FrequencyProfile result;
    if (!sdk::build_frequency_profile(to_sdk(frontend), to_sdk(training), to_tracks(tracks), result, error)) {
        return false;
    }
    output = from_sdk(result);
    return true;
}
bool valid_frequency_curve(const FrequencyProfile& profile) {
    return sdk::valid_frequency_curve(to_sdk(profile));
}
bool resample_frequency_profile(const FrequencyProfile& profile, const ProfileCompatibility& frontend,
    FrequencyProfile& output, std::string& error) {
    sdk::FrequencyProfile result;
    if (!sdk::resample_frequency_profile(to_sdk(profile), to_sdk(frontend), result, error)) {
        return false;
    }
    output = from_sdk(result);
    return true;
}
std::vector<ProfileMismatchReason> profile_mismatches(
    const FrequencyProfile& profile, const ProfileCompatibility& frontend, ProfileMatchScope scope) {
    const auto values = sdk::profile_mismatches(to_sdk(profile), to_sdk(frontend), static_cast<sdk::ProfileMatchScope>(scope));
    return detail::convert_vector<ProfileMismatchReason>(values, [](auto value) {
        return static_cast<ProfileMismatchReason>(value);
    });
}
WindowScaling profile_window_scaling(const ProfileCompatibility& frontend) noexcept {
    const auto scaling = sdk::profile_window_scaling(to_sdk(frontend));
    return {scaling.samples, scaling.sum, scaling.sum_squares};
}
bool valid_profile_settings(const ProfileCompatibility& frontend, const ProfileTraining& training, std::string& error) {
    return sdk::valid_profile_settings(to_sdk(frontend), to_sdk(training), error);
}
bool validate_profile(const FrequencyProfile& profile, const ProfileCompatibility& frontend, std::string& error) {
    return sdk::validate_profile(to_sdk(profile), to_sdk(frontend), error);
}
bool valid_profile_gain(float gain) noexcept {
    return signal_contracts::valid_profile_gain(gain);
}
bool valid_rms_bands(const CompositionStatistics& track) {
    return sdk::valid_rms_bands(to_sdk(track));
}
bool classify_quiet_frames(CompositionStatistics& track, int upper_db) {
    auto result = to_sdk(track);
    if (!sdk::classify_quiet_frames(result, upper_db)) {
        return false;
    }
    track = from_sdk(result);
    return true;
}
double measurement_rate(const CompositionStatistics& track, double fallback) noexcept {
    return sdk::measurement_rate(to_grid(track), fallback);
}
bool valid_measurement_grid(const CompositionStatistics& track, double fallback) noexcept {
    return sdk::valid_measurement_grid(to_grid(track), fallback);
}
bool measured_frequency(const CompositionStatistics& track, double fallback, double hz) noexcept {
    return sdk::measured_frequency(to_grid(track), fallback, hz);
}
double sample_measured_spectrum(std::span<const double> values, double rate, double hz) noexcept {
    return sdk::sample_measured_spectrum(values, rate, hz);
}
struct PreparedCurve::Impl {
    sdk::FrequencyProfile profile;
};
PreparedCurve::PreparedCurve(const FrequencyProfile& profile) : impl_(std::make_unique<Impl>(Impl{to_curve(profile)})) {}
PreparedCurve::~PreparedCurve() = default;

double PreparedCurve::gain(double hz) const noexcept {
    return sdk::frequency_curve_gain(impl_->profile, hz);
}
double PreparedCurve::amplitude(double hz) const noexcept {
    return sdk::frequency_curve_amplitude(impl_->profile, hz);
}
}
