// SPDX-License-Identifier: LGPL-2.1-or-later
// Source: libsoxr cr.c ordered partial overlap-save convolution and EOF flush.
#include "internal.h"
#include <algorithm>
#include <complex>
#include <limits>
#include <type_traits>

namespace desktop_resampling::soxr_detail {
namespace {
using namespace dsp_kernels;
using Transform = FourierBackendTransform;

template <class T>
bool prepare_fft(PreparedFourierBackend &backend, FourierBackendRequest request, const FourierBackendFactory &factory) {
    if constexpr (std::is_same_v<T, double>)
        return backend.prepare64(request, factory);
    return backend.prepare(request, factory);
}
template <class T>
bool query_fft(FourierBackendRequest request, const FourierBackendFactory &factory,
               FourierBackendResources &resources) noexcept {
    if constexpr (std::is_same_v<T, double>)
        return PreparedFourierBackend::query64(request, factory, resources);
    return PreparedFourierBackend::query(request, factory, resources);
}
template <class T> void load_filter(std::span<T> input, std::span<const double> taps) noexcept {
    const auto size = input.size(), offset = size - taps.size() + 1;
    for (std::size_t k = 0; k < taps.size(); ++k)
        input[(k + offset) & (size - 1)] = static_cast<T>(taps[k] / static_cast<double>(size));
}

bool dft_geometry(std::size_t taps, std::size_t &size) noexcept {
    if (taps < 2)
        return false;
    size = dft_length(taps);
    return size >= taps && size - taps + 1 >= 2;
}
} // namespace

template <class T>
bool DftDecimator<T>::query(std::size_t taps, const dsp_kernels::FourierBackendFactory &factory,
                            DftStorage &storage) noexcept {
    std::size_t size = 0;
    FourierBackendResources forward, inverse;
    if (!dft_geometry(taps, size) || !query_fft<T>({size, Transform::RealForward}, factory, forward) ||
        !query_fft<T>({size / 2, Transform::RealInverse}, factory, inverse))
        return false;
    const auto staging = (7 * size / 2 + 4) * sizeof(T);
    if (forward.owned_bytes > SIZE_MAX - staging || inverse.owned_bytes > SIZE_MAX - staging - forward.owned_bytes)
        return false;
    const auto coefficients = (size + 2) * sizeof(T);
    storage = {forward.owned_bytes + inverse.owned_bytes + staging - coefficients, coefficients};
    return true;
}

template <class T> DftStorage DftDecimator<T>::resources() const noexcept {
    const auto state = (input_.capacity() + transformed_.capacity() + output_.capacity()) * sizeof(T) +
                       forward_.resources().owned_bytes + inverse_.resources().owned_bytes;
    return {state, filter_.capacity() * sizeof(T)};
}

template <class T>
bool DftDecimator<T>::prepare(std::span<const double> taps, const dsp_kernels::FourierBackendFactory &factory) {
    if (!dft_geometry(taps.size(), fft_size_) ||
        !prepare_fft<T>(forward_, {fft_size_, Transform::RealForward}, factory) ||
        !prepare_fft<T>(inverse_, {fft_size_ / 2, Transform::RealInverse}, factory))
        return false;
    advance_ = fft_size_ - taps.size() + 1;
    preload_ = taps.size() / 2;
    input_.resize(fft_size_);
    filter_.resize(fft_size_ + 2);
    transformed_.resize(fft_size_ + 2);
    output_.resize(fft_size_ / 2);
    load_filter<T>(input_, taps);
    return forward_.process(input_, filter_);
}

template <class T> void DftDecimator<T>::load(std::span<const T> input, std::size_t offset) noexcept {
    for (std::size_t k = 0; k < input_.size(); ++k)
        input_[k] =
            offset + k >= preload_ && offset + k - preload_ < input.size() ? input[offset + k - preload_] : T(0);
}

template <class T> void DftDecimator<T>::multiply() noexcept {
    for (std::size_t k = 0; k <= fft_size_ / 2; k += 2) {
        const std::complex<T> a(transformed_[k], transformed_[k + 1]), b(filter_[k], filter_[k + 1]);
        const auto product = a * b;
        transformed_[k] = product.real();
        transformed_[k + 1] = product.imag();
    }
    // The N/2 real inverse uses only the real parts at these two endpoints.
    transformed_[1] = transformed_[fft_size_ / 2 + 1] = T(0);
}

template <class T> bool DftDecimator<T>::block(std::span<const T> input, std::size_t offset) noexcept {
    load(input, offset);
    if (!forward_.process(input_, transformed_))
        return false;
    multiply();
    return inverse_.process(std::span<const T>(transformed_).first(fft_size_ / 2 + 2), output_);
}

template <class T> bool DftDecimator<T>::process(std::span<const T> input, std::span<T> output) noexcept {
    const T inverse_scale = static_cast<T>(fft_size_ / 2);
    for (std::size_t offset = 0; !output.empty(); offset += advance_) {
        if (!block(input, offset))
            return false;
        const auto count = std::min(advance_ / 2, output.size());
        // Restore source unnormalized inverse after the common backend's 1/N.
        for (std::size_t k = 0; k < count; ++k)
            output[k] = output_[k] * inverse_scale;
        output = output.subspan(count);
    }
    return true;
}

template class DftDecimator<float>;
template class DftDecimator<double>;
} // namespace desktop_resampling::soxr_detail
