// SPDX-License-Identifier: ISC
#include <mir_librosa_ports/native.h>
#include "array.h"
namespace mir_librosa_ports {
template <class T> Matrix<T> spectrogram(std::span<const T> y, const StftConfig &config, double power) {
    auto result = detail::magnitude(stft(y, config));
    if (power == 1)
        return result;
    for (auto &row : result)
        for (auto &value : row)
            value = power == 2 ? value * value : std::pow(value, static_cast<T>(power));
    return result;
}
template Matrix<float> spectrogram(std::span<const float>, const StftConfig &, double);
template Matrix<double> spectrogram(std::span<const double>, const StftConfig &, double);
} // namespace mir_librosa_ports
