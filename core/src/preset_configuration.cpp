#include <graph_core/preset_configuration.h>

#include <dsp_kernels/interval_histogram.h>
#include <dsp_kernels/axis_math.h>
#include <dsp_kernels/correlation.h>
#include <dsp_kernels/log_frequency_filter_bank.h>
#include <dsp_kernels/musical_features.h>
#include <dsp_kernels/onset_strength.h>
#include <dsp_kernels/temporal_window.h>
#include <dsp_kernels/vector_normalization.h>
#include <dsp_kernels/window_math.h>

namespace graph_core::preset_configuration {

WindowCalibration hann_calibration(std::size_t size) noexcept {
    return {dsp_kernels::window_sum(size, dsp_kernels::WindowFunction::Hann),
            dsp_kernels::window_square_sum(size, dsp_kernels::WindowFunction::Hann)};
}

bool valid_window(std::string_view name) noexcept {
    dsp_kernels::WindowFunction function;
    return dsp_kernels::parse_window_function(name, function);
}

bool equivalent_windows(std::size_t size, std::string_view first, bool first_periodic,
                        std::string_view second, bool second_periodic) noexcept {
    dsp_kernels::WindowFunction a, b;
    if (!dsp_kernels::parse_window_function(first, a) || !dsp_kernels::parse_window_function(second, b))
        return false;
    if (a == b && first_periodic == second_periodic)
        return true;
    for (std::size_t i = 0; i < size; ++i)
        if (dsp_kernels::window_coefficient(i, size, a, first_periodic) !=
            dsp_kernels::window_coefficient(i, size, b, second_periodic))
            return false;
    return true;
}

std::optional<std::vector<double>> broadband_centers(std::size_t bins, double bin_hz,
                                                     std::span<const double> edges, unsigned first_bin) {
    dsp_kernels::BroadbandFeatures layout;
    if (!layout.prepare(bins, bin_hz, edges, dsp_kernels::BandStatistic::Maximum, first_bin))
        return std::nullopt;
    const auto centers = layout.centers_hz();
    return std::vector<double>(centers.begin(), centers.end());
}

std::optional<LogFilterLayout> logarithmic_filter_layout(std::span<const float> frequencies,
                                                        float bands_per_octave, float minimum_hz, float maximum_hz) {
    dsp_kernels::LogFrequencyFilterBank filter;
    if (!filter.prepare(frequencies, {bands_per_octave, minimum_hz, maximum_hz, 440, true, true}))
        return std::nullopt;
    const auto centers = filter.centers_hz();
    const auto weights = filter.weights();
    LogFilterLayout result{{centers.begin(), centers.end()}, {weights.begin(), weights.end()}, {}};
    result.supports.reserve(filter.bands());
    for (const auto support : filter.supports())
        result.supports.push_back({support.first, support.count});
    return result;
}

std::optional<IntervalGrid> interval_grid(float rate, float minimum_bpm, float maximum_bpm, float history_seconds) noexcept {
    dsp_kernels::IntervalHistogramConfig config;
    if (!dsp_kernels::interval_histogram_parameters(rate, minimum_bpm, maximum_bpm, history_seconds, config))
        return std::nullopt;
    return IntervalGrid{config.minimum_interval, config.maximum_interval};
}

std::optional<std::size_t> spectral_difference_lag(std::size_t size, std::string_view window_name,
                                                   bool periodic, float hop, float ratio) {
    dsp_kernels::WindowFunction function;
    if (!dsp_kernels::parse_window_function(window_name, function))
        return std::nullopt;
    std::vector<float> window(size);
    for (std::size_t i = 0; i < size; ++i)
        window[i] = dsp_kernels::window_coefficient(i, size, function, periodic);
    std::size_t lag = 0;
    if (!dsp_kernels::spectral_difference_lag(window, hop, ratio, lag))
        return std::nullopt;
    return lag;
}

std::optional<std::size_t> covered_window_rows(std::size_t samples,std::size_t size,std::size_t hop) noexcept {
    dsp_kernels::TemporalWindowConfig config;
    config.length=size;
    config.hop=hop;
    config.center=false;
    config.tail=dsp_kernels::TemporalTail::CoverEnd;
    std::size_t rows=0;
    if(!dsp_kernels::PreparedTemporalWindow::frame_count(config,samples,rows))return std::nullopt;
    return rows;
}

std::uint64_t vector_scale_parameter(VectorScale scale) noexcept {
    using KernelScale=dsp_kernels::VectorNormalization;
    switch(scale){
    case VectorScale::Maximum:return std::uint64_t(KernelScale::Maximum);
    case VectorScale::Sum:return std::uint64_t(KernelScale::Sum);
    case VectorScale::StandardDeviation:return std::uint64_t(KernelScale::StandardDeviation);
    }
    return std::uint64_t(KernelScale::None);
}
std::uint64_t unbiased_correlation_parameter() noexcept {
    return std::uint64_t(dsp_kernels::CorrelationNormalization::Unbiased);
}
std::uint64_t pairwise_accumulation_parameter() noexcept {
    return std::uint64_t(dsp_kernels::AxisSumAccumulation::Pairwise);
}

}
