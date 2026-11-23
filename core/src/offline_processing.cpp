#include "offline_profile_bridge.h"
#include <dsp_kernels/frequency_measurements.h>
#include <dsp_kernels/gaussian_mixture.h>
#include <dsp_kernels/musical_features.h>
#include <dsp_kernels/sample_cadence.h>
#include <dsp_kernels/weighted_mix.h>
#if defined(BARELIEF_OFFLINE_HOST_RESAMPLER)
#include <speex_backend.h>
#endif
#include <array>
#include <utility>

namespace graph_core::offline_analysis {
namespace sdk = dsp_kernels;

namespace {
const sdk::ResamplerBackendFactory* host_resampler() noexcept {
#if defined(BARELIEF_OFFLINE_HOST_RESAMPLER)
    return &desktop_resampling::speex_backend_factory();
#else
    return nullptr;
#endif
}
template<class Target, class Source, class Parse>
bool parse_enum(std::string_view text, Target& output, Parse parse) noexcept {
    Source value{};
    if (!parse(text, value)) {
        return false;
    }
    output = static_cast<Target>(value);
    return true;
}
}
std::string_view window_function_name(WindowFunction value) noexcept {
    return sdk::window_function_name(static_cast<sdk::WindowFunction>(value));
}
bool parse_window_function(std::string_view name, WindowFunction& result) noexcept {
    return parse_enum<WindowFunction, sdk::WindowFunction>(name, result, sdk::parse_window_function);
}
std::string_view spectrum_projection_name(SpectrumProjection value) noexcept {
    return sdk::spectrum_projection_name(static_cast<sdk::SpectrumProjection>(value));
}
bool parse_spectrum_projection(std::string_view name, SpectrumProjection& result) noexcept {
    return parse_enum<SpectrumProjection, sdk::SpectrumProjection>(name, result, sdk::parse_spectrum_projection);
}
std::string_view resampler_mode_name(ResamplerMode value) noexcept {
    return signal_contracts::resampler_mode_name(static_cast<sdk::ResamplerMode>(value));
}
bool parse_resampler_mode(std::string_view name, ResamplerMode& result) noexcept {
    return parse_enum<ResamplerMode, sdk::ResamplerMode>(name, result, signal_contracts::parse_resampler_mode);
}
std::span<const ResamplerMode> resampler_modes() noexcept {
    static const auto modes = [] {
        std::array<ResamplerMode, signal_contracts::resampler_policy_registry.size()> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            values[index] = static_cast<ResamplerMode>(signal_contracts::resampler_policy_registry[index].mode);
        }
        return values;
    }();
    return modes;
}
std::span<const SpectrumProjection> amplitude_spectrum_projections() noexcept {
    static const auto modes = [] {
        constexpr auto count = static_cast<std::size_t>(SpectrumProjection::WindowScaledMagnitude) + 1;
        std::array<SpectrumProjection, count> values{};
        const auto original = sdk::amplitude_spectrum_projections();
        for (std::size_t index = 0; index < original.size(); ++index) {
            values[index] = static_cast<SpectrumProjection>(original[index]);
        }
        return values;
    }();
    return std::span(modes).first(sdk::amplitude_spectrum_projections().size());
}
double note_frequency_hz(double midi, double a4_hz) noexcept {
    return sdk::note_frequency_hz(midi, a4_hz);
}
std::optional<double> normalized_weight_fraction(std::span<const double> weights, std::size_t index) noexcept {
    return sdk::normalized_weight_fraction(weights, index);
}

struct PreparedResampler::Impl {
    sdk::PreparedResampler value;
};
PreparedResampler::PreparedResampler() : impl_(std::make_unique<Impl>()) {}
PreparedResampler::~PreparedResampler() = default;

bool PreparedResampler::prepare(const ResamplerConfig& config) {
    return impl_->value.prepare({static_cast<sdk::ResamplerMode>(config.mode), config.input_rate, config.output_rate,
                                 config.channels, config.quality}, host_resampler());
}
bool PreparedResampler::process(std::span<const float> input, std::size_t frames, std::size_t extent,
    std::span<float> output, std::size_t capacity, std::size_t& written) noexcept {
    return impl_->value.process(input, frames, extent, output, capacity, written);
}
std::size_t PreparedResampler::maximum_output(std::size_t frames, std::uint32_t input, std::uint32_t output) noexcept {
    return sdk::PreparedResampler::maximum_output(frames, input, output);
}
std::uint32_t PreparedResampler::output_rate() const noexcept {
    return impl_->value.output_rate();
}
ResamplerResources PreparedResampler::resources() const noexcept {
    const auto r = impl_->value.resources();
    return {r.owned_bytes, r.coefficient_bytes, r.state_bytes, r.fixed_delay_input_samples,
            r.frequency_dependent_delay, r.experimental, r.alias_warning};
}

struct PreparedSpectrum::Impl {
    sdk::PreparedRfft fft;
    sdk::PreparedSpectrumProjection projection;
    sdk::CompositionStatistics statistics;
    std::vector<float> weights, windowed, raw;
};
PreparedSpectrum::PreparedSpectrum() : impl_(std::make_unique<Impl>()) {}
PreparedSpectrum::~PreparedSpectrum() = default;

bool PreparedSpectrum::prepare(const ProfileCompatibility& profile) {
    auto next = std::make_unique<Impl>();
    const auto config = detail::to_sdk(profile);
    if (!next->fft.prepare(config.fft_size) ||
        !next->projection.prepare(config.fft_size, config.sample_rate, sdk::profile_window_scaling(config), config.projection)) {
        return false;
    }
    next->weights.resize(config.fft_size);
    next->windowed.resize(config.fft_size);
    next->raw.resize(2 * (config.fft_size / 2 + 1));
    sdk::window(next->weights, config.window);
    impl_ = std::move(next);
    return true;
}
bool PreparedSpectrum::process(std::span<const float> input, std::span<float> output) noexcept {
    if (input.size() != impl_->windowed.size()) {
        return false;
    }
    for (std::size_t index = 0; index < input.size(); ++index) {
        impl_->windowed[index] = input[index] * impl_->weights[index];
    }
    return impl_->fft.process(impl_->windowed, impl_->raw) && impl_->projection.process(impl_->raw, output);
}
void PreparedSpectrum::accumulate_rms_band(double rms, std::span<const float> spectrum) {
    sdk::accumulate_rms_band(impl_->statistics, rms, spectrum);
}
std::vector<CompositionStatistics::RmsBand> PreparedSpectrum::take_rms_bands() {
    auto bands = std::move(impl_->statistics.rms_bands);
    return detail::convert_vector<CompositionStatistics::RmsBand>(bands, [](auto& band) {
        return CompositionStatistics::RmsBand{band.index, band.frames, band.square_sum,
            std::move(band.mean_spectrum), std::move(band.peak_spectrum)};
    });
}

bool SampleCadence::prepare(std::uint32_t rate, std::uint64_t numerator, std::uint64_t divisor) noexcept {
    sdk::SampleCadence source;
    const bool result = source.prepare(rate, numerator, divisor);
    *this = {source.base, source.fraction, source.denominator, source.remainder};
    return result;
}
std::size_t SampleCadence::next() noexcept {
    return sdk::next_sample_hop(base, fraction, denominator, remainder);
}
bool admissible_gaussian_mixture(const GaussianMixtureData& data) {
    sdk::PreparedGaussianMixture mixture;
    return mixture.prepare({data.features, data.components, static_cast<sdk::GaussianCovariance>(data.covariance),
                            data.weights, data.means, data.covariances});
}
}
