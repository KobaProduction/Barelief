// SPDX-License-Identifier: BSD-3-Clause
// Source scipy.signal._signaltools._conv_ops/_fftconv_faster, ndim2/mode=same.
#include "cq_convolution.h"
namespace mir_librosa_ports::detail {
bool cq_fft_faster(std::size_t rows, std::size_t columns, std::size_t height, std::size_t width) {
    const double total = static_cast<double>(rows + height - 1) * static_cast<double>(columns + width - 1);
    const double direct = static_cast<double>(rows) * static_cast<double>(columns) * static_cast<double>(height) *
                          static_cast<double>(width);
    return 2.04735e-9 * (3 * total * std::log(total)) < 1.55367e-8 * direct - 1e-4;
}
} // namespace mir_librosa_ports::detail
