// SPDX-License-Identifier: ISC
#include "pitch_internal.h"
#include <numeric>
namespace mir_librosa_ports::detail {
namespace {
void truncate_transition(std::vector<double> &row, std::size_t width, std::size_t state) {
    for (std::size_t k = 0; k < row.size(); ++k)
        if (k > state + width / 2 || (state > width / 2 && k < state - width / 2))
            row[k] = 0;
    const auto total = std::accumulate(row.begin(), row.end(), 0.);
    for (auto &value : row)
        value /= total;
}
std::vector<double> local_transition(std::size_t states, std::size_t width, std::size_t state) {
    if (states <= 1 || !width || width > states)
        throw ParameterError("Invalid source transition geometry");
    Window window;
    window.name = "triangle";
    const auto triangular = get_window(window, width, false);
    std::vector<double> result(states);
    const auto left = (states - width) / 2, roll = states / 2 + state + 1;
    for (std::size_t k = 0; k < width; ++k)
        result[(left + k + roll) % states] = triangular[k];
    truncate_transition(result, width, state);
    return result;
}
} // namespace
std::size_t pyin_transition_width(const PyinConfig &c, std::size_t states, std::size_t bps) {
    const auto semitones = std::nearbyint(c.max_transition_rate * 12 *
                                          static_cast<double>(c.hop_length.value_or(c.frame_length / 4)) / c.sr);
    if (states <= 1 || states > pyin_state_capacity / 2 || !bps || !std::isfinite(semitones) || semitones < 0 ||
        semitones > static_cast<double>((states - 1) / bps))
        throw ParameterError("Invalid source transition width");
    if (!(c.switch_prob >= 0 && c.switch_prob <= 1))
        throw ParameterError("Switch probability must lie in[0,1]");
    return static_cast<std::size_t>(semitones) * bps + 1;
}
Matrix<double> pyin_transition(const PyinConfig &c, std::size_t states, std::size_t width) {
    auto result = zeros<double>(2 * states, 2 * states);
    for (std::size_t i = 0; i < states; ++i) {
        const auto row = local_transition(states, width, i);
        for (std::size_t j = 0; j < states; ++j) {
            result[i][j] = result[states + i][states + j] = (1 - c.switch_prob) * row[j];
            result[i][states + j] = result[states + i][j] = c.switch_prob * row[j];
        }
    }
    return result;
}
} // namespace mir_librosa_ports::detail
