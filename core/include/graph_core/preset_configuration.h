#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace graph_core::preset_configuration {

struct FilterSupport {
    std::size_t first;
    std::size_t count;
};

struct LogFilterLayout {
    std::vector<float> centers_hz;
    std::vector<float> weights;
    std::vector<FilterSupport> supports;
};

struct IntervalGrid {
    std::size_t minimum_interval;
    std::size_t maximum_interval;
};

struct WindowCalibration {
    double sum;
    double square_sum;
};

WindowCalibration hann_calibration(std::size_t size) noexcept;
bool valid_window(std::string_view name) noexcept;
bool equivalent_windows(std::size_t size, std::string_view first, bool first_periodic,
                        std::string_view second, bool second_periodic) noexcept;
std::optional<std::vector<double>> broadband_centers(std::size_t bins, double bin_hz,
                                                     std::span<const double> edges, unsigned first_bin);
std::optional<LogFilterLayout> logarithmic_filter_layout(std::span<const float> frequencies,
                                                        float bands_per_octave, float minimum_hz, float maximum_hz);
std::optional<IntervalGrid> interval_grid(float rate, float minimum_bpm, float maximum_bpm, float history_seconds) noexcept;
std::optional<std::size_t> spectral_difference_lag(std::size_t size, std::string_view window_name,
                                                   bool periodic, float hop, float ratio);
std::optional<std::size_t> covered_window_rows(std::size_t samples,std::size_t size,std::size_t hop) noexcept;

enum class VectorScale {Maximum,Sum,StandardDeviation};
std::uint64_t vector_scale_parameter(VectorScale) noexcept;
std::uint64_t unbiased_correlation_parameter() noexcept;
std::uint64_t pairwise_accumulation_parameter() noexcept;

}
