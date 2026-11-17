// SPDX-License-Identifier: MIT
#pragma once
#include <mir_libfmp_ports/chords.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace mir_libfmp_ports::detail {
template <class T> inline std::size_t columns(const std::vector<std::vector<T>> &x) {
    if (x.empty())
        return 0;
    const auto n = x.front().size();
    for (const auto &row : x)
        if (row.size() != n)
            throw std::invalid_argument("Source requires a rectangular matrix");
    return n;
}
template <class T> inline Matrix promote(const std::vector<std::vector<T>> &x) {
    Matrix result;
    result.reserve(x.size());
    for (const auto &row : x)
        result.emplace_back(row.begin(), row.end());
    return result;
}
inline std::vector<double> promote(const std::vector<float> &x) {
    return {x.begin(), x.end()};
}
inline Matrix zeros(std::size_t rows, std::size_t cols) {
    return Matrix(rows, std::vector<double>(cols));
}
inline IndexMatrix izeros(std::size_t rows, std::size_t cols) {
    return IndexMatrix(rows, std::vector<std::int32_t>(cols));
}
inline std::size_t argmax(const std::vector<double> &x) {
    if (x.empty())
        throw std::invalid_argument("argmax of an empty source axis");
    if (std::isnan(x.front()))
        return 0;
    std::size_t best = 0;
    for (std::size_t i = 1; i < x.size(); ++i)
        if (std::isnan(x[i]) || x[i] > x[best]) {
            best = i;
            if (std::isnan(x[i]))
                break;
        }
    return best;
}
template <class T> inline std::vector<T> column(const std::vector<std::vector<T>> &x, std::size_t n) {
    std::vector<T> result;
    result.reserve(x.size());
    for (const auto &row : x)
        result.push_back(row.at(n));
    return result;
}
inline void set_column(Matrix &x, std::size_t n, const std::vector<double> &v) {
    for (std::size_t k = 0; k < x.size(); ++k)
        x[k][n] = v[k];
}
} // namespace mir_libfmp_ports::detail
