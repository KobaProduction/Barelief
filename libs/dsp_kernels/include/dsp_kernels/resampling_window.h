#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <dsp_kernels/numerical_precision.h>
namespace dsp_kernels {
// EndpointLinear uses integer interval subdivision, including the final endpoint.
// Source geometry: MTG/essentia@b9fa6cb674ca43dfb94d28d293aeda441c6745db,
// src/algorithms/rhythm/tempotapdegara.cpp (compute, ODF expansion).
enum class ResamplingWindowMode { SincBestQuality,EndpointLinear,Soxr };
enum class SoxrQuality { QQ,LQ,MQ,HQ,VHQ };
enum class ResamplingWindowSampleType { Float32,Float64 };
bool parse_soxr_quality(std::string_view,SoxrQuality&) noexcept;
std::string_view soxr_quality_name(SoxrQuality) noexcept;
// Finite independent windows; these counts are not PCM sample rates.
// Counts are exact for sinc and maximum capacities for endpoint expansion.
// Each channel is independent and stored in its own planar span.
struct ResamplingWindowConfig {
    std::size_t input_samples=0,output_samples=0,channels=1;
    ResamplingWindowMode mode=ResamplingWindowMode::SincBestQuality;
    std::size_t expansion_factor=1;
    // Source sinc uses Float32 coefficients/samples with Double interpolation
    // and serial accumulation. EndpointLinear supports PortableFloat32 only.
    NumericalPrecision precision=NumericalPrecision::PortableFloat32;
    // SoXR decimation has an explicit power-of-two factor. Float64 is an
    // I/O contract; SoxrQuality determines the source's internal precision.
    std::size_t reduction_factor=1;
    SoxrQuality soxr_quality=SoxrQuality::HQ;
    ResamplingWindowSampleType window_sample_type=ResamplingWindowSampleType::Float32;
    bool operator==(const ResamplingWindowConfig&) const = default;
};
inline bool endpoint_expansion_size(std::size_t samples,std::size_t factor,std::size_t& output) noexcept {
    if(!factor || (samples && samples-1>(SIZE_MAX-1)/factor))return false;
    output=samples?(samples-1)*factor+1:0;return true;
}
inline bool soxr_window_output_size(std::size_t samples,std::size_t factor,std::size_t& output) noexcept {
    if(!std::has_single_bit(factor))return false;
    output=samples/factor+std::size_t(samples%factor!=0);
    return true;
}
inline bool valid_soxr_window(const ResamplingWindowConfig& c) noexcept {
    std::size_t count=0;
    return c.expansion_factor==1 && c.precision==NumericalPrecision::PortableFloat32 &&
        unsigned(c.soxr_quality)<=unsigned(SoxrQuality::VHQ) &&
        unsigned(c.window_sample_type)<=unsigned(ResamplingWindowSampleType::Float64) &&
        c.input_samples<=INT32_MAX && soxr_window_output_size(c.input_samples,c.reduction_factor,count) &&
        c.output_samples==count;
}
namespace detail {
inline bool valid_endpoint_window(const ResamplingWindowConfig& c) noexcept {
    std::size_t count=0;
    return c.precision==NumericalPrecision::PortableFloat32 && c.input_samples<=PTRDIFF_MAX && c.output_samples<=PTRDIFF_MAX &&
        endpoint_expansion_size(c.input_samples,c.expansion_factor,count) && count==c.output_samples;
}
inline bool valid_sinc_window(const ResamplingWindowConfig& c) noexcept {
    if(c.expansion_factor!=1 || c.input_samples>INT32_MAX || c.output_samples>INT32_MAX)return false;
    return std::uint64_t(c.input_samples)<=256*std::uint64_t(c.output_samples) &&
        std::uint64_t(c.output_samples)<=256*std::uint64_t(c.input_samples);
}
}
inline bool valid_resampling_window(const ResamplingWindowConfig& c) noexcept {
    if(!c.channels || c.channels>2 || !c.input_samples || !c.output_samples)return false;
    if(unsigned(c.precision)>unsigned(NumericalPrecision::DesktopReference))return false;
    if(c.mode==ResamplingWindowMode::Soxr)return valid_soxr_window(c);
    if(c.reduction_factor!=1 || c.soxr_quality!=SoxrQuality::HQ ||
        c.window_sample_type!=ResamplingWindowSampleType::Float32)return false;
    if(c.mode==ResamplingWindowMode::EndpointLinear)return detail::valid_endpoint_window(c);
    return c.mode==ResamplingWindowMode::SincBestQuality && detail::valid_sinc_window(c);
}
}
