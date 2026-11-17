// SPDX-License-Identifier: MIT
#pragma once
#include <mir_libfmp_ports/chords.h>
#include <mir_native_runtime/settings.h>
#include <mir_native_runtime/execution.h>
#include <algorithm>
namespace mir_libfmp_native::detail {
namespace rt = mir_native_runtime;
using source_matrix = mir_libfmp_ports::Matrix;
inline const rt::Value &input(std::span<const rt::NamedValue> values, std::string_view name) {
    for (const auto &item : values)
        if (item.name == name)
            return item.value;
    throw rt::SourceError("TypeError", "Missing source input: " + std::string(name));
}
template <class Destination, class T> std::vector<std::vector<Destination>> matrix_as(const rt::DenseTensor<T> &value) {
    if (value.shape.size() != 2)
        throw rt::SourceError("ValueError", "Source matrix requires exactly two axes");
    std::vector<std::vector<Destination>> result(value.shape[0], std::vector<Destination>(value.shape[1]));
    for (std::size_t row = 0; row < result.size(); ++row)
        std::copy_n(value.data.begin() + static_cast<std::ptrdiff_t>(row * value.shape[1]), value.shape[1],
                    result[row].begin());
    return result;
}
inline source_matrix matrix(std::span<const rt::NamedValue> inputs, std::string_view name) {
    const auto &value = input(inputs, name);
    if (const auto *data = std::get_if<rt::Float32Tensor>(&value))
        return matrix_as<double>(*data);
    if (const auto *data = std::get_if<rt::Float64Tensor>(&value))
        return matrix_as<double>(*data);
    throw rt::SourceError("TypeError", "Source matrix requires Float32 or Float64");
}
inline mir_libfmp_ports::Matrix32 matrix32(std::span<const rt::NamedValue> inputs, std::string_view name) {
    return matrix_as<float>(std::get<rt::Float32Tensor>(input(inputs, name)));
}
inline void initial_shape(std::span<const std::size_t> shape) {
    if (shape.size() != 1 && !(shape.size() == 2 && shape[0] == 1))
        throw rt::SourceError("ValueError", "Source initial distribution requires vector or one-row broadcast");
}
inline std::vector<double> vector(std::span<const rt::NamedValue> inputs, std::string_view name) {
    const auto &value = input(inputs, name);
    if (const auto *data = std::get_if<rt::Float32Tensor>(&value)) {
        initial_shape(data->shape);
        return {data->data.begin(), data->data.end()};
    }
    const auto &data = std::get<rt::Float64Tensor>(value);
    initial_shape(data.shape);
    return data.data;
}
inline std::vector<float> vector32(std::span<const rt::NamedValue> inputs, std::string_view name) {
    const auto &data = std::get<rt::Float32Tensor>(input(inputs, name));
    initial_shape(data.shape);
    return data.data;
}
template <class T> rt::DenseTensor<T> tensor(const std::vector<std::vector<T>> &rows) {
    rt::DenseTensor<T> result{{rows.size(), rows.empty() ? 0 : rows[0].size()}, {}};
    for (const auto &row : rows)
        result.data.insert(result.data.end(), row.begin(), row.end());
    return result;
}
template <class T> rt::Output matrix_output(std::string name, const std::vector<std::vector<T>> &rows) {
    return {std::move(name), tensor(rows), {}};
}
inline std::string text(const rt::Settings &s, std::string_view name, std::string fallback) {
    if (!rt::find_setting(s, name))
        return fallback;
    const auto *value = rt::setting_if<std::string>(s, name);
    if (!value)
        throw rt::SourceError("TypeError", "Source option requires string: " + std::string(name));
    return *value;
}
inline bool boolean(const rt::Settings &s, std::string_view name, bool fallback) {
    if (!rt::find_setting(s, name))
        return fallback;
    const auto *value = rt::setting_if<bool>(s, name);
    if (!value)
        throw rt::SourceError("TypeError", "Source option requires bool: " + std::string(name));
    return *value;
}
inline double number(const rt::Settings &s, std::string_view name, double fallback) {
    const auto *value = rt::find_setting(s, name);
    if (!value)
        return fallback;
    if (const auto *boolean = std::get_if<bool>(value))
        return *boolean ? 1. : 0.;
    if (const auto *integer = std::get_if<std::uint32_t>(value))
        return *integer;
    if (!rt::scalar_as_double(*value, fallback))
        throw rt::SourceError("TypeError", "Source option requires numeric scalar: " + std::string(name));
    return fallback;
}
std::vector<rt::Output> compute(std::string_view, const rt::Settings &, std::span<const rt::NamedValue>);
rt::MethodDescription description(std::string_view, const rt::Settings &);
} // namespace mir_libfmp_native::detail
