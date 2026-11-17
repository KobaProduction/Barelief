// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "pitch_internal.h"
namespace mir_librosa_ports {
namespace {
std::pair<std::size_t, std::size_t> pitch_grid(const PyinConfig &c) {
    const double per_semitone = std::ceil(1. / c.resolution),
                 bins = std::floor(12 * per_semitone * std::log2(c.fmax / c.fmin)) + 1;
    const double size_bound = std::ldexp(1., std::numeric_limits<std::size_t>::digits);
    if (!std::isfinite(per_semitone) || per_semitone < 1 || per_semitone >= size_bound || !std::isfinite(bins) ||
        bins < 2 || bins > detail::pyin_state_capacity / 2)
        throw detail::ParameterError("Source pYIN pitch grid exceeds decoder index range");
    return {static_cast<std::size_t>(bins), static_cast<std::size_t>(per_semitone)};
}
void decoded_output(PyinResult &output, const std::vector<std::uint16_t> &states, const PyinConfig &c, std::size_t bins,
                    std::size_t per_semitone) {
    output.f0.resize(states.size());
    output.voiced.resize(states.size());
    for (std::size_t n = 0; n < states.size(); ++n) {
        output.voiced[n] = states[n] < bins;
        output.f0[n] =
            c.fmin * std::pow(2., static_cast<double>(states[n] % bins) / (12 * static_cast<double>(per_semitone)));
        if (c.fill_na && !output.voiced[n])
            output.f0[n] = *c.fill_na;
    }
}
} // namespace
template <class T>
PyinResult detail::pyin_observed(std::span<const T> y, const PyinConfig &config, std::vector<std::uint16_t> *trace) {
    const auto geometry = detail::yin_geometry(config);
    const auto [bins, per_semitone] = pitch_grid(config);
    const auto width = detail::pyin_transition_width(config, bins, per_semitone);
    const auto difference = detail::cmnd(frame(y, config), geometry, config.fourier),
               shifts = detail::interpolation(difference);
    PyinResult out;
    const auto observation =
        detail::pyin_observations(difference, shifts, config, geometry, bins, per_semitone, out.voiced_probability);
    const auto transition = detail::pyin_transition(config, bins, width);
    const auto states = detail::decode_pyin(observation, transition, config.transition_min_prob);
    decoded_output(out, states, config, bins, per_semitone);
    if (trace)
        *trace = states;
    return out;
}
template <class T> PyinResult pyin(std::span<const T> y, const PyinConfig &config) {
    return detail::pyin_observed(y, config, nullptr);
}
template PyinResult detail::pyin_observed(std::span<const float>, const PyinConfig &, std::vector<std::uint16_t> *);
template PyinResult detail::pyin_observed(std::span<const double>, const PyinConfig &, std::vector<std::uint16_t> *);
template PyinResult pyin(std::span<const float>, const PyinConfig &);
template PyinResult pyin(std::span<const double>, const PyinConfig &);
} // namespace mir_librosa_ports
