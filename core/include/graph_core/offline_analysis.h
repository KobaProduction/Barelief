#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace graph_core::offline_analysis {
enum class WindowFunction { Hann, Hamming, Blackman, Rectangular, Bartlett, BlackmanHarris, FlatTop };
enum class ResamplerMode { Bypass, ExistingFir, CompactFir, SpeexDsp, IirExperimental, LinearDiagnostic, SpeexDspQ15 };
enum class SpectrumProjection {
    Real, Imaginary, Phase, Magnitude, PeakAmplitude, Power, Psd, RmsAmplitude, BinPower, WindowScaledMagnitude
};
enum class ComplexMagnitudeNorm { Hypot, SquaredNorm, ScaledRatioFma };
enum class ZeroMagnitudePhase { Zero, Atan2 };
struct SpectrumProjectionOptions {
    SpectrumProjection representation = SpectrumProjection::Power;
    bool compensate = true;
    ComplexMagnitudeNorm magnitude_norm = ComplexMagnitudeNorm::Hypot;
    ZeroMagnitudePhase zero_phase = ZeroMagnitudePhase::Zero;
    float magnitude_exponent = 1;
    bool real_endpoints = false;
    bool operator==(const SpectrumProjectionOptions&) const = default;
};
struct WindowScaling {
    std::size_t samples = 0;
    double sum = 0, sum_squares = 0;
};
inline constexpr std::uint32_t resampler_design_version = 2;
inline constexpr unsigned rms_overflow_band = 101;
extern const std::size_t max_fft_samples;

enum class ChannelPolicy { Mean, Select };
struct ProfileCompatibility {
    double sample_rate = 32768;
    std::size_t fft_size = 4096;
    WindowFunction window = WindowFunction::Hann;
    // Zero selects sums derived from the explicitly declared window function.
    double coherent_gain = 0, power_gain = 0;
    bool include_dc = true, include_nyquist = true;
    ChannelPolicy channel_policy = ChannelPolicy::Mean;
    std::uint32_t channel_index = 0;
    SpectrumProjectionOptions projection;
    double reference = 1;
    double floor_db = -120;
    // Policy used to convert native PCM to sample_rate. Native identity is the
    // identity branch of the canonical FIR policy, including a missing node.
    ResamplerMode resampler_mode = ResamplerMode::ExistingFir;
    unsigned resampler_quality = 5;
    std::uint32_t resampler_design_version = graph_core::offline_analysis::resampler_design_version;
};
enum class ProfileGainMode { MeanEqualization, PeakNormalization };
struct ProfileTraining {
    // Legacy profiles without a mode remain mean-based.
    ProfileGainMode gain_mode = ProfileGainMode::MeanEqualization;
    double silence_rms = 0.0001;
    double min_gain = 0.1, max_gain = 100;
    std::size_t smoothing_radius = 8;
    std::size_t hop = 273;
    // Nonzero numerator selects rational live-equivalent cadence; zero uses explicit hop.
    std::uint64_t interval_numerator = 1, interval_denominator = 120;
};
struct CompositionStatistics {
    std::string source;
    std::uint64_t frames = 0, active_frames = 0, samples = 0;
    double rms = 0;
    // Raw nonzero windows are retained independently of the diagnostic threshold.
    std::uint64_t digital_silence_frames = 0, quiet_frames = 0;
    double quiet_rms = 0, minimum_frame_rms = 0, maximum_frame_rms = 0;
    double measured_max_hz = 0;
    std::vector<double> quiet_mean_spectrum, quiet_peak_spectrum;
    std::vector<double> mean_spectrum;
    std::vector<double> peak_spectrum;
    std::vector<double> frequency_presence;
    // Zero rates identify legacy measurements on the profile's common grid.
    double source_sample_rate = 0, sample_rate = 0;
    struct RmsBand {
        unsigned index = 0;
        std::uint64_t frames = 0;
        double square_sum = 0;
        std::vector<float> mean_spectrum, peak_spectrum;
    };
    unsigned rms_statistics_version = 0;
    std::vector<RmsBand> rms_bands;
};
enum class PeakAggregation { MeanTrackMaxima, GlobalMaximum, UpperPercentile };
enum class CurveApproximation { Polynomial, PiecewiseSmooth };
// LinearHz is the historical equal-Hz bin partition; logarithmic knots
// retain substantially more low-frequency resolution for new profiles.
enum class CurveKnotSpacing { LinearHz, LogarithmicHz, HybridHz };
// A static correction curve should depend on spectral shape, not recording gain.
// Historical models retain their original meaning. New models normalize only
// after aggregating the unmodified per-track spectral maxima.
enum class CurveLevelReference { AbsoluteAmplitude, TrackSpectralMaximum, CorpusSpectralMaximum };
struct FrequencyCurveOptions {
    PeakAggregation aggregation = PeakAggregation::MeanTrackMaxima;
    CurveApproximation approximation = CurveApproximation::PiecewiseSmooth;
    double percentile = 90, regularization_db = -120, max_gain = 10000;
    unsigned polynomial_degree = 6;
    std::size_t segments = 64;
    CurveKnotSpacing knot_spacing = CurveKnotSpacing::HybridHz;
    CurveLevelReference level_reference = CurveLevelReference::CorpusSpectralMaximum;
};
struct FrequencyCurve {
    FrequencyCurveOptions options;
    double minimum_hz = 0, maximum_hz = 0, fit_rmse_db = 0;
    // Polynomial coefficients use Chebyshev basis on [-1,1] in linear Hz.
    // Piecewise knots hold log amplitude, with monotone cubic Hermite slopes.
    std::vector<double> coefficients, knot_hz, log_amplitude, slopes;
    std::vector<double> measured_spectrum;
    // Explicit physical coordinates. Empty only for imported v1 functions.
    std::vector<double> measurement_hz, mean_amplitude, contributors;
    double edge_hz = 0;
};
struct FrequencyMeasurements {
    std::vector<double> hz, mean_amplitude, maxima, contributors;
    double edge_hz = 0;
};
struct FrequencyProfile;
// Native track grids are combined before any target graph grid is considered.
bool combine_frequency_measurements(const ProfileCompatibility&,
    std::span<const CompositionStatistics>, const FrequencyCurveOptions&,
    FrequencyMeasurements&, std::string& error);
