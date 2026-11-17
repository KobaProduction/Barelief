// SPDX-License-Identifier: ISC
#include "cqt_internal.h"
namespace mir_librosa_ports::detail {
namespace {
StftConfig response_frontend(std::size_t nfft, std::size_t hop, const CqtConfig &config) {
    StftConfig c;
    c.fourier = config.fourier;
    c.frame_length = nfft;
    c.hop_length = hop;
    c.window.name = "ones";
    c.pad_mode = config.pad_mode;
    return c;
}
} // namespace
template <class T>
Matrix<std::complex<T>> cqt_response(std::span<const T> y, std::size_t nfft, std::size_t hop,
                                     const Matrix<std::complex<T>> &basis, const CqtConfig &config) {
    const auto spectrum = stft(y, response_frontend(nfft, hop, config));
    const auto frames = columns(spectrum);
    auto result = zeros<std::complex<T>>(basis.size(), frames);
    for (std::size_t k = 0; k < basis.size(); ++k)
        for (std::size_t f = 0; f < spectrum.size(); ++f)
            for (std::size_t t = 0; t < frames; ++t)
                result[k][t] += basis[k][f] * spectrum[f][t];
    return result;
}
template Matrix<std::complex<float>> cqt_response(std::span<const float>, std::size_t, std::size_t,
                                                  const Matrix<std::complex<float>> &, const CqtConfig &);
template Matrix<std::complex<double>> cqt_response(std::span<const double>, std::size_t, std::size_t,
                                                   const Matrix<std::complex<double>> &, const CqtConfig &);
} // namespace mir_librosa_ports::detail
