// SPDX-License-Identifier: ISC
#include "pitch_internal.h"
#include <numeric>
namespace mir_librosa_ports::detail {
namespace {
std::vector<double> beta_probabilities(const PyinConfig &config) {
    if (!config.n_thresholds)
        throw ParameterError("Source threshold grid is empty");
    std::vector<double> probabilities(config.n_thresholds);
    double previous = 0;
    for (std::size_t k = 0; k < probabilities.size(); ++k) {
        const auto value = beta_cdf(static_cast<double>(k + 1) / static_cast<double>(probabilities.size()),
                                    config.beta_a, config.beta_b);
        probabilities[k] = value - previous;
        previous = value;
    }
    return probabilities;
}
std::vector<std::size_t> troughs(const std::vector<double> &frame) {
    if (frame.size() < 2)
        throw ParameterError("Source pYIN trough endpoint requires at least two bins");
    std::vector<std::size_t> indices;
    for (std::size_t k = 0; k < frame.size(); ++k)
        if (localmin(std::span<const double>(frame), k))
            indices.push_back(k);
    return indices;
}
double boltzmann(std::size_t position, std::size_t count, double parameter) {
    return (1 - std::exp(-parameter)) * std::exp(-parameter * static_cast<double>(position)) /
           (1 - std::exp(-parameter * static_cast<double>(count)));
}
void threshold_prior(std::vector<double> &probabilities, const std::vector<double> &heights, double threshold,
                     double beta, double parameter) {
    const auto count = static_cast<std::size_t>(
        std::count_if(heights.begin(), heights.end(), [threshold](double v) { return v < threshold; }));
    std::size_t position = 0;
    for (std::size_t k = 0; k < heights.size(); ++k)
        if (heights[k] < threshold) {
            probabilities[k] += boltzmann(position, count, parameter) * beta;
            ++position;
        }
}
std::vector<double> candidate_probabilities(const std::vector<double> &heights, const std::vector<double> &betas,
                                            const PyinConfig &config) {
    std::vector<double> probabilities(heights.size());
    for (std::size_t t = 0; t < betas.size(); ++t)
        threshold_prior(probabilities, heights, static_cast<double>(t + 1) / static_cast<double>(betas.size()),
                        betas[t], config.boltzmann_parameter);
    const auto best = argmin(std::span<const double>(heights));
    double unrepresented = 0;
    for (std::size_t t = 0; t < betas.size(); ++t)
        if (!(heights[best] < static_cast<double>(t + 1) / static_cast<double>(betas.size())))
            unrepresented += betas[t];
    probabilities[best] += config.no_trough_prob * unrepresented;
    return probabilities;
}
std::size_t candidate_bin(double period, const PyinConfig &c, std::size_t pitch_bins, std::size_t bins_per_semitone) {
    const auto unbounded =
        std::nearbyint(12 * static_cast<double>(bins_per_semitone) * std::log2(c.sr / period / c.fmin));
    const auto bin = std::clamp(unbounded, 0., static_cast<double>(pitch_bins));
    if (!std::isfinite(bin))
        throw ParameterError("Invalid source pYIN candidate bin");
    return static_cast<std::size_t>(bin);
}
void observation_column(Matrix<double> &obs, const Matrix<double> &difference, const Matrix<double> &shifts,
                        std::size_t frame, const PyinConfig &c, YinGeometry g, std::size_t pitch_bins,
                        std::size_t bins_per_semitone, const std::vector<double> &betas) {
    const auto values = column(difference, frame);
    const auto indices = troughs(values);
    if (indices.empty())
        return;
    std::vector<double> heights;
    for (auto k : indices)
        heights.push_back(values[k]);
    const auto probabilities = candidate_probabilities(heights, betas, c);
    for (std::size_t k = 0; k < indices.size(); ++k)
        if (probabilities[k] != 0) {
            const auto period = static_cast<double>(g.minimum + indices[k]) + shifts[indices[k]][frame];
            obs[candidate_bin(period, c, pitch_bins, bins_per_semitone)][frame] = probabilities[k];
        }
}
void voicing(Matrix<double> &observations, std::size_t bins, std::vector<double> &voiced) {
    voiced.assign(columns(observations), 0.);
    for (std::size_t n = 0; n < voiced.size(); ++n) {
        for (std::size_t k = 0; k < bins; ++k)
            voiced[n] += observations[k][n];
        voiced[n] = std::clamp(voiced[n], 0., 1.);
        for (std::size_t k = bins; k < 2 * bins; ++k)
            observations[k][n] = (1 - voiced[n]) / static_cast<double>(bins);
    }
}
} // namespace
Matrix<double> pyin_observations(const Matrix<double> &difference, const Matrix<double> &shifts,
                                 const PyinConfig &config, YinGeometry geometry, std::size_t pitch_bins,
                                 std::size_t bins_per_semitone, std::vector<double> &voiced) {
    const auto betas = beta_probabilities(config);
    auto result = zeros<double>(2 * pitch_bins, columns(difference));
    for (std::size_t n = 0; n < columns(difference); ++n)
        observation_column(result, difference, shifts, n, config, geometry, pitch_bins, bins_per_semitone, betas);
    voicing(result, pitch_bins, voiced);
    return result;
}
} // namespace mir_librosa_ports::detail
