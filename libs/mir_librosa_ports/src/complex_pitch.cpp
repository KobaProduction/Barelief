// SPDX-License-Identifier: ISC
// Source piptrack/estimate_tuning rectify complex supplied spectra before peaks.
#include "array.h"
namespace mir_librosa_ports {
template <class T> PiptrackResult<T> piptrack(const Matrix<std::complex<T>> &spectrum, const PiptrackConfig &config) {
    return piptrack(detail::magnitude(spectrum), config);
}
template <class T>
double estimate_tuning(std::span<const Matrix<std::complex<T>>> spectra, double sr, std::optional<std::size_t> nfft,
                       double resolution, std::size_t bins) {
    std::vector<Matrix<T>> magnitudes;
    magnitudes.reserve(spectra.size());
    for (const auto &matrix : spectra)
        magnitudes.push_back(detail::magnitude(matrix));
    return estimate_tuning(std::span<const Matrix<T>>(magnitudes), sr, nfft, resolution, bins);
}
template <class T>
double estimate_tuning(const Matrix<std::complex<T>> &spectrum, double sr, std::optional<std::size_t> nfft,
                       double resolution, std::size_t bins) {
    return estimate_tuning(std::span<const Matrix<std::complex<T>>>(&spectrum, 1), sr, nfft, resolution, bins);
}
#define MIR_COMPLEX_PITCH(T)                                                                                           \
    template PiptrackResult<T> piptrack(const Matrix<std::complex<T>> &, const PiptrackConfig &);                      \
    template double estimate_tuning(const Matrix<std::complex<T>> &, double, std::optional<std::size_t>, double,       \
                                    std::size_t);                                                                      \
    template double estimate_tuning(std::span<const Matrix<std::complex<T>>>, double, std::optional<std::size_t>,      \
                                    double, std::size_t);
MIR_COMPLEX_PITCH(float)
MIR_COMPLEX_PITCH(double)
#undef MIR_COMPLEX_PITCH
} // namespace mir_librosa_ports
