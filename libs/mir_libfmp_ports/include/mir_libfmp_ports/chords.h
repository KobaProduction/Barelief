// SPDX-License-Identifier: MIT
// Source-derived: libfmp ed057ba7, c3s1_post_processing and c5 chord paths.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace mir_libfmp_ports {
using Matrix = std::vector<std::vector<double>>;
using Matrix32 = std::vector<std::vector<float>>;
using IndexMatrix = std::vector<std::vector<std::int32_t>>;
struct TemplateResult {
    Matrix similarity;
    IndexMatrix maxima;
};
struct ViterbiResult {
    std::vector<std::int32_t> states;
    Matrix accumulated;
    IndexMatrix predecessors, state_matrix;
};
struct Evaluation {
    double precision = 0, recall = 0, f_measure = 0;
    std::int64_t true_positive = 0, false_positive = 0, false_negative = 0;
};
struct ChordResult {
    Evaluation template_evaluation, hmm_evaluation;
    IndexMatrix template_chords, hmm_chords;
    Matrix similarity;
};
// Source normalization creates Float64 outputs even for lower-precision input.
Matrix normalize_feature_sequence(const Matrix &, std::string_view norm = "2", double threshold = .0001,
                                  const std::optional<std::vector<double>> &fallback = {});
Matrix normalize_feature_sequence(const Matrix32 &, std::string_view norm = "2", double threshold = .0001,
                                  const std::optional<std::vector<double>> &fallback = {});
Matrix generate_chord_templates(bool nonchord = false);
std::vector<std::string> get_chord_labels(std::string_view minor_suffix = "m", bool nonchord = false);
TemplateResult chord_recognition_template(const Matrix &, std::optional<std::string> norm_sim = "1",
                                          bool nonchord = false);
TemplateResult chord_recognition_template(const Matrix32 &, std::optional<std::string> norm_sim = "1",
                                          bool nonchord = false);
Matrix uniform_transition_matrix(double p = .01, std::size_t states = 24);
Matrix matrix_circular_mean(const Matrix &);
Matrix matrix_chord24_trans_inv(const Matrix &);
ViterbiResult viterbi(const Matrix &transitions, const std::vector<double> &initial, const Matrix &emissions,
                      const std::vector<std::int64_t> &observations);
ViterbiResult viterbi_log(const Matrix &transitions, const std::vector<double> &initial, const Matrix &emissions,
                          const std::vector<std::int64_t> &observations);
ViterbiResult viterbi_log_likelihood(const Matrix &transitions, const std::vector<double> &initial,
                                     const Matrix &likelihood);
ViterbiResult viterbi(const Matrix &, const std::vector<float> &, const Matrix32 &, const std::vector<std::int64_t> &);
ViterbiResult viterbi(const Matrix32 &, const std::vector<float> &, const Matrix32 &,
                      const std::vector<std::int64_t> &);
ViterbiResult viterbi_log(const Matrix32 &, const std::vector<float> &, const Matrix32 &,
                          const std::vector<std::int64_t> &);
ViterbiResult viterbi_log_likelihood(const Matrix32 &, const std::vector<float> &, const Matrix32 &);
Evaluation compute_eval_measures(const Matrix &reference, const IndexMatrix &estimated);
Matrix smooth_feature_sequence(const Matrix &, std::size_t filter_length = 41, std::string_view filter_type = "mean");
ChordResult chord_recognition_all(const Matrix &, const Matrix &annotation, double p = .15,
                                  std::optional<std::size_t> filter_length = {}, std::string_view filter_type = "mean");
ChordResult chord_recognition_all(const Matrix32 &, const Matrix &annotation, double p = .15,
                                  std::optional<std::size_t> filter_length = {}, std::string_view filter_type = "mean");
} // namespace mir_libfmp_ports
