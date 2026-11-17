// SPDX-License-Identifier: ISC
// Test-only CQT/SoXR source components. These calls are not registered methods.
#include "source_probe.h"
#include "bridge.h"
#include "pitch_internal.h"
#include "cqt_internal.h"
#include <pffft_backend.h>
#include <algorithm>
#include <type_traits>
namespace mir_d_runtime_observer {
namespace {
namespace config = mir_librosa_native::detail;
namespace source = mir_librosa_ports;
source::CqtConfig cqt_config(const rt::Settings &settings, const source::FourierService &fourier,
                             const dsp_kernels::ResamplerBackendFactory *resampler) {
    source::CqtConfig c;
    c.fourier = fourier;
    c.resampler = resampler;
    c.sr = config::number(settings, "sr", 22050);
    c.fmin = config::optional_number(settings, "fmin", 32.70319566257483).value_or(32.70319566257483);
    c.n_bins = config::optional_size(settings, "n_bins", 84);
    c.hop_length = config::size(settings, "hop_length", 512);
    c.bins_per_octave = config::size(settings, "bins_per_octave", 12);
    c.tuning = config::optional_number(settings, "tuning", 0);
    c.filter_scale = config::number(settings, "filter_scale", 1);
    c.sparsity = config::number(settings, "sparsity", .01);
    c.norm = config::optional_number(settings, "norm", 1);
    c.window = config::window(settings, "window");
    c.scale = config::boolean(settings, "scale", true);
    c.pad_mode = config::text(settings, "pad_mode", "constant");
    c.res_type = config::text(settings, "res_type", "soxr_hq");
    return c;
}
class YinDecisionTensors {
    rt::BoolTensor trough_, threshold_, fallback_;
    rt::Int64Tensor global_, selected_;

