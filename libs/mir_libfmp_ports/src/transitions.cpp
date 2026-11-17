// SPDX-License-Identifier: MIT
#include <mir_libfmp_ports/chords.h>
#include "matrix.h"
namespace mir_libfmp_ports {
Matrix uniform_transition_matrix(double p, std::size_t states) {
    auto out = detail::zeros(states, states);
    const double off = (1 - p) / static_cast<double>(states - 1);
    for (std::size_t i = 0; i < states; ++i) {
        std::fill(out[i].begin(), out[i].end(), off);
        out[i][i] = p;
    }
    return out;
}
namespace {
std::vector<double> circular_sums(const Matrix &x) {
    const auto n = x.size();
    std::vector<double> sums(n);
    for (std::size_t r = 0; r < n; ++r)
        for (std::size_t c = 0; c < n; ++c)
            sums[r] += x[(r + c) % n][c];
    return sums;
}
} // namespace
Matrix matrix_circular_mean(const Matrix &x) {
    const auto n = x.size();
    if (detail::columns(x) != n)
        throw std::invalid_argument("Circular mean source requires square matrix");
    const auto sums = circular_sums(x);
    auto out = detail::zeros(n, n);
    for (std::size_t r = 0; r < n; ++r)
        for (std::size_t c = 0; c < n; ++c)
            out[r][c] = sums[(r + n - c) % n] / static_cast<double>(n);
    return out;
}
namespace {
Matrix block(const Matrix &x, std::size_t row, std::size_t col) {
    auto out = detail::zeros(12, 12);
    for (std::size_t r = 0; r < 12; ++r)
        for (std::size_t c = 0; c < 12; ++c)
            out[r][c] = x[row + r][col + c];
    return out;
}
void put(Matrix &out, const Matrix &b, std::size_t row, std::size_t col) {
    for (std::size_t r = 0; r < 12; ++r)
        for (std::size_t c = 0; c < 12; ++c)
            out[row + r][col + c] = b[r][c];
}
} // namespace
Matrix matrix_chord24_trans_inv(const Matrix &x) {
    const auto cols = detail::columns(x);
    if (x.size() < 24 || cols < 24)
        throw std::invalid_argument("Chord24 source blocks require at least24 rows and columns");
    auto out = detail::zeros(x.size(), cols);
    for (std::size_t r = 0; r < 24; r += 12)
        for (std::size_t c = 0; c < 24; c += 12)
            put(out, matrix_circular_mean(block(x, r, c)), r, c);
    return out;
}
} // namespace mir_libfmp_ports
