// SPDX-License-Identifier: ISC
#pragma once
#include <dsp_kernels/order_statistics.h>
#include <mir_librosa_ports/native.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace mir_librosa_ports::detail {
using ParameterError = std::invalid_argument;
template <class T> Matrix<T> zeros(std::size_t rows, std::size_t cols) {
    return Matrix<T>(rows, std::vector<T>(cols));
}
template <class T> std::size_t columns(const Matrix<T> &x) {
    if (x.empty())
        return 0;
    const auto n = x.front().size();
    for (const auto &row : x)
        if (row.size() != n)
            throw ParameterError("Input must be a rectangular dense array");
    return n;
}
template <class T> std::vector<T> column(const Matrix<T> &x, std::size_t col) {
    std::vector<T> result;
    result.reserve(x.size());
    for (const auto &row : x)
        result.push_back(row.at(col));
    return result;
}
template <class T> Matrix<T> transpose(const Matrix<T> &x) {
    auto out = zeros<T>(columns(x), x.size());
    for (std::size_t r = 0; r < x.size(); ++r)
        for (std::size_t c = 0; c < out.size(); ++c)
            out[c][r] = x[r][c];
    return out;
}
template <class T> std::size_t argmin(std::span<const T> x) {
    if (x.empty())
        throw ParameterError("argmin of an empty axis");
    if (std::isnan(x.front()))
        return 0;
    std::size_t best = 0;
    for (std::size_t k = 1; k < x.size(); ++k) {
        if (std::isnan(x[k]))
            return k;
        if (x[k] < x[best])
            best = k;
    }
    return best;
}
template <class T> std::size_t argmax(std::span<const T> x) {
    if (x.empty())
        throw ParameterError("argmax of an empty axis");
    if (std::isnan(x.front()))
        return 0;
    std::size_t best = 0;
    for (std::size_t k = 1; k < x.size(); ++k) {
        if (std::isnan(x[k]))
            return k;
        if (x[k] > x[best])
            best = k;
    }
    return best;
}
template <class T> T shift(T previous, T current, T next) {
    const T a = next + previous - 2 * current, b = (next - previous) / 2;
    if (std::abs(b) >= std::abs(a))
        return 0;
    return -b / a;
}
template <class T> bool localmin(std::span<const T> x, std::size_t k) {
    if (x.size() < 2)
        return false;
    if (k == 0)
        return x[0] < x[1];
    if (k + 1 == x.size())
        return x[k] < x[k - 1];
    return x[k] < x[k - 1] && x[k] <= x[k + 1];
}
template <class T> T median(std::vector<T> x) {
    return dsp_kernels::median_in_place(std::span<T>(x), dsp_kernels::EvenMedian::Mean, true);
}
template <class T> Matrix<T> magnitude(const Matrix<std::complex<T>> &x) {
    auto result = zeros<T>(x.size(), columns(x));
    for (std::size_t k = 0; k < x.size(); ++k)
        for (std::size_t n = 0; n < x[k].size(); ++n)
            result[k][n] = std::abs(x[k][n]);
    return result;
}
} // namespace mir_librosa_ports::detail
