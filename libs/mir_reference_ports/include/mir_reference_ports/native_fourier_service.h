// SPDX-License-Identifier: MIT
#pragma once
#include <complex>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>
namespace mir_fourier {
enum class Normalization {Backward,Forward,Ortho};
// Explicit synchronous COLD Fourier port. Native Float32/Float64 and IEEE
// values are preserved; no window, resampling, layout projection or timestamps.
// Arbitrary positive N within the caller's admitted maximum, including odd N.
// Each call may allocate. There is no prepared/hot/resource-query claim here.
class NativeFourierService {
public:
    virtual ~NativeFourierService()=default;
    virtual const char* id() const noexcept=0;
    virtual std::size_t maximum_samples() const noexcept=0;
    virtual std::vector<std::complex<float>> fft(std::span<const std::complex<float>>,bool inverse=false,Normalization=Normalization::Backward) const=0;
    virtual std::vector<std::complex<double>> fft(std::span<const std::complex<double>>,bool inverse=false,Normalization=Normalization::Backward) const=0;
    virtual std::vector<std::complex<float>> rfft(std::span<const float>,Normalization=Normalization::Backward) const=0;
    virtual std::vector<std::complex<double>> rfft(std::span<const double>,Normalization=Normalization::Backward) const=0;
    // N is explicit (odd inverse length cannot be inferred from half-spectrum).
    // Imaginary real-axis endpoints are ignored, matching PocketFFT c2r.
    virtual std::vector<float> irfft(std::span<const std::complex<float>>,std::size_t n,Normalization=Normalization::Backward) const=0;
    virtual std::vector<double> irfft(std::span<const std::complex<double>>,std::size_t n,Normalization=Normalization::Backward) const=0;
};
}
