// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <rhythm_reference_ports/adaptive_peak_picker.h>
#include <rhythm_reference_ports/scalar_history.h>
#include <dsp_kernels/recursive_filter.h>
#include <dsp_kernels/recursive_filter64.h>

namespace rhythm_reference_ports {
// Named Aubio peakpicker.c API. It owns raw novelty history and bidirectional
// smoothing, then passes the smoothed history to the shared threshold stage.
class PreparedAubioPeakPicker {
public:
    bool prepare(AdaptivePeakConfig={});
    bool prepare_source();
    static bool storage_bytes(AdaptivePeakConfig,std::size_t&) noexcept;
    static bool storage_bytes_source(std::size_t&) noexcept;
    std::size_t workspace_bytes() const noexcept;
    bool source_ready() const noexcept {return native_filter_.ready();}
    bool state_compatible(const PreparedAubioPeakPicker&) const noexcept;
    bool copy_state_from(const PreparedAubioPeakPicker&) noexcept;
    void reset() noexcept;
    bool set_threshold(float value) noexcept {return peak_.set_threshold(value);}
    bool set_threshold_source(float value) noexcept {return peak_.set_threshold_source(value);}
    float threshold() const noexcept {return peak_.threshold();}
    void set_threshold_function(AdaptiveThresholdFunction function) noexcept {peak_.set_threshold_function(function);}
    AdaptiveThresholdFunction threshold_function() const noexcept {return peak_.threshold_function();}
    void set_peak_function(AdaptivePeakFunction function) noexcept {peak_.set_peak_function(function);}
    AdaptivePeakFunction peak_function() const noexcept {return peak_.peak_function();}
    bool process(float novelty,AdaptivePeakObservation&) noexcept;
    bool process_source(float novelty,AdaptivePeakObservation&) noexcept;
private:
    bool configure(AdaptivePeakConfig);
    bool smooth(float novelty,bool source) noexcept;
    bool filter(bool source) noexcept;
    ScalarHistory history_;
    std::vector<float> smoothed_;
    dsp_kernels::PreparedRecursiveFilter filter_;
    dsp_kernels::PreparedRecursiveFilter64 native_filter_;
    PreparedAdaptivePeakPicker peak_;
};
}
