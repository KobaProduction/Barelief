#pragma once
#include <domain/graph/processing_model.h>
#include <signal_contracts/window_policy.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace domain {
// Neutral settings/geometry; numerical plans and mathematical modes are mapped
// by the runtime adapter, never obtained from upstream metadata or topology.
struct TemporalOperationParameters {
    double input_rate=120,input_origin_s=0;
    std::size_t window_length=384,hop=1,fft_size=0;
    signal_contracts::WindowFunction function=signal_contracts::WindowFunction::Hann;
    bool periodic=true,center=true,odd_center_ceil=false,empty_centered_frame=true;
    std::size_t tail=0,padding=0,fft_length=1,transform=2,correlation_normalization=0,inverse_output=0;
    float spectrum_divisor=1,spectral_exponent=2,inverse_scale=1;
    std::size_t normalization=1,method=0,interpolation_kind=0,spline_order=1;
    float norm_exponent=2,fill_below=0,fill_above=0;
    bool extrapolate=false,bounds_error=false,keep_infinite_coordinates=false,source_linear=false;
    std::span<const float> coefficients;
};
std::span<const ParameterDescriptor> tempogram_sequence_parameters() noexcept;
bool tempogram_sequence_settings(const ResolvedProcessingNode&,TemporalOperationParameters&) noexcept;
signal_contracts::Status tempogram_sequence_contracts(const ConfiguredProcessingNode&,
    const signal_contracts::NumericContract&,std::vector<OwnedProcessingContract>&) noexcept;
std::size_t temporal_frame_count(const TemporalOperationParameters&,std::size_t) noexcept;
}
