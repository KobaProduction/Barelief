// SPDX-License-Identifier: ISC
#include "pitch_internal.h"
#include <dsp_kernels/sparse_markov.h>
#include <limits>
namespace mir_librosa_ports::detail {
namespace {
struct Transition {
    std::size_t predecessor;
    double log_probability;
};
using SparseTransitions = std::vector<std::vector<Transition>>;
std::vector<Transition> transition_column(const Matrix<double> &matrix, std::size_t j, double cutoff) {
    std::vector<Transition> row;
    const auto tiny = std::numeric_limits<double>::min();
    for (std::size_t k = 0; k < matrix.size(); ++k) {
        const auto log = std::log(matrix[k][j] + tiny);
        if (!std::isfinite(cutoff) || log >= cutoff)
            row.push_back({k, log});
    }
    if (row.empty())
        throw ParameterError("Empty transition matrix detected for source state");
    return row;
}
SparseTransitions transitions(const Matrix<double> &matrix, std::optional<double> threshold) {
    if (threshold && !(*threshold >= 0))
        throw ParameterError("transition_min_prob must be nonnegative or None");
    const double tiny = std::numeric_limits<double>::min();
    const auto cutoff =
        threshold && *threshold > 0 ? std::log(*threshold + tiny) : -std::numeric_limits<double>::infinity();
    SparseTransitions out(matrix.size());
    for (std::size_t j = 0; j < matrix.size(); ++j)
        out[j] = transition_column(matrix, j, cutoff);
    return out;
}
std::vector<double> initial_values(const Matrix<double> &observation) {
    std::vector<double> out(observation.size());
    const double tiny = std::numeric_limits<double>::min();
    const double prior = std::log(1. / static_cast<double>(observation.size()) + tiny);
    for (std::size_t k = 0; k < out.size(); ++k)
        out[k] = std::log(observation[k][0] + tiny) + prior;
    return out;
}
dsp_kernels::ViterbiPredecessor<double, std::uint16_t> maximum_predecessor(const std::vector<Transition> &row,
                                                                           const std::vector<double> &previous) {
    using Candidate = dsp_kernels::ViterbiPredecessor<double, std::uint16_t>;
    return dsp_kernels::viterbi_transition_max(0, row.size(), Candidate{-std::numeric_limits<double>::infinity(), 0},
                                               [&](std::size_t k) {
                                                   const auto &edge = row[k];
                                                   return Candidate{previous[edge.predecessor] + edge.log_probability,
                                                                    static_cast<std::uint16_t>(edge.predecessor)};
                                               });
}
void step(std::vector<double> &values, std::vector<std::uint16_t> &pointers, const SparseTransitions &trans,
          const Matrix<double> &observation, std::size_t time) {
    const auto previous = values;
    for (std::size_t j = 0; j < trans.size(); ++j) {
        const auto [cost, index] = maximum_predecessor(trans[j], previous);
        pointers[j] = index;
        values[j] = std::log(observation[j][time] + std::numeric_limits<double>::min()) + cost;
    }
}
} // namespace
std::vector<std::uint16_t> decode_pyin(const Matrix<double> &observation, const Matrix<double> &transition,
                                       std::optional<double> threshold) {
    const auto frames = columns(observation);
    if (!frames || observation.empty() || observation.size() > pyin_state_capacity ||
        observation.size() != transition.size() || columns(transition) != transition.size())
        throw ParameterError("Invalid source pYIN decoder frame or state geometry");
    const auto trans = transitions(transition, threshold);
    auto values = initial_values(observation);
    std::vector<std::vector<std::uint16_t>> pointers(frames, std::vector<std::uint16_t>(observation.size()));
    for (std::size_t time = 1; time < frames; ++time)
        step(values, pointers[time], trans, observation, time);
    std::vector<std::uint16_t> states(frames);
    states.back() = static_cast<std::uint16_t>(argmax(std::span<const double>(values)));
    for (std::size_t n = frames - 1; n > 0; --n)
        states[n - 1] = pointers[n][states[n]];
    return states;
}
} // namespace mir_librosa_ports::detail
