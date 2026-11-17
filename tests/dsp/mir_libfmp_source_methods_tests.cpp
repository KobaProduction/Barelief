#include "mir_test_cases.h"
#include <mir_libfmp_ports/chords.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
namespace {
void require(bool value, const char *message) {
    if (!value)
        throw std::runtime_error(message);
}
void template_labels() {
    const auto templates = mir_libfmp_ports::generate_chord_templates(true);
    require(templates.size() == 12 && templates.front().size() == 25, "source nonchord template geometry");
    mir_libfmp_ports::Matrix x(12, std::vector<double>(2));
    for (auto k : {0U, 4U, 7U})
        x[k][0] = 1;
    const auto out = mir_libfmp_ports::chord_recognition_template(x);
    require(out.maxima[0][0] == 1, "C major source template decision");
    const auto normalized = mir_libfmp_ports::normalize_feature_sequence(x, "2");
    for (const auto &row : normalized)
        require(row[1] == 1 / std::sqrt(12.), "source low-energy fallback is uniform unit vector");
    const auto labels = mir_libfmp_ports::get_chord_labels("min", true);
    require(labels[0] == "C" && labels[12] == "Cmin" && labels.back() == "N", "source labels and custom minor suffix");
}
void decoding() {
    const mir_libfmp_ports::Matrix a{{.8, .2}, {.3, .7}}, b{{.7, .2, .1}, {.1, .3, .6}};
    const std::vector<double> initial{.6, .4};
    const std::vector<std::int64_t> o{0, 0, 1, 2, 2, 1};
    const auto probability = mir_libfmp_ports::viterbi(a, initial, b, o),
               log = mir_libfmp_ports::viterbi_log(a, initial, b, o);
    require(probability.states == log.states, "source probability and log decoding agree on well-conditioned HMM");
    require(probability.predecessors.size() == 2 && probability.predecessors.front().size() == 5,
            "native predecessor matrix is preserved");
    require(probability.states.front() == 0 && probability.states[3] == 1, "source state path has the expected change");
}
void smoothing_padding() {
    const mir_libfmp_ports::Matrix input{{1, 8, 2}};
    const auto median = mir_libfmp_ports::smooth_feature_sequence(input, 3, "median");
    const auto mean = mir_libfmp_ports::smooth_feature_sequence(input, 4, "mean");
    require(median == mir_libfmp_ports::Matrix{{1, 2, 2}}, "libfmp median uses source zero extension");
    require(mean == mir_libfmp_ports::Matrix{{2.25, 2.75, 2.75}}, "libfmp even mean preserves the source origin");
}
void tied_decoders() {
    const mir_libfmp_ports::Matrix transition{{.5, .5}, {.5, .5}}, likelihood{{1, 1, 1}, {1, 1, 1}};
    const std::vector<double> initial{.5, .5};
    const std::vector<std::int64_t> observations{0, 1, 2};
    const auto linear = mir_libfmp_ports::viterbi(transition, initial, likelihood, observations);
    const auto log = mir_libfmp_ports::viterbi_log_likelihood(transition, initial, likelihood);
    require(linear.states == std::vector<std::int32_t>{0, 0, 0} && log.states == linear.states,
            "libfmp linear and log Viterbi ties select the first state");
    require(linear.predecessors == mir_libfmp_ports::IndexMatrix{{0, 0}, {0, 0}} &&
                log.predecessors == linear.predecessors,
            "shared predecessor selection preserves full E matrices");
}
void chord_pipeline() {
    mir_libfmp_ports::Matrix x(12, std::vector<double>(9)), annotation(24, std::vector<double>(9));
    for (std::size_t n = 0; n < 9; ++n) {
        for (auto k : {0U, 4U, 7U})
            x[k][n] = 1;
        annotation[0][n] = 1;
    }
    const auto result = mir_libfmp_ports::chord_recognition_all(x, annotation, .15, 3, "median");
    require(result.template_evaluation.f_measure == 1 && result.hmm_evaluation.f_measure == 1,
            "complete source chord pipeline decisions/evaluation");
    require(result.template_evaluation.true_positive == 9, "exact source event count");
}
} // namespace
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--template-and-chord-evaluation", [] { template_labels(); smoothing_padding(); chord_pipeline(); }},
        {"--viterbi-ties-and-predecessors", [] { decoding(); tied_decoders(); }}
    });
}