  public:
    YinDecisionTensors(std::size_t bins, std::size_t frames)
        : trough_{{bins, frames}, std::vector<std::uint8_t>(bins * frames)}, threshold_(trough_),
          fallback_{{1, frames}, std::vector<std::uint8_t>(frames)},
          global_{{1, frames}, std::vector<std::int64_t>(frames)}, selected_(global_) {}
    void store(const source::detail::YinSelection &d, std::size_t frame) {
        const auto frames = trough_.shape[1];
        for (std::size_t k = 0; k < d.trough.size(); ++k) {
            trough_.data[k * frames + frame] = d.trough[k];
            threshold_.data[k * frames + frame] = d.threshold_trough[k];
        }
        global_.data[frame] = static_cast<std::int64_t>(d.global_minimum);
        selected_.data[frame] = static_cast<std::int64_t>(d.selected);
        fallback_.data[frame] = d.fallback;
    }
    std::vector<rt::Output> outputs() {
        return {{"is_trough", std::move(trough_), {}},
                {"is_threshold_trough", std::move(threshold_), {}},
                {"global_min", std::move(global_), {}},
                {"yin_period", std::move(selected_), {}},
                {"no_trough_below_threshold", std::move(fallback_), {}}};
    }
};
template <class T>
std::vector<rt::Output> yin_decisions(const Invocation &invocation, const source::FourierService &fourier,
                                      const rt::DenseTensor<T> &input) {
    const auto layout = config::slices(input.shape, 1);
    const auto c = config::yin_config(invocation.settings, fourier);
    const auto geometry = source::detail::yin_geometry(c);
    return config::map_slices(layout, [&](std::size_t index) {
        const auto difference =
            source::detail::cmnd(source::frame(config::audio_slice(input, layout, index), c), geometry, fourier);
        const auto frames = source::detail::columns(difference);
        YinDecisionTensors tensors(difference.size(), frames);
        for (std::size_t f = 0; f < frames; ++f) {
            source::detail::YinSelection decision;
            source::detail::select_yin_period(source::detail::column(difference, f), c.trough_threshold, &decision);
            tensors.store(decision, f);
        }
        return tensors.outputs();
    });
}
template <class T>
std::vector<rt::Output> pyin_decisions(const Invocation &invocation, const source::FourierService &fourier,
                                       const rt::DenseTensor<T> &input) {
    const auto layout = config::slices(input.shape, 1);
    const auto c = config::pyin_config(invocation.settings, fourier);
    return config::map_slices(layout, [&](std::size_t index) {
        std::vector<std::uint16_t> states;
        const auto result = source::detail::pyin_observed(config::audio_slice(input, layout, index), c, &states);
        const std::vector<std::int64_t> integers(states.begin(), states.end());
        return std::vector<rt::Output>{config::matrix_output("states", source::Matrix<std::int64_t>{integers}),
                                       config::vector_output("f0", result.f0),
                                       config::vector_output("voiced_probability", result.voiced_probability)};
    });
}
template <class T>
std::vector<rt::Output> cqt_trace(std::span<const T> y, const source::CqtConfig &config, bool numeric = false) {
    source::detail::CqtTrace trace;
    trace.numeric = numeric;
    const auto values = source::detail::cqt_observed(y, config, &trace);
    std::vector<rt::Output> out{{"n_bins", static_cast<std::int64_t>(trace.n_bins), {}},
                                {"early_factor", trace.early_factor, {}},
                                config::vector_output("selected_bins", trace.selected_bins),
                                config::vector_output("fft_lengths", trace.fft_lengths),
                                config::vector_output("sample_rates", trace.sample_rates),
                                config::vector_output("hop_lengths", trace.hops)};
    for (std::size_t k = 0; k < trace.support.size(); ++k) {
        const auto prefix = "octave_" + std::to_string(k);
        out.push_back(config::matrix_output(prefix + "_basis_support", trace.support[k]));
        if (numeric) {
            out.push_back(config::matrix_output(prefix + "_audio", trace.audio[k]));
            out.push_back(config::matrix_output(prefix + "_basis", trace.basis[k]));
        }
    }
    if (numeric)
        out.push_back(config::matrix_output("C", values));
    return out;
}
template <class T>
std::vector<rt::Output> cqt_probe(const Invocation &invocation, std::span<const T> y,
                                  const source::FourierService &fourier,
                                  const dsp_kernels::ResamplerBackendFactory *resampler) {
    if (invocation.kind == "mir.librosa.__cqt_source_probe")
        return {config::matrix_output("C", source::cqt(y, cqt_config(invocation.settings, fourier, resampler)))};
    const bool chroma = invocation.kind.find("chroma") != std::string::npos;
    const auto cfg = chroma ? source::detail::chroma_cqt_source_config(
                                  config::cq_chroma_config(invocation.settings, fourier, resampler))
                            : cqt_config(invocation.settings, fourier, resampler);
    return cqt_trace(y, cfg, invocation.kind.find("numeric") != std::string::npos);
}
template <class T>
bool prepare_pffft(dsp_kernels::PreparedFourierBackend &backend, dsp_kernels::FourierBackendRequest request) {
    const auto &factory = desktop_fourier::pffft_backend_factory();
    if constexpr (std::is_same_v<T, double>)
        return backend.prepare64(request, factory);
    return backend.prepare(request, factory);
}
template <class T>
std::vector<T> packed_forward(std::span<const T> input, dsp_kernels::PreparedFourierBackend &backend) {
    std::vector<T> buffer(input.size() + 2);
    if (!backend.process(input, std::span<T>(buffer)))
        throw source::detail::ParameterError("PFFFT rejected the forward input");
    buffer[1] = buffer[input.size()];
    buffer.resize(input.size());
    return buffer;
}
template <class T>
std::vector<T> packed_inverse(std::span<const T> input, dsp_kernels::PreparedFourierBackend &backend) {
    std::vector<T> spectrum(input.size() + 2), result(input.size());
    spectrum[0] = input[0];
    spectrum[input.size()] = input[1];
    std::copy(input.begin() + 2, input.end(), spectrum.begin() + 2);
    if (!backend.process(std::span<const T>(spectrum), std::span<T>(result)))
        throw source::detail::ParameterError("PFFFT rejected the inverse input");
    for (auto &value : result)
        value *= static_cast<T>(input.size());
    return result;
}
template <class T> std::vector<rt::Output> soxr_fft_probe(const Invocation &invocation, std::span<const T> input) {
    using Transform = dsp_kernels::FourierBackendTransform;
    const bool inverse = config::boolean(invocation.settings, "inverse", false);
    dsp_kernels::PreparedFourierBackend backend;
    if (!prepare_pffft<T>(backend, {input.size(), inverse ? Transform::RealInverse : Transform::RealForward}))
        throw source::detail::ParameterError("PFFFT rejected the transform geometry");
    const auto out = inverse ? packed_inverse(input, backend) : packed_forward(input, backend);
    return {config::vector_output("result", out)};
}
template <class T>
std::vector<rt::Output> resample_probe(const Invocation &invocation, std::span<const T> y,
                                       const dsp_kernels::ResamplerBackendFactory *resampler) {
    const auto factor = config::size(invocation.settings, "factor", 2);
    source::CqtConfig cfg;
    cfg.resampler = resampler;
    cfg.res_type = config::text(invocation.settings, "res_type", "soxr_hq");
    return {config::vector_output(
        "resampled",
        source::detail::resample_cqt(y, factor, cfg, config::boolean(invocation.settings, "scale", false)))};
}
template <class T>
std::vector<rt::Output> probe(const Invocation &invocation, const source::FourierService &fourier,
                              const dsp_kernels::ResamplerBackendFactory *resampler, const rt::DenseTensor<T> &input) {
    if (invocation.kind == "mir.librosa.__pyin_decisions_source_probe")
        return pyin_decisions(invocation, fourier, input);
    if (invocation.kind == "mir.librosa.__yin_decisions_source_probe")
        return yin_decisions(invocation, fourier, input);
    if (input.shape.size() != 1)
        throw std::logic_error("Source component probe expects a mono slice");
    const std::span<const T> y(input.data);
    if (invocation.kind == "mir.librosa.__soxr_fft_source_probe")
        return soxr_fft_probe(invocation, y);
    if (invocation.kind.starts_with("mir.librosa.__cqt"))
        return cqt_probe(invocation, y, fourier, resampler);
    if (invocation.kind == "mir.librosa.__resample_source_probe") {
        return resample_probe(invocation, y, resampler);
    }
    throw std::logic_error("Unknown source component probe");
}
} // namespace
std::vector<rt::Output> source_probe(const Invocation &invocation, const mir_librosa_ports::FourierService &fourier,
                                     const dsp_kernels::ResamplerBackendFactory *resampler) {
    if (invocation.kind == "mir.librosa.__window_source_probe") {
        auto window = config::window(invocation.settings, "window");
        window.fourier = fourier;
        return {
            config::vector_output("window", source::get_window(window, config::size(invocation.settings, "Nx", 16),
                                                               config::boolean(invocation.settings, "fftbins", true)))};
    }
    const auto &input = invocation.inputs.at(0).value;
    if (const auto *value = std::get_if<rt::Float32Tensor>(&input))
        return probe(invocation, fourier, resampler, *value);
    return probe(invocation, fourier, resampler, std::get<rt::Float64Tensor>(input));
}
} // namespace mir_d_runtime_observer