bool fit_frequency_measurements(const ProfileCompatibility&, const FrequencyMeasurements&,
    const FrequencyCurveOptions&, FrequencyProfile&, std::string& error);
bool update_frequency_curve_gains(FrequencyProfile&, std::string& error);
struct FrequencyProfile {
    ProfileCompatibility compatibility;
    ProfileTraining training;
    std::vector<float> gains;
    std::vector<double> mean_spectrum;
    std::vector<double> peak_spectrum;
    std::vector<double> frequency_presence;
    std::vector<CompositionStatistics> compositions;
    std::optional<FrequencyCurve> curve;
};
// Cold operations only; processing continues to use the prepared ArrayMultiply.
bool build_frequency_curve(const ProfileCompatibility&,std::span<const CompositionStatistics>,
    const FrequencyCurveOptions&,FrequencyProfile&,std::string& error);
bool valid_frequency_curve(const FrequencyProfile&);
bool resample_frequency_profile(const FrequencyProfile&,const ProfileCompatibility&,
    FrequencyProfile&,std::string& error);
enum class ProfileMatchScope { Exact, SignalOnly };
enum class ProfileMismatchReason {
    InvalidSettings, InvalidCadence, SampleRate, FftSize, Window,
    CoherentGain, PowerGain, Projection, DcLayout, NyquistLayout,
    ChannelPolicy, ChannelIndex, ResamplerMode, ResamplerQuality,
    ResamplerDesignVersion, Reference, Floor, FrequencyGridLength,
    FrequencyPresence, InvalidCoefficient
};
// Numeric coefficient validation; an optional offline function is checked separately
// by valid_frequency_curve before persistence or resampling.
// Callers translate reasons instead of reimplementing matching.
std::vector<ProfileMismatchReason> profile_mismatches(const FrequencyProfile&,
    const ProfileCompatibility&,ProfileMatchScope scope=ProfileMatchScope::Exact);
