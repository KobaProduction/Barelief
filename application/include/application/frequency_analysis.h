#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace application::frequency_analysis {
enum class WindowFunction {Hann,Hamming,Blackman,Rectangular,Bartlett,BlackmanHarris,FlatTop};
enum class ResamplerMode {Bypass,ExistingFir,CompactFir,SpeexDsp,IirExperimental,LinearDiagnostic,SpeexDspQ15};
enum class ZeroMagnitudePhase {Zero,Atan2};
enum class ComplexMagnitudeNorm {Hypot,SquaredNorm,ScaledRatioFma};
enum class SpectrumProjection {
    Real, Imaginary, Phase, Magnitude, PeakAmplitude, Power, Psd, RmsAmplitude, BinPower,
    WindowScaledMagnitude
};
struct SpectrumProjectionOptions {
    SpectrumProjection representation = SpectrumProjection::Power;
    bool compensate = true;
    ComplexMagnitudeNorm magnitude_norm=ComplexMagnitudeNorm::Hypot;
    ZeroMagnitudePhase zero_phase=ZeroMagnitudePhase::Zero;
    // Raw Magnitude may publish |X|^p, preserving the selected source norm.
    // Calibrated Magnitude requires exponent1; Power remains direct Re²+Im².
    float magnitude_exponent=1;
    bool real_endpoints=false;
    bool operator==(const SpectrumProjectionOptions&) const = default;
};
struct WindowScaling {
    std::size_t samples = 0;
    double sum = 0, sum_squares = 0;
    double coherent_gain() const noexcept { return samples ? sum / double(samples) : 0; }
};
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
    std::uint32_t resampler_design_version = 2;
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
enum class ProfileMatchScope { Exact, SignalOnly };
enum class ProfileMismatchReason {
    InvalidSettings, InvalidCadence, SampleRate, FftSize, Window,
    CoherentGain, PowerGain, Projection, DcLayout, NyquistLayout,
    ChannelPolicy, ChannelIndex, ResamplerMode, ResamplerQuality,
    ResamplerDesignVersion, Reference, Floor, FrequencyGridLength,
    FrequencyPresence, InvalidCoefficient
};
extern const std::size_t max_fft_samples;
inline constexpr unsigned rms_overflow_band=101;
std::string_view window_function_name(WindowFunction) noexcept;
std::string_view spectrum_projection_name(SpectrumProjection) noexcept;
std::string_view resampler_mode_name(ResamplerMode) noexcept;
bool parse_window_function(std::string_view,WindowFunction&) noexcept;
bool parse_spectrum_projection(std::string_view,SpectrumProjection&) noexcept;
bool parse_resampler_mode(std::string_view,ResamplerMode&) noexcept;
bool valid_profile_gain(float) noexcept;
bool valid_profile_settings(const ProfileCompatibility&,const ProfileTraining&,std::string&);
bool validate_profile(const FrequencyProfile&,const ProfileCompatibility&,std::string&);
bool valid_frequency_curve(const FrequencyProfile&);
bool valid_rms_bands(const CompositionStatistics&);
bool classify_quiet_frames(CompositionStatistics&,int);
double measurement_rate(const CompositionStatistics&,double) noexcept;
bool valid_measurement_grid(const CompositionStatistics&,double) noexcept;
bool measured_frequency(const CompositionStatistics&,double,double) noexcept;
double sample_measured_spectrum(std::span<const double>,double,double) noexcept;
std::vector<ProfileMismatchReason> profile_mismatches(const FrequencyProfile&,const ProfileCompatibility&,
    ProfileMatchScope=ProfileMatchScope::Exact);
WindowScaling profile_window_scaling(const ProfileCompatibility&) noexcept;
bool combine_frequency_measurements(const ProfileCompatibility&,std::span<const CompositionStatistics>,
    const FrequencyCurveOptions&,FrequencyMeasurements&,std::string&);
bool fit_frequency_measurements(const ProfileCompatibility&,const FrequencyMeasurements&,
    const FrequencyCurveOptions&,FrequencyProfile&,std::string&);
bool update_frequency_curve_gains(FrequencyProfile&,std::string&);
bool resample_frequency_profile(const FrequencyProfile&,const ProfileCompatibility&,FrequencyProfile&,std::string&);
bool build_frequency_curve(const ProfileCompatibility&,std::span<const CompositionStatistics>,
    const FrequencyCurveOptions&,FrequencyProfile&,std::string&);
bool build_frequency_profile(const ProfileCompatibility&,const ProfileTraining&,std::span<const CompositionStatistics>,
    FrequencyProfile&,std::string&);

class FrequencyCurveEvaluator {
public:
    FrequencyCurveEvaluator() noexcept=default;
    explicit FrequencyCurveEvaluator(const FrequencyProfile&);
    double gain(double hz) const noexcept;
    double amplitude(double hz) const noexcept;
private:
    struct Impl;
    std::shared_ptr<const Impl> curve_;
};
double frequency_curve_gain(const FrequencyProfile&,double);
double frequency_curve_amplitude(const FrequencyProfile&,double);
}
