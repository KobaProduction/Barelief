// SPDX-License-Identifier: ISC
#pragma once
#include "array.h"
namespace mir_librosa_ports::detail {
template <class T> struct FeatureScalar {
    using Real = T;
    static constexpr bool complex = false;
};
template <class T> struct FeatureScalar<std::complex<T>> {
    using Real = T;
    static constexpr bool complex = true;
};
template <class T> using FeatureReal = typename FeatureScalar<T>::Real;
template <class A, class B>
using FeatureProduct = std::conditional_t<FeatureScalar<A>::complex || FeatureScalar<B>::complex,
                                          std::complex<std::common_type_t<FeatureReal<A>, FeatureReal<B>>>,
                                          std::common_type_t<FeatureReal<A>, FeatureReal<B>>>;
Matrix<float> cq_to_chroma_base(std::size_t, const ChromaCqtConfig &);
template <class T> constexpr FeatureDtype feature_dtype() {
    if constexpr (FeatureScalar<T>::complex)
        return std::is_same_v<FeatureReal<T>, float> ? FeatureDtype::Complex64 : FeatureDtype::Complex128;
    else
        return std::is_same_v<T, float> ? FeatureDtype::Float32 : FeatureDtype::Float64;
}
template <class T> bool finite_feature(T value) {
    if constexpr (FeatureScalar<T>::complex)
        return std::isfinite(value.real()) && std::isfinite(value.imag());
    else
        return std::isfinite(value);
}
template <class T> T divide_feature(T value, double divisor) {
    if constexpr (FeatureScalar<T>::complex)
        return static_cast<T>(static_cast<std::complex<double>>(value) / divisor);
    else
        return static_cast<T>(value / divisor);
}
template <class T> bool below_scalar(T value, double threshold) {
    const auto scalar = static_cast<FeatureReal<T>>(threshold);
    if constexpr (FeatureScalar<T>::complex)
        return value.real() < scalar || (value.real() == scalar && value.imag() < 0);
    else
        return value < scalar;
}
template <class T> bool above_scalar(T value, double threshold) {
    const auto scalar = static_cast<FeatureReal<T>>(threshold);
    if constexpr (FeatureScalar<T>::complex)
        return value.real() > scalar || (value.real() == scalar && value.imag() > 0);
    else
        return value > scalar;
}
template <class W, class X> Matrix<FeatureProduct<W, X>> feature_product(const Matrix<W> &weights, const Matrix<X> &x) {
    using R = FeatureProduct<W, X>;
    const auto frames = columns(x);
    auto out = zeros<R>(weights.size(), frames);
    if (columns(weights) != x.size())
        throw WindowError("ValueError", "Source filter and feature dimensions differ");
    for (std::size_t c = 0; c < out.size(); ++c)
        for (std::size_t k = 0; k < x.size(); ++k)
            for (std::size_t n = 0; n < frames; ++n)
                out[c][n] += static_cast<R>(weights[c][k]) * static_cast<R>(x[k][n]);
    return out;
}
} // namespace mir_librosa_ports::detail
