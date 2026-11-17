// SPDX-License-Identifier: BSD-3-Clause
// Adapted SciPy1.18.1 signal.windows.get_window dispatch; see source_manifest.json.
#include "window_internal.h"
#include <array>
namespace mir_librosa_ports::detail {
namespace {
constexpr std::pair<std::string_view, std::string_view> aliases[] = {{"barthann", "barthann"},
                                                                     {"brthan", "barthann"},
                                                                     {"bth", "barthann"},
                                                                     {"bartlett", "bartlett"},
                                                                     {"bart", "bartlett"},
                                                                     {"brt", "bartlett"},
                                                                     {"blackman", "blackman"},
                                                                     {"black", "blackman"},
                                                                     {"blk", "blackman"},
                                                                     {"blackmanharris", "blackmanharris"},
                                                                     {"blackharr", "blackmanharris"},
                                                                     {"bkh", "blackmanharris"},
                                                                     {"bohman", "bohman"},
                                                                     {"bman", "bohman"},
                                                                     {"bmn", "bohman"},
                                                                     {"boxcar", "boxcar"},
                                                                     {"box", "boxcar"},
                                                                     {"ones", "boxcar"},
                                                                     {"rect", "boxcar"},
                                                                     {"rectangular", "boxcar"},
                                                                     {"chebwin", "chebwin"},
                                                                     {"cheb", "chebwin"},
                                                                     {"cosine", "cosine"},
                                                                     {"halfcosine", "cosine"},
                                                                     {"dpss", "dpss"},
                                                                     {"exponential", "exponential"},
                                                                     {"poisson", "exponential"},
                                                                     {"flattop", "flattop"},
                                                                     {"flat", "flattop"},
                                                                     {"flt", "flattop"},
                                                                     {"gaussian", "gaussian"},
                                                                     {"gauss", "gaussian"},
                                                                     {"gss", "gaussian"},
                                                                     {"general cosine", "general_cosine"},
                                                                     {"general_cosine", "general_cosine"},
                                                                     {"general gaussian", "general_gaussian"},
                                                                     {"general_gaussian", "general_gaussian"},
                                                                     {"general gauss", "general_gaussian"},
                                                                     {"general_gauss", "general_gaussian"},
                                                                     {"ggs", "general_gaussian"},
                                                                     {"general hamming", "general_hamming"},
                                                                     {"general_hamming", "general_hamming"},
                                                                     {"hamming", "hamming"},
                                                                     {"hamm", "hamming"},
                                                                     {"ham", "hamming"},
                                                                     {"hann", "hann"},
                                                                     {"han", "hann"},
                                                                     {"kaiser", "kaiser"},
                                                                     {"ksr", "kaiser"},
                                                                     {"kaiser bessel derived", "kaiser_bessel_derived"},
                                                                     {"kaiser_bessel_derived", "kaiser_bessel_derived"},
                                                                     {"kbd", "kaiser_bessel_derived"},
                                                                     {"lanczos", "lanczos"},
                                                                     {"sinc", "lanczos"},
                                                                     {"nuttall", "nuttall"},
                                                                     {"nutl", "nuttall"},
                                                                     {"nut", "nuttall"},
                                                                     {"parzen", "parzen"},
                                                                     {"parz", "parzen"},
                                                                     {"par", "parzen"},
                                                                     {"taylor", "taylor"},
                                                                     {"taylorwin", "taylor"},
                                                                     {"triangle", "triang"},
                                                                     {"triang", "triang"},
                                                                     {"tri", "triang"},
                                                                     {"tukey", "tukey"},
                                                                     {"tuk", "tukey"}};
std::string canonical_name(std::string_view name) {
    for (const auto &[alias, canonical] : aliases)
        if (name == alias)
            return std::string(canonical);
    throw WindowError("ValueError", "Invalid source window name");
}
struct Arity {
    std::size_t minimum, maximum;
    bool required;
};
Arity arity(std::string_view name) {
    if (name == "general_gaussian")
        return {2, 2, true};
    if (name == "exponential")
        return {0, 2, false};
    if (name == "taylor")
        return {0, 3, false};
    if (name == "tukey")
        return {0, 1, false};
    if (name == "kaiser" || name == "kaiser_bessel_derived" || name == "gaussian" || name == "general_cosine" ||
        name == "general_hamming" || name == "chebwin" || name == "dpss")
        return {1, 1, true};
    return {0, 0, false};
}
void valid_arguments(const Window &w) {
    const auto rule = arity(w.name);
    const auto count = window_argument_count(w);
    if (!count && rule.required)
        throw WindowError("ValueError", "Source window requires parameters");
    if (!rule.maximum && count)
        throw WindowError("ValueError", "Source window does not allow parameters");
    if (count < rule.minimum || count > rule.maximum)
        throw WindowError(w.name == "dpss" ? "ValueError" : "TypeError", "Wrong number of source window parameters");
}
} // namespace
std::size_t window_argument_count(const Window &w) {
    if (w.name == "general_cosine")
        return w.parameter_tuple || !w.parameters.empty() ? 1 : 0;
    return w.arguments.empty() ? w.parameters.size() : w.arguments.size();
}
std::optional<double> window_argument(const Window &w, std::size_t index, std::optional<double> fallback) {
    if (w.arguments.empty())
        return index < w.parameters.size() ? std::optional<double>(w.parameters[index]) : fallback;
    if (index >= w.arguments.size())
        return fallback;
    return std::visit(
        [](const auto &v) -> std::optional<double> {
            if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::monostate>)
                return {};
            else
                return static_cast<double>(v);
        },
        w.arguments[index]);
}
double window_number(const Window &w, std::size_t index, double fallback) {
    const auto value = window_argument(w, index, fallback);
    if (!value)
        throw WindowError("TypeError", "Source numeric window parameter is None");
    return *value;
}
std::int64_t window_integer(const Window &w, std::size_t index, std::int64_t fallback) {
    if (index >= window_argument_count(w))
        return fallback;
    if (!w.arguments.empty()) {
        if (const auto *value = std::get_if<std::int64_t>(&w.arguments[index]))
            return *value;
        if (const auto *value = std::get_if<bool>(&w.arguments[index]))
            return *value;
    }
    throw WindowError("TypeError", "Source window parameter requires an integer");
}
WindowSpec window_spec(const Window &input, std::size_t size, bool periodic) {
    auto w = input;
    std::string_view name = w.name;
    if (!size)
        throw WindowError("ValueError", "Source named window length must be positive");
    if (name.ends_with("_symmetric")) {
        periodic = false;
        name.remove_suffix(10);
    } else if (name.ends_with("_periodic")) {
        periodic = true;
        name.remove_suffix(9);
    }
    w.name = canonical_name(name);
    valid_arguments(w);
    return {std::move(w), periodic};
}
} // namespace mir_librosa_ports::detail
