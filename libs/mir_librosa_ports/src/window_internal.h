// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "array.h"
namespace mir_librosa_ports::detail {
struct WindowSpec {
    Window window;
    bool periodic;
};
WindowSpec window_spec(const Window &, std::size_t, bool);
std::size_t window_argument_count(const Window &);
std::optional<double> window_argument(const Window &, std::size_t, std::optional<double>);
double window_number(const Window &, std::size_t, double);
std::int64_t window_integer(const Window &, std::size_t, std::int64_t);
std::vector<double> chebyshev_window(const Window &, std::size_t);
std::vector<double> dpss_window(const Window &, std::size_t, std::size_t);
std::vector<double> taylor_window(const Window &, std::size_t);
std::vector<double> kbd_window(const Window &, std::size_t, bool);
} // namespace mir_librosa_ports::detail
