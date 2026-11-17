// SPDX-License-Identifier: MIT
#include <mir_libfmp_ports/chords.h>
#include "matrix.h"
#include <numeric>
namespace mir_libfmp_ports {
namespace {
double sum_abs(const std::vector<double> &x) {
    double s = 0;
    for (double v : x)
        s += std::abs(v);
    return s;
}
double sum_square(const std::vector<double> &x) {
    double s = 0;
    for (double v : x)
        s += v * v;
    return s;
}
double max_abs(const std::vector<double> &x) {
    double s = 0;
    for (double v : x) {
        if (std::isnan(v))
            return v;
        s = std::max(s, std::abs(v));
    }
    return s;
}
std::vector<double> default_fallback(std::size_t k, std::string_view norm) {
    double value = 1;
    if (norm == "1")
        value = 1. / static_cast<double>(k);
    if (norm == "2")
        value = 1. / std::sqrt(static_cast<double>(k));
    if (norm == "z")
        value = 0;
    return std::vector<double>(k, value);
}
double center_z(std::vector<double> &v) {
    const double mean = std::accumulate(v.begin(), v.end(), 0.) / static_cast<double>(v.size());
    for (auto &value : v)
        value -= mean;
    return std::sqrt(sum_square(v) / static_cast<double>(v.size() - 1));
}
double length(std::vector<double> &v, std::string_view norm) {
    if (norm == "1")
        return sum_abs(v);
    if (norm == "2")
        return std::sqrt(sum_square(v));
    if (norm == "max")
        return max_abs(v);
    return center_z(v);
}
std::vector<double> normalized(std::vector<double> v, std::string_view norm, double threshold,
                               const std::vector<double> &fallback) {
    const double s = length(v, norm);
    if (!(s > threshold))
        return fallback;
    for (auto &value : v)
        value /= s;
    return v;
}
} // namespace
Matrix normalize_feature_sequence(const Matrix &x, std::string_view norm, double threshold,
                                  const std::optional<std::vector<double>> &fallback) {
    if (norm != "1" && norm != "2" && norm != "max" && norm != "z")
        throw std::invalid_argument("Unsupported source normalization");
    const auto cols = detail::columns(x);
    const auto v = fallback.value_or(default_fallback(x.size(), norm));
    if (v.size() != x.size())
        throw std::invalid_argument("Fallback shape differs from feature dimension");
    auto out = detail::zeros(x.size(), cols);
    for (std::size_t n = 0; n < cols; ++n)
        detail::set_column(out, n, normalized(detail::column(x, n), norm, threshold, v));
    return out;
}

namespace {
float length32(const std::vector<float> &values, std::string_view norm) {
    float total = 0;
    for (float value : values) {
        if (norm == "max") {
            if (std::isnan(value))
                return value;
            total = std::max(total, std::abs(value));
        } else
            total += norm == "1" ? std::abs(value) : value * value;
    }
    return norm == "2" ? std::sqrt(total) : total;
}
std::vector<double> normalized_z32(const std::vector<float> &input, double threshold,
                                   const std::vector<double> &fallback) {
    const float sum = std::accumulate(input.begin(), input.end(), 0.F);
    const double mean = static_cast<double>(sum) / static_cast<double>(input.size());
    std::vector<double> values;
    values.reserve(input.size());
    double square = 0;
    for (float value : input) {
        const auto centered = static_cast<double>(value) - mean;
        values.push_back(centered);
        square += centered * centered;
    }
    const double sigma = std::sqrt(square / static_cast<double>(input.size() - 1));
    if (!(sigma > threshold))
        return fallback;
    for (auto &value : values)
        value /= sigma;
    return values;
}
std::vector<double> normalized32(const std::vector<float> &values, std::string_view norm, double threshold,
                                 const std::vector<double> &fallback) {
    if (norm == "z")
        return normalized_z32(values, threshold, fallback);
    const float length = length32(values, norm);
    if (!(length > threshold))
        return fallback;
    std::vector<double> output;
    output.reserve(values.size());
    for (float value : values)
        output.push_back(static_cast<double>(value / length));
    return output;
}
} // namespace
Matrix normalize_feature_sequence(const Matrix32 &x, std::string_view norm, double threshold,
                                  const std::optional<std::vector<double>> &fallback) {
    if (norm != "1" && norm != "2" && norm != "max" && norm != "z")
        throw std::invalid_argument("Unsupported source normalization");
    const auto columns = detail::columns(x);
    const auto fill = fallback.value_or(default_fallback(x.size(), norm));
    if (fill.size() != x.size())
        throw std::invalid_argument("Fallback shape differs from feature dimension");
    auto output = detail::zeros(x.size(), columns);
    for (std::size_t n = 0; n < columns; ++n)
        detail::set_column(output, n, normalized32(detail::column(x, n), norm, threshold, fill));
    return output;
}

} // namespace mir_libfmp_ports
