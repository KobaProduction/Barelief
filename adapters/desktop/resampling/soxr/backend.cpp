// SPDX-License-Identifier: LGPL-2.1-or-later
// Prepared independent-window adapter of the pinned source power-of-two decimator.
#include "soxr_backend.h"
#include "internal.h"
#include <pffft_backend.h>
#include <algorithm>
#include <bit>
#include <functional>
#include <limits>
#include <type_traits>

namespace desktop_resampling {
namespace {
using namespace dsp_kernels;
using namespace soxr_detail;

bool admitted(const ResamplingWindowConfig &config) noexcept {
    return config.mode == ResamplingWindowMode::Soxr && valid_resampling_window(config);
}

struct Shape {
    std::size_t half_stages, source_count, work_count;
    std::span<const double> half_taps;
    LowpassDesign final_filter;
};

Shape geometry(const ResamplingWindowConfig &config, const Quality &profile) noexcept {
    const auto factor = config.reduction_factor;
    const auto rounded = config.input_samples / factor + (config.input_samples % factor >= factor / 2);
    if (factor == 1 || profile.quick)
        return {0, factor == 1 ? config.input_samples : rounded, 0, {}, {}};
    const std::size_t stage_count = std::countr_zero(factor);
    const auto attenuation = profile.attenuation + 20 * std::log10(static_cast<double>(stage_count));
    const auto half = half_coefficients(attenuation);
    const auto work = stage_count > 1 ? std::max(config.input_samples, 2 * half.size() + 1) : config.input_samples;
    return {stage_count - 1, rounded, work, half, lowpass_design(profile, stage_count)};
}

bool add_bytes(std::size_t &bytes, std::size_t count, std::size_t size) noexcept {
    if (count > (SIZE_MAX - bytes) / size)
        return false;
    bytes += count * size;
    return true;
}

template <class To, class From> bool convert_sample(From value, To &out) noexcept {
    if constexpr (std::is_same_v<From, double> && std::is_same_v<To, float>) {
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
            return false;
    }
    out = static_cast<To>(value);
    return std::isfinite(out);
}

template <class T, class V> bool convert(std::span<const T> input, std::span<V> output) noexcept {
    for (std::size_t k = 0; k < input.size(); ++k)
        if (!convert_sample(input[k], output[k]))
            return false;
    return true;
}
template <class T> bool finite(std::span<const T> values) noexcept {
    return std::all_of(values.begin(), values.end(), [](T value) { return std::isfinite(value); });
}
template <class T> bool disjoint(std::span<const T> input, std::span<T> output) noexcept {
    const std::less<const T *> less;
    return !less(input.data(), output.data() + output.size()) || !less(output.data(), input.data() + input.size());
}

template <class Out, class Core> class Backend final : public ResamplerBackend {
    ResamplingWindowConfig config_;
    Shape shape_;
    Quality profile_;
    std::vector<Core> first_, second_, converted_;
    std::vector<Out> staged_;
    DftDecimator<Core> dft_;

    std::span<const Core> half_stages(std::size_t input_count) noexcept {
        auto from = std::span<Core>(first_).first(input_count);
        auto to = std::span<Core>(second_);
        for (std::size_t stage = 0; stage < shape_.half_stages; ++stage) {
            const auto count = (from.size() + 2 * shape_.half_taps.size() + 1) / 2;
            halfband<Core>(from, shape_.half_taps, to.first(count));
            const auto previous = from;
            from = to.first(count);
            to = std::span<Core>(previous.data(), shape_.work_count);
        }
        return from;
    }

    bool quick(std::span<const Out> input, std::span<Out> output) const noexcept {
        for (std::size_t k = 0; k < shape_.source_count; ++k) {
            float value = 0;
            if (!convert_sample(input[k * config_.reduction_factor], value))
                return false;
            output[k] = value;
        }
        return true;
    }

    bool filtered(std::span<const Out> input, std::span<Out> output) noexcept {
        return convert<Out, Core>(input, first_) && dft_.process(half_stages(input.size()), converted_) &&
               convert<Core, Out>(converted_, output);
    }

    bool channel(std::span<const Out> input, std::span<Out> output) noexcept {
        if (!finite(input))
            return false;
        if (config_.reduction_factor == 1) {
            std::copy(input.begin(), input.end(), output.begin());
            return true;
        }
        if (!(profile_.quick ? quick(input, output) : filtered(input, output)))
            return false;
        std::fill(output.begin() + shape_.source_count, output.end(), Out(0));
        return true;
    }

    bool valid_buffers(std::span<const Out> input, std::size_t stride, std::span<Out> output,
                       std::size_t capacity) const noexcept {
        return stride >= config_.input_samples && stride <= input.size() / config_.channels &&
               capacity >= config_.output_samples && capacity <= output.size() / config_.channels &&
               disjoint(input, output);
    }

    bool finite_window(std::span<const Out> input, std::size_t stride, std::span<Out> output, std::size_t capacity,
                       std::size_t &written) noexcept {
        written = 0;
        if (!valid_buffers(input, stride, output, capacity))
            return false;
        const auto count = config_.output_samples;
        for (std::size_t c = 0; c < config_.channels; ++c)
            if (!channel(input.subspan(c * stride, config_.input_samples),
                         std::span<Out>(staged_).subspan(c * count, count)))
                return false;
        for (std::size_t c = 0; c < config_.channels; ++c)
            std::copy_n(staged_.data() + c * count, count, output.data() + c * capacity);
        written = count;
        return true;
    }

    static ResamplerResources ledger(std::size_t state, std::size_t coefficients) noexcept {
        ResamplerResources result;
        result.state_bytes = state;
        result.coefficient_bytes = coefficients;
        result.owned_bytes = sizeof(Backend) + state + coefficients;
        return result;
    }

  public:
    Backend(ResamplingWindowConfig config, Shape shape, Quality profile)
        : config_(config), shape_(shape), profile_(profile), first_(shape.work_count),
          second_(shape.half_stages ? shape.work_count : 0), converted_(shape.work_count ? shape.source_count : 0),
          staged_(config.output_samples * config.channels) {}

    bool prepare(const FourierBackendFactory &fft) {
        return !shape_.work_count || dft_.prepare(design_lowpass(shape_.final_filter), fft);
    }

    static bool storage(const ResamplingWindowConfig &config, const Shape &shape, const FourierBackendFactory &fft,
                        ResamplerResources &result) noexcept {
        std::size_t state = 0;
        DftStorage stages{};
        if (!add_bytes(state, config.output_samples, config.channels * sizeof(Out)))
            return false;
        if (shape.work_count && (!add_bytes(state, shape.work_count, (shape.half_stages ? 2 : 1) * sizeof(Core)) ||
                                 !add_bytes(state, shape.source_count, sizeof(Core)) ||
                                 !DftDecimator<Core>::query(shape.final_filter.taps, fft, stages)))
            return false;
        if (!add_bytes(state, stages.state_bytes, 1) || state > SIZE_MAX - sizeof(Backend) ||
            stages.coefficient_bytes > SIZE_MAX - sizeof(Backend) - state)
            return false;
        result = ledger(state, stages.coefficient_bytes);
        return true;
    }

    bool process(std::span<const float>, std::size_t, std::size_t, std::span<float>, std::size_t,
                 std::size_t &written) noexcept override {
        written = 0;
        return false;
    }
    bool process_window(std::span<const float> input, std::size_t stride, std::span<float> output, std::size_t capacity,
                        std::size_t &written) noexcept override {
        if constexpr (std::is_same_v<Out, float>)
            return finite_window(input, stride, output, capacity, written);
        written = 0;
        return false;
    }
    bool process_window(std::span<const double> input, std::size_t stride, std::span<double> output,
                        std::size_t capacity, std::size_t &written) noexcept override {
        if constexpr (std::is_same_v<Out, double>)
            return finite_window(input, stride, output, capacity, written);
        written = 0;
        return false;
    }
    void reset() noexcept override {}
    bool copy_state_from(const ResamplerBackend &source) noexcept override {
        // No history survives a complete window, only compatible plan identity.
        const auto *other = dynamic_cast<const Backend *>(&source);
        return other && other->config_ == config_;
    }
    ResamplerResources resources() const noexcept override {
        const auto stages = dft_.resources();
        const auto state = (first_.capacity() + second_.capacity() + converted_.capacity()) * sizeof(Core) +
                           staged_.capacity() * sizeof(Out) + stages.state_bytes;
        return ledger(state, stages.coefficient_bytes);
    }
};

const FourierBackendFactory &fourier() noexcept {
    return desktop_fourier::pffft_backend_factory();
}

template <class Out, class Core>
bool query_typed(const ResamplingWindowConfig &config, const Quality &profile, ResamplerResources &result) noexcept {
    return Backend<Out, Core>::storage(config, geometry(config, profile), fourier(), result);
}
template <class Out, class Core>
std::unique_ptr<ResamplerBackend> prepare_typed(const ResamplingWindowConfig &config, const Quality &profile) {
    const auto shape = geometry(config, profile);
    ResamplerResources resources;
    if (!Backend<Out, Core>::storage(config, shape, fourier(), resources))
        return {};
    auto backend = std::make_unique<Backend<Out, Core>>(config, shape, profile);
    if (!backend->prepare(fourier()))
        return {};
    return backend;
}

class Factory final : public ResamplerBackendFactory {
  public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    std::unique_ptr<ResamplerBackend> prepare(const ResamplerConfig &) const override {
        return {};
    }
    bool query_window(const ResamplingWindowConfig &config, ResamplerResources &result) const noexcept override {
        if (!admitted(config))
            return false;
        const auto profile = quality(config.soxr_quality);
        if (config.window_sample_type == ResamplingWindowSampleType::Float64)
            return profile.double_core ? query_typed<double, double>(config, profile, result)
                                       : query_typed<double, float>(config, profile, result);
        return profile.double_core ? query_typed<float, double>(config, profile, result)
                                   : query_typed<float, float>(config, profile, result);
    }
    std::unique_ptr<ResamplerBackend> prepare_window(const ResamplingWindowConfig &config) const override {
        if (!admitted(config))
            return {};
        const auto profile = quality(config.soxr_quality);
        if (config.window_sample_type == ResamplingWindowSampleType::Float64)
            return profile.double_core ? prepare_typed<double, double>(config, profile)
                                       : prepare_typed<double, float>(config, profile);
        return profile.double_core ? prepare_typed<float, double>(config, profile)
                                   : prepare_typed<float, float>(config, profile);
    }
};
} // namespace

const dsp_kernels::ResamplerBackendFactory &soxr_backend_factory() noexcept {
    static const Factory factory;
    return factory;
}
} // namespace desktop_resampling
