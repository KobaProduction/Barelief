// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <dsp_kernels/correlation.h>
#include <dsp_kernels/sequence_statistics.h>
#include <dsp_kernels/temporal_window.h>
#include <dsp_kernels/vector_normalization.h>
#include <rhythm_reference_ports/causal_average.h>
#include <rhythm_reference_ports/period_path.h>
#include <rhythm_reference_ports/periodic_comb.h>
#include <rhythm_reference_ports/renewal_beat_decoder.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace article_benchmark {

// The benchmark admits a single ODF block and uses the public Degara
// primitives with no upsampling. Frame and lag bounds follow the source recipe.
template<std::size_t Samples, unsigned Rate>
class DegaraBlock {
    static constexpr auto Window = std::size_t(5.944308390022676f * Rate + .5f);
    static constexpr auto Hop = Window / 4;
    static constexpr auto CurvePadding = std::size_t(.1f * Rate);
    static constexpr auto LowestLag = std::min(Hop - 1, std::size_t(60.f * Rate / 208.f) - 1);
    static constexpr auto HighestLag = std::min(Hop - 1, (60 * std::size_t(Rate) + 39) / 40 - 1);
    static_assert(LowestLag < HighestLag && HighestLag < Hop);

    dsp_kernels::PreparedTemporalWindow frames_;
    rhythm_reference_ports::PreparedCausalAverage average_;
    rhythm_reference_ports::PreparedPeriodPath path_;
    rhythm_reference_ports::PreparedRenewalBeatDecoder renewal_;
    std::array<float, Samples> normalized_{}, thresholded_{};
    std::array<float, Window> window_{}, correlation_{};
    std::array<float, Hop> weights_{}, comb_{};
    std::vector<float> periods_, ends_;

    bool threshold(std::span<const float> input, std::span<float> output, std::size_t pad) noexcept {
        for (std::size_t i = 0; i < input.size() + 2 * pad; ++i) {
            const auto index = std::ptrdiff_t(i) - std::ptrdiff_t(pad);
            float mean = 0;
            if (!average_.process(dsp_kernels::boundary_sample(input, index, dsp_kernels::TemporalPadding::Edge), mean))
                return false;
            if (i >= 2 * pad) output[i - 2 * pad] = std::max(0.f, input[i - 2 * pad] - mean);
        }
        return true;
    }

    bool observe(std::size_t index, std::span<float> row) noexcept {
        if (!frames_.read(thresholded_, index, window_) ||
            !dsp_kernels::linear_autocorrelation(window_, correlation_, dsp_kernels::CorrelationNormalization::Unbiased) ||
            !rhythm_reference_ports::harmonic_comb_response(correlation_, weights_, 3, (Window - 3) / 4, 4, comb_) ||
            !threshold(comb_, row, 8)) return false;
        std::fill(row.begin(), row.begin() + LowestLag + 1, 0.f);
        std::fill(row.begin() + HighestLag + 1, row.end(), 0.f);
        return dsp_kernels::normalize_vector(row, dsp_kernels::VectorNormalization::Sum);
    }

    struct Observations {
        DegaraBlock& owner;
        static bool read(const void* context, std::size_t row, std::span<float> values) noexcept {
            return static_cast<const Observations*>(context)->owner.observe(row, values);
        }
    };

    bool prepare_estimation(std::size_t count) {
        rhythm_reference_ports::PeriodPathConfig path;
        path.frame_rate = Rate;
        path.frame_length = Window;
        path.hop = Hop;
        periods_.resize(count);
        ends_.resize(count);
        return path_.prepare(count, path) && renewal_.prepare(Samples, count,
            {.frame_rate = Rate, .maximum_period_s = float(Hop) / Rate});
    }

public:
    bool prepare() {
        const dsp_kernels::TemporalWindowConfig frame{.length = Window, .hop = Hop,
            .function = dsp_kernels::WindowFunction::Rectangular, .periodic = false,
            .center = false, .tail = dsp_kernels::TemporalTail::CoverEnd};
        return frames_.prepare(frame) && average_.prepare(2 * CurvePadding + 1) &&
            dsp_kernels::rayleigh_weights(weights_, .5f * Rate) &&
            dsp_kernels::normalize_vector(weights_, dsp_kernels::VectorNormalization::Sum) &&
            prepare_estimation(frames_.frames(Samples));
    }

    bool process(std::span<const float, Samples> onset, std::span<std::uint8_t, Samples> beats) noexcept {
        std::ranges::copy(onset, normalized_.begin());
        average_.reset();
        const Observations observations{*this};
        return dsp_kernels::normalize_vector(normalized_, dsp_kernels::VectorNormalization::Maximum, 2.f, 0.f) &&
            threshold(normalized_, thresholded_, CurvePadding) &&
            path_.process({&observations, Observations::read}, periods_.size(), periods_, ends_) &&
            renewal_.process(normalized_, periods_, ends_, beats);
    }

    std::size_t workspace_bytes() const noexcept {
        return frames_.workspace_bytes() + average_.workspace_bytes() + path_.workspace_bytes() +
            renewal_.workspace_bytes() + (periods_.capacity() + ends_.capacity()) * sizeof(float);
    }
};

} // namespace article_benchmark
