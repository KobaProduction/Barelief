// SPDX-License-Identifier: ISC
#include "config.h"
namespace mir_librosa_native::detail {
namespace {
[[noreturn]] void type_error(std::string_view name) {
    throw rt::SourceError("TypeError", "Invalid source setting type: " + std::string(name));
}
} // namespace
double number(const rt::Settings &s, std::string_view name, double fallback) {
    const auto *value = rt::find_setting(s, name);
    if (!value)
        return fallback;
    if (const auto *boolean = std::get_if<bool>(value))
        return *boolean ? 1. : 0.;
    if (const auto *integer = std::get_if<std::uint32_t>(value))
        return *integer;
    if (!rt::scalar_as_double(*value, fallback))
        type_error(name);
    return fallback;
}
std::optional<double> optional_number(const rt::Settings &s, std::string_view name, std::optional<double> fallback) {
    const auto *value = rt::find_setting(s, name);
    if (!value)
        return fallback;
    if (rt::optional_scalar_as_double(*value, fallback))
        return fallback;
    return number(s, name, 0);
}
std::size_t size(const rt::Settings &s, std::string_view name, std::size_t fallback) {
    const auto *value = rt::find_setting(s, name);
    if (!value)
        return fallback;
    if (const auto *boolean = std::get_if<bool>(value))
        return *boolean ? 1 : 0;
    if (const auto *integer = std::get_if<std::uint32_t>(value))
        return *integer;
    std::int64_t count = 0;
    if (!rt::signed_integer(*value, count))
        type_error(name);
    if (count < 0)
        throw rt::SourceError("ParameterError", "Source length must be nonnegative: " + std::string(name));
    return static_cast<std::size_t>(count);
}
std::optional<std::size_t> optional_size(const rt::Settings &s, std::string_view name,
                                         std::optional<std::size_t> fallback) {
    const auto *value = rt::find_setting(s, name);
    if (!value)
        return fallback;
    if (std::holds_alternative<rt::None>(*value))
        return {};
    return size(s, name, 0);
}
bool boolean(const rt::Settings &s, std::string_view name, bool fallback) {
    if (!rt::find_setting(s, name))
        return fallback;
    const auto *value = rt::setting_if<bool>(s, name);
    if (!value)
        type_error(name);
    return *value;
}
std::string text(const rt::Settings &s, std::string_view name, std::string fallback) {
    if (!rt::find_setting(s, name))
        return fallback;
    const auto *value = rt::setting_if<std::string>(s, name);
    if (!value)
        type_error(name);
    return *value;
}
namespace {
template <class T> void coefficients(source::Window &result, const std::vector<T> &values) {
    result.explicit_coefficients = true;
    result.coefficients.assign(values.begin(), values.end());
    result.coefficients_float32 = std::is_same_v<T, float> || std::is_same_v<T, std::uint8_t>;
    result.integer_coefficients = std::is_integral_v<T>;
}
template <class T> void coefficients(source::Window &result, const std::vector<std::complex<T>> &values) {
    result.complex_window = true;
    result.complex_values.assign(values.begin(), values.end());
    result.coefficients_float32 = std::is_same_v<T, float>;
}
bool coefficient_value(source::Window &result, const rt::Value &value) {
    return std::visit(
        [&](const auto &item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, rt::Float64Vector> || std::is_same_v<T, rt::Float32Vector> ||
                          std::is_same_v<T, rt::Int32Vector> || std::is_same_v<T, rt::Int64Vector> ||
                          std::is_same_v<T, rt::Complex32Vector> || std::is_same_v<T, rt::Complex64Vector>) {
                coefficients(result, item);
                return true;
            } else if constexpr (std::is_same_v<T, rt::BoolVector>) {
                coefficients(result, item.data);
                return true;
            } else
                return false;
        },
        value);
}
std::optional<double> scalar_kaiser(const rt::Value &value) {
    double beta = 0;
    if (rt::scalar_as_double(value, beta))
        return beta;
    if (const auto *boolean = std::get_if<bool>(&value))
        return *boolean ? 1. : 0.;
    if (const auto *integer = std::get_if<std::uint32_t>(&value))
        return *integer;
    return {};
}
void window_value(source::Window &result, const rt::Value &value, std::string_view name) {
    if (const auto *label = std::get_if<std::string>(&value)) {
        result.name = *label;
        return;
    }
    if (coefficient_value(result, value))
        return;
    if (const auto beta = scalar_kaiser(value)) {
        result.name = "kaiser";
        result.parameters = {*beta};
        return;
    }
    throw rt::SourceError("ParameterError", "Invalid source window specification: " + std::string(name));
}
source::WindowArgument window_argument(const rt::Value &value) {
    if (std::holds_alternative<rt::None>(value))
        return std::monostate{};
    if (const auto *boolean = std::get_if<bool>(&value))
        return *boolean;
    std::int64_t integer = 0;
    if (rt::signed_integer(value, integer))
        return integer;
    double number = 0;
    if (rt::scalar_as_double(value, number))
        return number;
    throw rt::SourceError("TypeError", "Invalid source window tuple argument");
}
void window_parameters(source::Window &result, const rt::Settings &s, const std::string &name) {
    if (const auto *values = rt::setting_if<rt::Float64Vector>(s, name + "_parameters")) {
        result.parameters = *values;
        result.parameter_tuple = true;
    } else if (const auto *values = rt::setting_if<rt::Int64Vector>(s, name + "_parameters")) {
        result.parameter_tuple = true;
        if (result.name == "general_cosine" || result.name == "general cosine")
            result.parameters.assign(values->begin(), values->end());
        else
            for (auto value : *values)
                result.arguments.emplace_back(value);
    } else if (rt::find_setting(s, name + "_parameters"))
        throw rt::SourceError("TypeError", "Source window parameters require a numeric vector");
}
void window_tuple(source::Window &result, const rt::Settings &s, const std::string &name) {
    const auto *count = rt::find_setting(s, name + "_argument_count");
    if (!count)
        return;
    result.parameters.clear();
    result.arguments.clear();
    result.parameter_tuple = true;
    const auto length = size(s, name + "_argument_count", 0);
    for (std::size_t k = 0; k < length; ++k) {
        const auto *value = rt::find_setting(s, name + "_argument_" + std::to_string(k));
        if (!value)
            throw rt::SourceError("TypeError", "Missing source window tuple argument");
        result.arguments.push_back(window_argument(*value));
    }
}
} // namespace
source::Window window(const rt::Settings &s, std::string_view name, std::string fallback) {
    source::Window result;
    result.name = std::move(fallback);
    if (const auto *value = rt::find_setting(s, name))
        window_value(result, *value, name);
    window_parameters(result, s, std::string(name));
    window_tuple(result, s, std::string(name));
    return result;
}
} // namespace mir_librosa_native::detail
