// SPDX-License-Identifier: ISC
#include "config.h"
namespace mir_librosa_native::detail {
namespace {
std::pair<double, double> pair(const rt::Settings &s, std::string_view name, double fallback) {
    if (const auto *values = rt::setting_if<rt::Float64Vector>(s, name)) {
        if (values->size() != 2)
            throw rt::SourceError("ValueError", "Source pair requires exactly two items");
        return {(*values)[0], (*values)[1]};
    }
    if (const auto *values = rt::setting_if<rt::Int64Vector>(s, name)) {
        if (values->size() != 2)
            throw rt::SourceError("ValueError", "Source pair requires exactly two items");
        return {static_cast<double>((*values)[0]), static_cast<double>((*values)[1])};
    }
    const auto value = number(s, name, fallback);
    return {value, value};
}
std::size_t kernel_size(double value) {
    if (!std::isfinite(value) || value < 0 || value != std::floor(value) || value >= static_cast<double>(SIZE_MAX))
        throw rt::SourceError("TypeError", "Invalid source median kernel length");
    return static_cast<std::size_t>(value);
}
} // namespace
source::HpssConfig hpss_config(const rt::Settings &s) {
    source::HpssConfig c;
    const auto kernels = pair(s, "kernel_size", 31), margins = pair(s, "margin", 1);
    c.harmonic_kernel = kernel_size(kernels.first);
    c.percussive_kernel = kernel_size(kernels.second);
    c.harmonic_margin = margins.first;
    c.percussive_margin = margins.second;
    c.power = number(s, "power", 2);
    c.mask = boolean(s, "mask", false);
    return c;
}
namespace {
source::FeatureDtype filter_dtype(const rt::Settings &s) {
    const auto dtype = text(s, "dtype", "float32");
    if (dtype == "float32")
        return source::FeatureDtype::Float32;
    else if (dtype == "float64")
        return source::FeatureDtype::Float64;
    else if (dtype == "complex64")
        return source::FeatureDtype::Complex64;
    else if (dtype == "complex128")
        return source::FeatureDtype::Complex128;
    else
        throw rt::SourceError("TypeError", "Unsupported source chroma filter dtype");
}
} // namespace
source::ChromaStftConfig stft_chroma_config(const rt::Settings &s) {
    source::ChromaStftConfig c;
    c.sr = number(s, "sr", 22050);
    c.tuning = optional_number(s, "tuning", {});
    c.n_chroma = size(s, "n_chroma", 12);
    c.norm = optional_number(s, "norm", std::numeric_limits<double>::infinity());
    c.center_octave = number(s, "ctroct", 5);
    c.octave_width = optional_number(s, "octwidth", 2);
    c.filter_norm = optional_number(s, "filter_norm", 2);
    c.base_c = boolean(s, "base_c", true);
    c.filter_dtype = filter_dtype(s);
    return c;
}
namespace {
source::ChromaCqtConfig cq_geometry(const rt::Settings &s, const source::FourierService &fourier,
                                    const dsp_kernels::ResamplerBackendFactory *resampler) {
    source::ChromaCqtConfig c;
    c.fourier = fourier;
    c.resampler = resampler;
    c.sr = number(s, "sr", 22050);
    c.fmin = optional_number(s, "fmin", 32.70319566257483).value_or(32.70319566257483);
    c.hop_length = size(s, "hop_length", 512);
    c.n_chroma = size(s, "n_chroma", 12);
    c.n_octaves = size(s, "n_octaves", 7);
    c.bins_per_octave = optional_size(s, "bins_per_octave", 36).value_or(c.n_chroma);
    return c;
}
} // namespace
source::ChromaCqtConfig cq_chroma_config(const rt::Settings &s, const source::FourierService &fourier,
                                         const dsp_kernels::ResamplerBackendFactory *resampler) {
    auto c = cq_geometry(s, fourier, resampler);
    c.tuning = optional_number(s, "tuning", {});
    c.norm = optional_number(s, "norm", std::numeric_limits<double>::infinity());
    c.threshold = optional_number(s, "threshold", 0);
    c.cqt_mode = text(s, "cqt_mode", "full");
    if (c.cqt_mode != "full" && c.cqt_mode != "hybrid" && text(s, "input_source", "y") == "y")
        throw rt::SourceError("KeyError", "Unknown source CQT mode");
    c.mapping_window = mapping_window(s);
    return c;
}
source::CensConfig cens_config(const rt::Settings &s, const source::FourierService &fourier,
                               const dsp_kernels::ResamplerBackendFactory *resampler) {
    source::CensConfig c;
    static_cast<source::ChromaCqtConfig &>(c) = cq_chroma_config(s, fourier, resampler);
    c.norm = optional_number(s, "norm", 2);
    c.win_len_smooth = optional_size(s, "win_len_smooth", 41);
    if (c.win_len_smooth && !*c.win_len_smooth)
        throw rt::SourceError("ParameterError", "win_len_smooth must be positive or None");
    c.smoothing_window = window(s, "smoothing_window");
    return c;
}
} // namespace mir_librosa_native::detail
