#pragma once
#include <cstddef>
#include <span>
namespace dsp_kernels {
enum class SameConvolutionCrop {Largest,Input};
// Zero outside the input extent. Terms are accumulated in increasing tap
// order with the specified accumulator type. Callers supply a signed position
// in the full linear convolution (sample index + explicit crop origin).
template<typename Sum,typename Sample,typename Coefficient>
Sum zero_padded_convolution_sample(std::span<const Sample> input,std::span<const Coefficient> kernel,
                                    std::ptrdiff_t position) noexcept {
    Sum value=0;
    if(position<0)return value;
    for(std::size_t k=0;k<kernel.size() && k<=std::size_t(position);++k){
        const auto source=std::size_t(position)-k;
        if(source<input.size())value+=static_cast<Sum>(input[source]*kernel[k]);
    }
    return value;
}
// Zero-padded linear convolution with NumPy's one-dimensional 'same' crop.
// Default Largest crop yields max(input.size(),kernel.size()) values; empty kernel
// is an explicit bypass. Empty input yields no values. Disjoint input/output,
// finite values and finite results; no normalization or allocation.
// Input crop keeps input.size() values centered in the full convolution,
// as in a matrix same convolution along its time axis, even for longer kernels.
std::size_t same_convolution_size(std::size_t input,std::size_t kernel,
    SameConvolutionCrop=SameConvolutionCrop::Largest) noexcept;
bool convolve_same(std::span<const float> input,std::span<const float> kernel,
    std::span<float> output,SameConvolutionCrop=SameConvolutionCrop::Largest) noexcept;
// Pure admission query for the source Double reduction on this platform.
bool reference_same_convolution_available(std::size_t input,std::size_t kernel) noexcept;
// Reference Double evaluation follows NumPy's input-forward dot reduction;
// the established Float32 reduction remains unchanged.
bool convolve_same(std::span<const double> input,std::span<const double> kernel,
    std::span<double> output,SameConvolutionCrop=SameConvolutionCrop::Largest) noexcept;
}
