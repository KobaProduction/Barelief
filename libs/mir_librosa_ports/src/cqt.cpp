// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "cqt_internal.h"
#include <dsp_kernels/prepared_resampler.h>
#include <type_traits>
namespace mir_librosa_ports {
namespace detail {
namespace {
template <class T>
dsp_kernels::ResamplingWindowConfig resampling_geometry(std::span<const T> y, std::size_t factor,
                                                        std::string_view quality) {
    using namespace dsp_kernels;
    ResamplingWindowConfig request;
    request.mode = ResamplingWindowMode::Soxr;
    request.input_samples = y.size();
    request.reduction_factor = factor;
    if (!parse_soxr_quality(quality, request.soxr_quality))
        throw ParameterError("Unknown source SoXR quality");
    if (!soxr_window_output_size(y.size(), factor, request.output_samples))
        throw ParameterError("Invalid source CQT resampling geometry");
    if constexpr (std::is_same_v<T, double>)
        request.window_sample_type = ResamplingWindowSampleType::Float64;
    return request;
}
template <class T>
std::vector<T> process_resampling_window(std::span<const T> y, const dsp_kernels::ResamplingWindowConfig &request,
                                         const dsp_kernels::ResamplerBackendFactory &factory) {
    dsp_kernels::PreparedResampler resampler;
    if (!resampler.prepare_window(request, &factory))
        throw ParameterError("CQT resampling window could not be prepared");
    std::vector<T> result(request.output_samples);
    std::size_t written = 0;
    if (!resampler.process_window(y, y.size(), std::span<T>(result), result.size(), written) ||
        written != result.size())
        throw ParameterError("CQT resampling window did not produce the required output length");
    return result;
}
} // namespace

template <class T>
std::vector<T> resample_cqt(std::span<const T> y, std::size_t factor, const CqtConfig &config, bool scale) {
    if (factor == 1)
        return {y.begin(), y.end()};
    if (!config.resampler)
        throw ParameterError("CQT requires a resampler backend factory from the composition root");
    const auto request = resampling_geometry(y, factor, config.res_type);
    if (y.empty())
        return {};
    auto result = process_resampling_window(y, request, *config.resampler);
    if (scale) {
        const double divisor = std::sqrt(1. / static_cast<double>(factor));
        for (auto &value : result)
            value = static_cast<T>(value / divisor);
    }
    return result;
}
template std::vector<float> resample_cqt(std::span<const float>, std::size_t, const CqtConfig &, bool);
template std::vector<double> resample_cqt(std::span<const double>, std::size_t, const CqtConfig &, bool);
} // namespace detail
namespace {
std::size_t early_factor(const detail::WaveletGeometry &geometry, const CqtConfig &c) {
    const auto octaves = (geometry.frequencies.size() + c.bins_per_octave - 1) / c.bins_per_octave;
    return std::size_t(1) << detail::early_downsample_count(c.sr / 2, geometry.cutoff, c.hop_length, octaves);
}
template <class T> CqtConfig tuned(std::span<const T> y, CqtConfig c) {
    if (!c.tuning) {
        StftConfig frontend;
        frontend.fourier = c.fourier;
        c.tuning = estimate_tuning(detail::magnitude(stft(y, frontend)), c.sr, 2048, .01, c.bins_per_octave);
    }
    c.fmin *= std::pow(2., *c.tuning / static_cast<double>(c.bins_per_octave));
    return c;
}
template <class T> Matrix<std::complex<T>> scaled_basis(const detail::WaveletBasis &basis, double ratio) {
    auto out = detail::zeros<std::complex<T>>(basis.rows.size(), 1 + basis.n_fft / 2);
    for (std::size_t k = 0; k < out.size(); ++k)
        for (std::size_t n = 0; n < out[k].size(); ++n)
            out[k][n] =
                static_cast<std::complex<T>>(static_cast<std::complex<double>>(basis.rows[k][n]) * std::sqrt(ratio));
    return out;
}
template <class T>
Matrix<std::complex<T>> trim_stack(const std::vector<Matrix<std::complex<T>>> &octaves, std::size_t bins) {
    auto frames = detail::columns(octaves.front());
    for (const auto &o : octaves)
        frames = std::min(frames, detail::columns(o));
    auto out = detail::zeros<std::complex<T>>(bins, frames);
    auto end = bins;
    for (const auto &octave : octaves) {
        const auto count = std::min(end, octave.size()), source = octave.size() - count;
        for (std::size_t k = 0; k < count; ++k)
            std::copy_n(octave[source + k].begin(), frames, out[end - count + k].begin());
        end -= count;
    }
    return out;
}
struct OctaveSlice {
    std::size_t begin, end;
};
OctaveSlice octave_slice(std::size_t total, std::size_t filters, std::size_t octave) {
    return {total > filters * (octave + 1) ? total - filters * (octave + 1) : 0, total - filters * octave};
}
bool downsample_after(std::size_t octave, std::size_t octaves, std::size_t hop, double next_frequency, double sr) {
    return octave + 1 < octaves && hop % 2 == 0 && next_frequency <= sr / 5;
}
void trace_basis(detail::CqtTrace *trace, const detail::WaveletBasis &basis, double sr, std::size_t hop) {
    if (!trace)
        return;
    trace->sample_rates.push_back(sr);
    trace->hops.push_back(static_cast<std::int64_t>(hop));
    trace->selected_bins.push_back(static_cast<std::int64_t>(basis.rows.size()));
    trace->fft_lengths.push_back(static_cast<std::int64_t>(basis.n_fft));
    auto mask = detail::zeros<std::uint8_t>(basis.rows.size(), detail::columns(basis.rows));
    for (std::size_t k = 0; k < mask.size(); ++k)
        for (std::size_t n = 0; n < mask[k].size(); ++n)
            mask[k][n] = basis.rows[k][n] != std::complex<float>{};
    trace->support.push_back(std::move(mask));
}
template <class T>
void trace_stage(detail::CqtTrace *trace, const detail::WaveletBasis &basis, const std::vector<T> &audio, double sr,
                 std::size_t hop) {
    trace_basis(trace, basis, sr, hop);
    if (trace && trace->numeric) {
        trace->audio.emplace_back(Matrix<T>{audio});
        trace->basis.emplace_back(basis.rows);
    }
}
void trace_geometry(detail::CqtTrace *trace, std::size_t bins, std::size_t factor) {
    if (!trace)
        return;
    trace->n_bins = bins;
    trace->early_factor = static_cast<std::int64_t>(factor);
}
template <class T>
std::vector<Matrix<std::complex<T>>> octave_responses(std::vector<T> y, const detail::WaveletGeometry &geometry,
                                                      const CqtConfig &config, double sr, std::size_t hop,
                                                      detail::CqtTrace *trace) {
    const auto bins = geometry.frequencies.size(),
               octaves = (bins + config.bins_per_octave - 1) / config.bins_per_octave,
               filters = std::min(config.bins_per_octave, bins);
    std::vector<Matrix<std::complex<T>>> out;
    const auto initial_sr = sr;
    for (std::size_t o = 0; o < octaves; ++o) {
        const auto slice = octave_slice(bins, filters, o);
        const auto freq = std::span<const double>(geometry.frequencies).subspan(slice.begin, slice.end - slice.begin),
                   alpha = std::span<const double>(geometry.alpha).subspan(slice.begin, slice.end - slice.begin);
        const auto basis = detail::wavelet_basis(freq, alpha, sr, config);
        trace_stage(trace, basis, y, sr, hop);
        out.push_back(detail::cqt_response(std::span<const T>(y), basis.n_fft, hop,
                                           scaled_basis<T>(basis, initial_sr / sr), config));
        if (downsample_after(o, octaves, hop, slice.begin ? geometry.frequencies[slice.begin - 1] : 0, sr)) {
            hop /= 2;
            sr /= 2;
            y = detail::resample_cqt(std::span<const T>(y), 2, config, true);
        }
    }
    return out;
}
template <class T> void compensate_downsampling(std::vector<T> &y, std::size_t factor, bool scale) {
    if (!scale)
        for (auto &value : y)
            value = static_cast<T>(value * std::sqrt(static_cast<double>(factor)));
}
template <class T> void scale_response(Matrix<std::complex<T>> &response, const std::vector<double> &lengths) {
    for (std::size_t k = 0; k < response.size(); ++k)
        for (auto &value : response[k])
            value = static_cast<std::complex<T>>(static_cast<std::complex<double>>(value) / std::sqrt(lengths[k]));
}
} // namespace
bool cqt_requires_resampling(const CqtConfig &config) {
    if (!config.tuning)
        throw detail::ParameterError("Source tuning cannot reduce an empty leading axis");
    auto c = config;
    c.fmin *= std::pow(2., *c.tuning / static_cast<double>(c.bins_per_octave));
    const auto geometry = detail::wavelet_geometry(c);
    const auto bins = geometry.frequencies.size(), octaves = (bins + c.bins_per_octave - 1) / c.bins_per_octave,
               filters = std::min(c.bins_per_octave, bins);
    if (detail::early_downsample_count(c.sr / 2, geometry.cutoff, c.hop_length, octaves))
        return true;
    for (std::size_t o = 0; o + 1 < octaves; ++o) {
        const auto slice = octave_slice(bins, filters, o);
        if (downsample_after(o, octaves, c.hop_length, geometry.frequencies[slice.begin - 1], c.sr))
            return true;
    }
    return false;
}
namespace detail {
template <class T>
Matrix<std::complex<T>> cqt_observed(std::span<const T> input, const CqtConfig &config, CqtTrace *trace) {
    const auto c = tuned(input, config);
    const auto geometry = detail::wavelet_geometry(c);
    const auto bins = geometry.frequencies.size();
    const auto factor = early_factor(geometry, c);
    trace_geometry(trace, bins, factor);
    if (factor > 1 && input.size() < factor)
        throw detail::ParameterError("Input signal is too short for source CQT");
    auto y = resample_cqt(input, factor, c, true);
    const double sr = c.sr / static_cast<double>(factor);
    const auto hop = c.hop_length / factor;
    compensate_downsampling(y, factor, c.scale);
    auto out = trim_stack(octave_responses(std::move(y), geometry, c, sr, hop, trace), bins);
    if (c.scale)
        scale_response(out, detail::wavelet_lengths(geometry.frequencies, geometry.alpha, sr, c.filter_scale));
    return out;
}
template Matrix<std::complex<float>> cqt_observed(std::span<const float>, const CqtConfig &, CqtTrace *);
template Matrix<std::complex<double>> cqt_observed(std::span<const double>, const CqtConfig &, CqtTrace *);
} // namespace detail
template <class T> Matrix<std::complex<T>> cqt(std::span<const T> input, const CqtConfig &config) {
    return detail::cqt_observed(input, config, nullptr);
}
template Matrix<std::complex<float>> cqt(std::span<const float>, const CqtConfig &);
template Matrix<std::complex<double>> cqt(std::span<const double>, const CqtConfig &);
} // namespace mir_librosa_ports