WindowScaling profile_window_scaling(const ProfileCompatibility&) noexcept;
bool valid_profile_settings(const ProfileCompatibility&, const ProfileTraining&, std::string& error);
bool validate_profile(const FrequencyProfile&, const ProfileCompatibility& expected, std::string& error);
// Independent per-bin normalization of observed spectral maxima to 1.0.
// Coefficients are boost-only (>=1) and bounded by max_gain. Confidence in
// measured energy fades continuously to unity below the regularization floor.
// Never change output on an invalid input.
// Equal composition weighting; a composition with no active windows contributes nothing.
bool build_frequency_profile(const ProfileCompatibility&, const ProfileTraining&,
    std::span<const CompositionStatistics>, FrequencyProfile& output, std::string& error);
// Exact checks all metadata; SignalOnly checks the live signal/frontend,
// while reference/floor are validated as profile-owned training settings.

std::string_view window_function_name(WindowFunction) noexcept;
bool parse_window_function(std::string_view, WindowFunction&) noexcept;
std::string_view spectrum_projection_name(SpectrumProjection) noexcept;
bool parse_spectrum_projection(std::string_view, SpectrumProjection&) noexcept;
std::string_view resampler_mode_name(ResamplerMode) noexcept;
bool parse_resampler_mode(std::string_view, ResamplerMode&) noexcept;
std::span<const ResamplerMode> resampler_modes() noexcept;
std::span<const SpectrumProjection> amplitude_spectrum_projections() noexcept;
double note_frequency_hz(double midi, double a4_hz) noexcept;
std::optional<double> normalized_weight_fraction(std::span<const double>, std::size_t index) noexcept;
bool valid_profile_gain(float) noexcept;
bool valid_rms_bands(const CompositionStatistics&);
bool classify_quiet_frames(CompositionStatistics&, int upper_db);
double measurement_rate(const CompositionStatistics&, double fallback) noexcept;
bool valid_measurement_grid(const CompositionStatistics&, double fallback) noexcept;
bool measured_frequency(const CompositionStatistics&, double fallback, double hz) noexcept;
double sample_measured_spectrum(std::span<const double>, double rate, double hz) noexcept;

struct ResamplerConfig {
    ResamplerMode mode = ResamplerMode::ExistingFir;
    std::uint32_t input_rate = 0, output_rate = 0;
    std::size_t channels = 1;
    unsigned quality = 5;
};
struct ResamplerResources {
    std::size_t owned_bytes = 0, coefficient_bytes = 0, state_bytes = 0;
    std::uint32_t fixed_delay_input_samples = 0;
    bool frequency_dependent_delay = false, experimental = false, alias_warning = false;
};
class PreparedResampler {
public:
    PreparedResampler();
    ~PreparedResampler();
    bool prepare(const ResamplerConfig&);
    bool process(std::span<const float>, std::size_t input_frames, std::size_t input_extent,
                 std::span<float>, std::size_t capacity, std::size_t& written) noexcept;
    static std::size_t maximum_output(std::size_t frames, std::uint32_t input_rate, std::uint32_t output_rate) noexcept;
    std::uint32_t output_rate() const noexcept;
    ResamplerResources resources() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class PreparedSpectrum {
public:
    PreparedSpectrum();
    ~PreparedSpectrum();
    bool prepare(const ProfileCompatibility&);
    bool process(std::span<const float>, std::span<float>) noexcept;
    void accumulate_rms_band(double rms, std::span<const float> spectrum);
    std::vector<CompositionStatistics::RmsBand> take_rms_bands();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct SampleCadence {
    std::size_t base = 0;
    std::uint64_t fraction = 0, denominator = 1, remainder = 0;
    bool prepare(std::uint32_t rate, std::uint64_t numerator, std::uint64_t divisor) noexcept;
    std::size_t next() noexcept;
};

class PreparedCurve {
public:
    explicit PreparedCurve(const FrequencyProfile&);
    ~PreparedCurve();
    double gain(double hz) const noexcept;
    double amplitude(double hz) const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

enum class GaussianCovariance { Diagonal, Spherical, Tied, Full };
struct GaussianMixtureData {
    std::size_t features = 0, components = 0;
    GaussianCovariance covariance = GaussianCovariance::Full;
    std::vector<float> weights, means, covariances;
};
bool admissible_gaussian_mixture(const GaussianMixtureData&);
}
