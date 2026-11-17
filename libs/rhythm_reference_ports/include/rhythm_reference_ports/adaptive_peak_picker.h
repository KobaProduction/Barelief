// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <span>
#include <vector>
namespace rhythm_reference_ports {
enum class ThresholdStatistic {Median,Mean};
using AdaptiveThresholdFunction=float (*)(std::span<float>) noexcept;
using AdaptivePeakFunction=bool (*)(std::span<const float>,std::size_t) noexcept;
// Source smoothing coefficients are explicit graph/filter inputs.
inline constexpr std::array<float,3> adaptive_peak_numerator{.15998789f,.31997577f,.15998789f};
inline constexpr std::array<float,3> adaptive_peak_denominator{1,.23484048f,0};
struct AdaptivePeakConfig {
    std::size_t pre=1,post=5;
    float threshold=.1f;
    ThresholdStatistic statistic=ThresholdStatistic::Median;
    AdaptiveThresholdFunction threshold_function=nullptr;
    AdaptivePeakFunction peak_function=nullptr;
};
struct AdaptivePeakObservation {
    bool peak=false;
    float position=0,thresholded=0,mean=0,median=0;
};
class PreparedAdaptivePeakPicker {
public:
    bool state_compatible(const PreparedAdaptivePeakPicker&) const noexcept;
    bool copy_state_from(const PreparedAdaptivePeakPicker&) noexcept;
    bool prepare(AdaptivePeakConfig={});
    static bool storage_bytes(AdaptivePeakConfig,std::size_t&) noexcept;
    std::size_t workspace_bytes() const noexcept {
        return scratch_.capacity()*sizeof(float);
    }
    void reset() noexcept;
    bool set_threshold(float) noexcept;
    float threshold() const noexcept {return config_.threshold;}
    void set_threshold_function(AdaptiveThresholdFunction function) noexcept {config_.threshold_function=function;}
    AdaptiveThresholdFunction threshold_function() const noexcept {return config_.threshold_function;}
    void set_peak_function(AdaptivePeakFunction function) noexcept {config_.peak_function=function;}
    AdaptivePeakFunction peak_function() const noexcept {return config_.peak_function;}
    bool process(std::span<const float> smoothed_history,AdaptivePeakObservation&) noexcept;
private:
    friend class PreparedAubioPeakPicker;
    bool set_threshold_source(float) noexcept;
    bool process_source(std::span<const float>,AdaptivePeakObservation&) noexcept;
    bool process_smoothed(std::span<const float>,AdaptivePeakObservation&,bool source) noexcept;
    float statistic(std::span<const float>,bool source) noexcept;
    void publish(float average,float median,float thresholded,AdaptivePeakObservation&,bool source) noexcept;
    AdaptivePeakConfig config_;
    std::array<float,3> peak_{};
    std::vector<float> scratch_;
};
}
