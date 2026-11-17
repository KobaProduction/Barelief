// SPDX-License-Identifier: MIT
#include <mir_libfmp_ports/chords.h>
#include "matrix.h"
#include <dsp_kernels/order_statistics.h>
#include <dsp_kernels/temporal_window.h>
#include <numeric>
namespace mir_libfmp_ports {
namespace {
void count(Evaluation &e, double reference, std::int32_t estimate) {
    if (reference != 0 && estimate != 0)
        ++e.true_positive;
    if (estimate > 0)
        ++e.false_positive;
    if (reference > 0)
        ++e.false_negative;
}
void ratios(Evaluation &e) {
    e.false_positive -= e.true_positive;
    e.false_negative -= e.true_positive;
    if (e.true_positive <= 0)
        return;
    e.precision = static_cast<double>(e.true_positive) / static_cast<double>(e.true_positive + e.false_positive);
    e.recall = static_cast<double>(e.true_positive) / static_cast<double>(e.true_positive + e.false_negative);
    e.f_measure = 2 * e.precision * e.recall / (e.precision + e.recall);
}
double filtered(std::span<const double> row, std::size_t time, std::span<double> window, bool median) {
    const auto origin = static_cast<std::ptrdiff_t>(time) - static_cast<std::ptrdiff_t>(window.size() / 2);
    if (!dsp_kernels::copy_zero_padded_frame(row, origin, window))
        throw std::invalid_argument("Source smoothing window geometry exceeds index range");
    if (median)
        return dsp_kernels::median_in_place(window, dsp_kernels::EvenMedian::Upper, true);
    return std::accumulate(window.begin(), window.end(), 0.) / static_cast<double>(window.size());
}
} // namespace
Evaluation compute_eval_measures(const Matrix &reference, const IndexMatrix &estimate) {
    const auto cols = detail::columns(reference);
    if (reference.size() != estimate.size())
        throw std::invalid_argument("Evaluation matrices must have identical shapes");
    Evaluation out;
    for (std::size_t k = 0; k < reference.size(); ++k) {
        if (estimate[k].size() != cols)
            throw std::invalid_argument("Evaluation matrices must have identical shapes");
        for (std::size_t n = 0; n < cols; ++n)
            count(out, reference[k][n], estimate[k][n]);
    }
    ratios(out);
    return out;
}
static void smooth_rows(const Matrix& input, Matrix& output, std::size_t cols, std::span<double> window, bool median) {
    for (std::size_t k = 0; k < input.size(); ++k)
        for (std::size_t n = 0; n < cols; ++n)
            output[k][n] = filtered(input[k], n, window, median);
}
Matrix smooth_feature_sequence(const Matrix &x, std::size_t size, std::string_view type) {
    const auto cols = detail::columns(x);
    if (type != "median" && type != "mean")
        return x;
    if (!size || (type == "median" && size % 2 == 0))
        throw std::invalid_argument("Source filter length must be positive and median length odd");
    auto out = detail::zeros(x.size(), cols);
    if (!cols)
        return out;
    std::vector<double> window(size);
    smooth_rows(x, out, cols, window, type == "median");
    return out;
}
namespace {
ChordResult finish(TemplateResult tem, const Matrix &annotation, double p) {
    auto hmm = viterbi_log_likelihood(uniform_transition_matrix(p), std::vector<double>(24, 1. / 24), tem.similarity);
    auto et = compute_eval_measures(annotation, tem.maxima);
    auto eh = compute_eval_measures(annotation, hmm.state_matrix);
    return {et, eh, std::move(tem.maxima), std::move(hmm.state_matrix), std::move(tem.similarity)};
}
Matrix32 narrow_selected(const Matrix &input) {
    Matrix32 result;
    result.reserve(input.size());
    for (const auto &row : input)
        result.emplace_back(row.begin(), row.end());
    return result;
}
} // namespace
ChordResult chord_recognition_all(const Matrix &x, const Matrix &annotation, double p, std::optional<std::size_t> size,
                                  std::string_view type) {
    auto features = size ? smooth_feature_sequence(x, *size, type) : x;
    return finish(chord_recognition_template(features, "1"), annotation, p);
}
ChordResult chord_recognition_all(const Matrix32 &x, const Matrix &annotation, double p,
                                  std::optional<std::size_t> size, std::string_view type) {
    if (size && type == "mean")
        return chord_recognition_all(detail::promote(x), annotation, p, size, type);
    const auto features = size ? narrow_selected(smooth_feature_sequence(detail::promote(x), *size, type)) : x;
    return finish(chord_recognition_template(features, "1"), annotation, p);
}
} // namespace mir_libfmp_ports
