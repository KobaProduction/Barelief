// SPDX-License-Identifier: MIT
#include <mir_libfmp_ports/chords.h>
#include "matrix.h"
#include <array>
namespace mir_libfmp_ports {
namespace {
Matrix similarity(const Matrix &templates, const Matrix &x) {
    const auto frames = detail::columns(x);
    auto result = detail::zeros(detail::columns(templates), frames);
    for (std::size_t c = 0; c < result.size(); ++c)
        for (std::size_t n = 0; n < frames; ++n)
            for (std::size_t k = 0; k < x.size(); ++k)
                result[c][n] += templates[k][c] * x[k][n];
    return result;
}
IndexMatrix maxima(const Matrix &x) {
    const auto frames = detail::columns(x);
    auto result = detail::izeros(x.size(), frames);
    for (std::size_t n = 0; n < frames; ++n)
        result[detail::argmax(detail::column(x, n))][n] = 1;
    return result;
}
} // namespace
Matrix generate_chord_templates(bool nonchord) {
    auto out = detail::zeros(12, nonchord ? 25 : 24);
    for (std::size_t shift = 0; shift < 12; ++shift) {
        for (auto interval : std::array<std::size_t, 3>{0, 4, 7})
            out[(shift + interval) % 12][shift] = 1;
        for (auto interval : std::array<std::size_t, 3>{0, 3, 7})
            out[(shift + interval) % 12][shift + 12] = 1;
        if (nonchord)
            out[shift][24] = 1;
    }
    return out;
}
std::vector<std::string> get_chord_labels(std::string_view suffix, bool nonchord) {
    std::vector<std::string> out{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    for (std::size_t i = 0; i < 12; ++i)
        out.push_back(out[i] + std::string(suffix));
    if (nonchord)
        out.emplace_back("N");
    return out;
}
namespace {
TemplateResult recognized(Matrix normalized, std::optional<std::string> norm_sim, bool nonchord) {
    const auto templates = normalize_feature_sequence(generate_chord_templates(nonchord), "2");
    auto sim = similarity(templates, normalized);
    if (norm_sim)
        sim = normalize_feature_sequence(sim, *norm_sim);
    auto decisions = maxima(sim);
    return {std::move(sim), std::move(decisions)};
}
} // namespace
TemplateResult chord_recognition_template(const Matrix &x, std::optional<std::string> norm_sim, bool nonchord) {
    if (x.size() != 12)
        throw std::invalid_argument("Template source matmul requires 12 chroma rows");
    return recognized(normalize_feature_sequence(x, "2"), std::move(norm_sim), nonchord);
}
TemplateResult chord_recognition_template(const Matrix32 &x, std::optional<std::string> norm_sim, bool nonchord) {
    if (x.size() != 12)
        throw std::invalid_argument("Template source matmul requires 12 chroma rows");
    return recognized(normalize_feature_sequence(x, "2"), std::move(norm_sim), nonchord);
}
} // namespace mir_libfmp_ports
