// SPDX-License-Identifier: ISC
// C++ source adaptation of librosa 51a1c911c2305eba3411f9f80137d5b09d8f139f.
#pragma once
#include <complex>
#include <functional>
#include <variant>
#include <type_traits>
#include <stdexcept>
#include <mir_reference_ports/native_fourier_service.h>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace dsp_kernels {
class ResamplerBackendFactory;
}
namespace mir_librosa_ports {
template <class T> using Matrix = std::vector<std::vector<T>>;
using FeatureMatrix =
    std::variant<Matrix<float>, Matrix<double>, Matrix<std::complex<float>>, Matrix<std::complex<double>>>;
enum class FeatureDtype { Float32, Float64, Complex64, Complex128 };
template <class T>
using TonalValue = std::conditional_t<std::is_same_v<T, std::complex<float>> || std::is_same_v<T, std::complex<double>>,
                                      std::complex<double>, double>;
using FourierService = std::shared_ptr<const mir_fourier::NativeFourierService>;
using WindowArgument = std::variant<std::monostate, double, std::int64_t, bool>;
class WindowError : public std::runtime_error {
    std::string source_class_;

  public:
    WindowError(std::string source_class, std::string message)
        : std::runtime_error(std::move(message)), source_class_(std::move(source_class)) {}
    const std::string &source_class() const noexcept {
        return source_class_;
    }
};
struct Window {
    std::string name = "hann";
    std::vector<double> parameters;
    std::vector<double> coefficients;
    std::vector<std::complex<double>> complex_values;
    bool complex_window = false;
    // Native tuple scalars preserve integer/bool/None admission (notably Taylor
    // nbar and exponential center). Legacy numeric parameters remain Float64.
    std::vector<WindowArgument> arguments;
    bool parameter_tuple = false, explicit_coefficients = false, coefficients_float32 = false,
         integer_coefficients = false;
    FourierService fourier;
    // Caller-owned native callable equivalent, invoked at each required length.
    std::function<std::vector<double>(std::size_t)> generator;
    std::function<std::vector<std::complex<double>>(std::size_t)> complex_generator;
};
struct Framing {
    FourierService fourier;
    std::size_t frame_length = 2048;
    std::optional<std::size_t> hop_length;
    bool center = true;
    std::string pad_mode = "constant";
};
struct StftConfig : Framing {
    std::optional<std::size_t> win_length;
    Window window;
};
struct YinConfig : Framing {
    double sr = 22050, fmin = 0, fmax = 0, trough_threshold = .1;
};
struct PyinConfig : YinConfig {
    std::size_t n_thresholds = 100;
    double beta_a = 2, beta_b = 18, boltzmann_parameter = 2, resolution = .1;
    double max_transition_rate = 35.92, switch_prob = .01, no_trough_prob = .01;
    std::optional<double> fill_na = std::numeric_limits<double>::quiet_NaN();
    std::optional<double> transition_min_prob = 1e-4;
};
struct PyinResult {
    std::vector<double> f0, voiced_probability;
    std::vector<std::uint8_t> voiced;
};
struct PiptrackConfig {
    double sr = 22050, fmin = 150, fmax = 4000, threshold = .1;
    std::optional<double> reference;
    std::string reference_reduction = "max";
    std::optional<std::size_t> n_fft = 2048;
};
struct HpssConfig {
    std::size_t harmonic_kernel = 31, percussive_kernel = 31;
    double power = 2, harmonic_margin = 1, percussive_margin = 1;
    bool mask = false;
};
template <class T> struct HpssResult {
    Matrix<T> harmonic, percussive;
    Matrix<std::uint8_t> harmonic_boolean_mask, percussive_boolean_mask;
};
template <class T> struct PiptrackResult {
    Matrix<T> pitches, magnitudes;
};
// These source kernels operate one leading-index slice. Desktop typed factories
// retain arbitrary leading axes and apply identical kernels independently to each.
std::vector<double> get_window(const Window &, std::size_t length, bool periodic = true);
std::vector<std::complex<double>> get_complex_window(const Window &, std::size_t, bool periodic = true);
std::size_t frame_columns(std::size_t, const Framing &);
std::size_t yin_frame_columns(std::size_t, const YinConfig &);

template <class T> Matrix<T> frame(std::span<const T>, const Framing &);
template <class T> Matrix<std::complex<T>> stft(std::span<const T>, const StftConfig & = {});
template <class T>
std::vector<T> istft(const Matrix<std::complex<T>> &, const StftConfig & = {}, std::optional<std::size_t> length = {});
template <class T> std::vector<double> yin(std::span<const T>, const YinConfig &);
template <class T> PyinResult pyin(std::span<const T>, const PyinConfig &);
template <class T> PiptrackResult<T> piptrack(const Matrix<T> &, const PiptrackConfig & = {});
template <class T> PiptrackResult<T> piptrack(std::span<const T>, const StftConfig &, const PiptrackConfig & = {});
template <class T> HpssResult<T> hpss(const Matrix<T> &, const HpssConfig & = {});
template <class T> HpssResult<std::complex<T>> hpss(const Matrix<std::complex<T>> &, const HpssConfig & = {});
template <class T>
Matrix<T> normalize(const Matrix<T> &, std::optional<double> norm = std::numeric_limits<double>::infinity(),
                    int axis = -2, std::optional<double> threshold = {}, std::optional<bool> fill = {});
struct ChromaStftConfig {
    double sr = 22050;
    std::optional<double> tuning;
    std::size_t n_chroma = 12;
    double center_octave = 5;
    std::optional<double> octave_width = 2, filter_norm = 2, norm = std::numeric_limits<double>::infinity();
    bool base_c = true;
    FeatureDtype filter_dtype = FeatureDtype::Float32;
};
struct CqtConfig {
    // Borrowed from composition for the config and every use derived from it.
    const dsp_kernels::ResamplerBackendFactory *resampler = nullptr;
    FourierService fourier;
    double sr = 22050, fmin = 32.70319566257483;
    std::size_t hop_length = 512, bins_per_octave = 12;
    std::optional<std::size_t> n_bins = 84;
    std::optional<double> tuning = 0;
    double filter_scale = 1, sparsity = .01;
    std::optional<double> norm = 1;
    Window window;
    bool scale = true;
    std::string pad_mode = "constant", res_type = "soxr_hq";
};
struct ChromaCqtConfig {
    // Borrowed from composition for the config and every use derived from it.
    const dsp_kernels::ResamplerBackendFactory *resampler = nullptr;
    FourierService fourier;
    double sr = 22050, fmin = 32.70319566257483;
    std::size_t hop_length = 512, n_chroma = 12, n_octaves = 7, bins_per_octave = 36;
    std::optional<double> tuning, norm = std::numeric_limits<double>::infinity(), threshold = 0;
    std::string cqt_mode = "full";
    std::vector<double> window;
    std::optional<FeatureMatrix> mapping_window;
};
struct CensConfig : ChromaCqtConfig {
    std::optional<std::size_t> win_len_smooth = 41;
    Window smoothing_window;
    CensConfig() {
        norm = 2;
    }
};
template <class T>
double estimate_tuning(const Matrix<T> &, double sr = 22050, std::optional<std::size_t> n_fft = 2048,
                       double resolution = .01, std::size_t bins_per_octave = 12);
template <class T> PiptrackResult<T> piptrack(const Matrix<std::complex<T>> &, const PiptrackConfig & = {});
template <class T>
double estimate_tuning(const Matrix<std::complex<T>> &, double sr = 22050, std::optional<std::size_t> n_fft = 2048,
                       double resolution = .01, std::size_t bins_per_octave = 12);
template <class T>
double estimate_tuning(std::span<const Matrix<std::complex<T>>>, double sr = 22050,
                       std::optional<std::size_t> n_fft = 2048, double resolution = .01,
                       std::size_t bins_per_octave = 12);
double pitch_tuning(std::span<const double>, double resolution = .01, std::size_t bins_per_octave = 12);
FeatureMatrix chroma_filter(double sr, std::size_t n_fft, const ChromaStftConfig & = {});
FeatureDtype stft_feature_dtype(FeatureDtype, const ChromaStftConfig &);
FeatureMatrix cq_to_chroma(std::size_t n_input, const ChromaCqtConfig & = {});
FeatureDtype cq_feature_dtype(FeatureDtype, const ChromaCqtConfig &);
FeatureDtype cens_feature_dtype(FeatureDtype, const CensConfig &);
FeatureDtype tonal_feature_dtype(FeatureDtype);
template <class T> Matrix<T> spectrogram(std::span<const T>, const StftConfig &, double power = 1);

template <class T>
double estimate_tuning(std::span<const Matrix<T>>, double sr = 22050, std::optional<std::size_t> n_fft = 2048,
                       double resolution = .01, std::size_t bins_per_octave = 12);

template <class T> FeatureMatrix chroma_stft(const Matrix<T> &, std::size_t n_fft, const ChromaStftConfig & = {});
template <class T> FeatureMatrix chroma_stft(std::span<const T>, const StftConfig &, const ChromaStftConfig & = {});
// Source routing metadata for empty leading dimensions; no synthetic samples.
bool cqt_requires_resampling(const CqtConfig &);
bool hybrid_cqt_requires_resampling(const CqtConfig &);
bool chroma_cqt_requires_resampling(const ChromaCqtConfig &);
template <class T> Matrix<std::complex<T>> cqt(std::span<const T>, const CqtConfig & = {});
template <class T> Matrix<T> pseudo_cqt(std::span<const T>, const CqtConfig & = {});

template <class T> Matrix<T> hybrid_cqt(std::span<const T>, const CqtConfig & = {});

template <class T> FeatureMatrix chroma_cqt(const Matrix<T> &, const ChromaCqtConfig & = {});
template <class T> FeatureMatrix chroma_cqt(std::span<const T>, const ChromaCqtConfig & = {});
template <class T> FeatureMatrix chroma_cens(const Matrix<T> &, const CensConfig & = {});
template <class T> FeatureMatrix chroma_cens(std::span<const T>, const CensConfig & = {});
template <class T> Matrix<TonalValue<T>> tonnetz(const Matrix<T> &);
template <class T> FeatureMatrix tonnetz(std::span<const T>, const ChromaCqtConfig & = {});
} // namespace mir_librosa_ports
