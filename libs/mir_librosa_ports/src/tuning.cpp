// SPDX-License-Identifier: ISC
// Source estimate_tuning has one median threshold over every leading audio axis.
#include <mir_librosa_ports/native.h>
#include "array.h"
namespace mir_librosa_ports {
namespace {
template <class T> std::vector<T> voiced_magnitudes(const std::vector<PiptrackResult<T>> &tracks) {
    std::vector<T> result;
    for (const auto &track : tracks)
        for (std::size_t k = 0; k < track.pitches.size(); ++k)
            for (std::size_t n = 0; n < track.pitches[k].size(); ++n)
                if (track.pitches[k][n] > 0)
                    result.push_back(track.magnitudes[k][n]);
    return result;
}
template <class T> std::vector<double> selected_frequencies(const std::vector<PiptrackResult<T>> &tracks, T threshold) {
    std::vector<double> result;
    for (const auto &track : tracks)
        for (std::size_t k = 0; k < track.pitches.size(); ++k)
            for (std::size_t n = 0; n < track.pitches[k].size(); ++n)
                if (track.pitches[k][n] > 0 && track.magnitudes[k][n] >= threshold)
                    result.push_back(track.pitches[k][n]);
    return result;
}
} // namespace
template <class T>
double estimate_tuning(std::span<const Matrix<T>> spectra, double sr, std::optional<std::size_t> nfft,
                       double resolution, std::size_t bins_per_octave) {
    PiptrackConfig config;
    config.sr = sr;
    config.n_fft = nfft;
    std::vector<PiptrackResult<T>> tracks;
    tracks.reserve(spectra.size());
    for (const auto &spectrum : spectra)
        tracks.push_back(piptrack(spectrum, config));
    const auto magnitudes = voiced_magnitudes(tracks);
    const auto threshold = magnitudes.empty() ? T(0) : detail::median(magnitudes);
    return pitch_tuning(selected_frequencies(tracks, threshold), resolution, bins_per_octave);
}
template double estimate_tuning(std::span<const Matrix<float>>, double, std::optional<std::size_t>, double,
                                std::size_t);
template double estimate_tuning(std::span<const Matrix<double>>, double, std::optional<std::size_t>, double,
                                std::size_t);
} // namespace mir_librosa_ports
