// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "array.h"
#include "feature_internal.h"
namespace mir_librosa_ports {
namespace {
template <class T> double norm_length(const std::vector<T> &v, double norm) {
    double value = norm == -std::numeric_limits<double>::infinity() ? std::numeric_limits<double>::infinity() : 0;
    for (T x : v) {
        const double a = std::abs(x);

        if (norm == std::numeric_limits<double>::infinity())
            value = std::max(value, a);
        else if (norm == -std::numeric_limits<double>::infinity())
            value = std::min(value, a);
        else
            value += norm == 0 ? static_cast<double>(a > 0) : std::pow(a, norm);
    }
    return norm > 0 && std::isfinite(norm) ? std::pow(value, 1 / norm) : value;
}
template <class T> void finite_vector(const std::vector<T> &v) {
    for (T value : v)
        if (!detail::finite_feature(value))
            throw detail::ParameterError("Input must be finite");
}
void normalization_options(std::optional<double> norm, std::optional<double> threshold, std::optional<bool> fill,
                           int axis) {
    if (threshold && *threshold <= 0)
        throw detail::ParameterError("Threshold must be strictly positive");
    if (norm && !(*norm >= 0 || *norm == -std::numeric_limits<double>::infinity()))
        throw detail::ParameterError("Unsupported norm");
    if (norm == 0 && fill == true)
        throw detail::ParameterError("Cannot normalize norm0 with fillTrue");
    if (axis != -2 && axis != 0 && axis != -1 && axis != 1)
        throw detail::ParameterError("Invalid matrix axis");
}
template <class T>
void normalized_vector(std::vector<T> &v, std::optional<double> norm, double threshold, std::optional<bool> fill) {
    finite_vector(v);
    if (!norm)
        return;
    const auto n = *norm;
    double size = norm_length(v, n);
    const bool small = size < threshold;
    if (small && !fill)
        size = 1;
    if (small && fill == false)
        size = std::numeric_limits<double>::infinity();
    const double fill_value = n > 0 && std::isfinite(n) ? std::pow(static_cast<double>(v.size()), -1 / n) : 1;
    for (auto &x : v)
        x = small && fill == true ? static_cast<T>(fill_value) : detail::divide_feature(x, size);
}
template <class T>
void normalized_columns(Matrix<T> &out, const Matrix<T> &x, std::size_t cols, std::optional<double> norm, double tiny,
                        std::optional<bool> fill) {
    for (std::size_t n = 0; n < cols; ++n) {
        auto v = detail::column(x, n);
        normalized_vector(v, norm, tiny, fill);
        for (std::size_t k = 0; k < x.size(); ++k)
            out[k][n] = v[k];
    }
}
} // namespace
template <class T>
Matrix<T> normalize(const Matrix<T> &x, std::optional<double> norm, int axis, std::optional<double> threshold,
                    std::optional<bool> fill) {
    const auto cols = detail::columns(x);
    normalization_options(norm, threshold, fill, axis);
    const double tiny = threshold.value_or(std::numeric_limits<detail::FeatureReal<T>>::min());
    auto out = x;
    if (axis == -1 || axis == 1) {
        for (auto &row : out)
            normalized_vector(row, norm, tiny, fill);
        return out;
    }
    normalized_columns(out, x, cols, norm, tiny, fill);
    return out;
}
template Matrix<float> normalize(const Matrix<float> &, std::optional<double>, int, std::optional<double>,
                                 std::optional<bool>);
template Matrix<double> normalize(const Matrix<double> &, std::optional<double>, int, std::optional<double>,
                                  std::optional<bool>);
} // namespace mir_librosa_ports

namespace mir_librosa_ports {
template Matrix<std::complex<float>> normalize(const Matrix<std::complex<float>> &, std::optional<double>, int,
                                               std::optional<double>, std::optional<bool>);
template Matrix<std::complex<double>> normalize(const Matrix<std::complex<double>> &, std::optional<double>, int,
                                                std::optional<double>, std::optional<bool>);
} // namespace mir_librosa_ports
