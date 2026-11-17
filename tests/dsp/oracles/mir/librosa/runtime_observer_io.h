// SPDX-License-Identifier: MIT
#pragma once
#include "native_observer.h"
#include <mir_native_runtime/settings.h>
#include <mir_native_runtime/execution.h>
#include <type_traits>
namespace mir_d_runtime_observer {
namespace rt = mir_native_runtime;
struct Invocation {
    std::string kind, prefix;
    rt::Settings settings;
    std::vector<rt::NamedValue> inputs;
};
template <class T> std::vector<T> list(std::string value) {
    for (char &c : value)
        if (c == '[' || c == ']' || c == ',')
            c = ' ';
    std::istringstream stream(value);
    std::vector<T> result;
    T item;
    while (stream >> item)
        result.push_back(item);
    if (!stream.eof())
        throw std::runtime_error("invalid setting vector");
    return result;
}
inline std::optional<rt::Value> numeric_setting(std::string_view dtype, const std::string &value) {
    if (dtype == "float64")
        return std::stod(value);
    if (dtype == "float32")
        return std::stof(value);
    if (dtype == "int64")
        return static_cast<std::int64_t>(std::stoll(value));
    if (dtype == "int32")
        return static_cast<std::int32_t>(std::stol(value));
    return {};
}
template <class T> rt::Value complex_setting(const std::string &value) {
    const auto pairs = list<T>(value);
    if (pairs.size() % 2)
        throw std::runtime_error("complex setting requires component pairs");
    std::vector<std::complex<T>> out;
    for (std::size_t k = 0; k < pairs.size(); k += 2)
        out.emplace_back(pairs[k], pairs[k + 1]);
    return out;
}
inline std::optional<rt::Value> real_vector_setting(std::string_view dtype, const std::string &value) {
    if (dtype == "float32_vector")
        return list<float>(value);
    if (dtype == "float64_vector")
        return list<double>(value);
    if (dtype == "int64_vector")
        return list<std::int64_t>(value);
    return {};
}
inline std::optional<rt::Value> vector_setting(std::string_view dtype, const std::string &value) {
    if (dtype == "complex64_vector")
        return complex_setting<float>(value);
    if (dtype == "complex128_vector")
        return complex_setting<double>(value);
    if (dtype == "int32_vector")
        return list<std::int32_t>(value);
    if (dtype == "bool_vector") {
        const auto values = list<int>(value);
        return rt::BoolVector{{values.begin(), values.end()}};
    }
    return real_vector_setting(dtype, value);
}
inline rt::Value setting(std::string_view dtype, const std::string &value) {
    if (const auto number = numeric_setting(dtype, value))
        return *number;
    if (dtype == "bool")
        return value == "true";
    if (dtype == "None")
        return rt::None{};
    if (dtype == "utf8")
        return value;
    if (const auto vector = vector_setting(dtype, value))
        return *vector;
    throw std::runtime_error("unknown setting dtype");
}
template <class T> rt::Value real_input(const mir_d_observer::Tensor &tensor) {
    return rt::DenseTensor<T>{tensor.shape, mir_observer::read_vector<T>(tensor.path)};
}
template <class T> rt::Value complex_input(const mir_d_observer::Tensor &tensor, const std::string &imaginary) {
    const auto real = mir_observer::read_vector<T>(tensor.path), imag = mir_observer::read_vector<T>(imaginary);
    if (real.size() != imag.size())
        throw std::runtime_error("complex component lengths differ");
    std::vector<std::complex<T>> values;
    values.reserve(real.size());
    for (std::size_t k = 0; k < real.size(); ++k)
        values.emplace_back(real[k], imag[k]);
    return rt::DenseTensor<std::complex<T>>{tensor.shape, std::move(values)};
}
inline rt::Value tensor_input(const mir_d_observer::Tensor &tensor, int &i, int argc, char **argv) {
    if (tensor.dtype == "float32-le")
        return real_input<float>(tensor);
    if (tensor.dtype == "float64-le")
        return real_input<double>(tensor);
    if (tensor.dtype == "int64-le")
        return real_input<std::int64_t>(tensor);
    if (i >= argc)
        throw std::runtime_error("missing complex imaginary component path");
    const std::string imaginary = argv[i++];
    if (tensor.dtype == "complex64")
        return complex_input<float>(tensor, imaginary);
    if (tensor.dtype == "complex128")
        return complex_input<double>(tensor, imaginary);
    throw std::runtime_error("unknown input tensor dtype");
}
inline void invocation_argument(Invocation &result, const std::string &flag, const std::string &name, int &i, int argc,
                                char **argv) {
    if (flag == "--setting") {
        if (i + 1 >= argc)
            throw std::runtime_error("missing setting dtype/value");
        const std::string dtype = argv[i++], value = argv[i++];
        result.settings.emplace(name, setting(dtype, value));
    } else if (flag == "--setting-tensor") {
        const auto tensor = mir_d_observer::parse_tensor(i, argc, argv);
        result.settings.emplace(name, tensor_input(tensor, i, argc, argv));
    } else if (flag == "--input") {
        const auto tensor = mir_d_observer::parse_tensor(i, argc, argv);
        result.inputs.push_back({name, tensor_input(tensor, i, argc, argv)});
    } else
        throw std::runtime_error("unknown runtime observer argument");
}
inline Invocation invocation(int argc, char **argv) {
    if (argc < 3)
        throw std::runtime_error("kind and output prefix required");
    Invocation result;
    result.kind = argv[1];
    result.prefix = argv[2];
    for (int i = 3; i < argc;) {
        const std::string flag = argv[i++];
        if (i >= argc)
            throw std::runtime_error("missing argument name");
        const std::string name = argv[i++];
        invocation_argument(result, flag, name, i, argc, argv);
    }
    return result;
}
inline void type(std::ofstream &inventory, const std::string &name, const char *dtype,
                 std::span<const std::size_t> shape) {
    inventory << name << " " << dtype << " " << shape.size();
    for (auto extent : shape)
        inventory << " " << extent;
    inventory << '\n';
}
template <class T>
void tensor(mir_observer_v2::Writer &writer, std::ofstream &inventory, const std::string &prefix,
            const std::string &name, const rt::DenseTensor<T> &value) {
    const char *dtype = mir_observer_v2::Dtype<T>::name;
    if constexpr (std::is_same_v<T, std::uint8_t>)
        dtype = "bool";
    writer.write(name, value.data);
    mir_d_observer::shape(prefix, name, value.shape, dtype);
    type(inventory, name, dtype, value.shape);
}
template <class T>
void tensor(mir_observer_v2::Writer &writer, std::ofstream &inventory, const std::string &prefix,
            const std::string &name, const rt::DenseTensor<std::complex<T>> &value) {
    std::vector<T> real, imag;
    real.reserve(value.data.size());
    imag.reserve(value.data.size());
    for (auto sample : value.data) {
        real.push_back(sample.real());
        imag.push_back(sample.imag());
    }
    writer.write(name + "_real", real);
    writer.write(name + "_imag", imag);
    mir_d_observer::shape(prefix, name + "_real", value.shape, mir_observer_v2::Dtype<T>::name);
    mir_d_observer::shape(prefix, name + "_imag", value.shape, mir_observer_v2::Dtype<T>::name);
    type(inventory, name, std::is_same_v<T, float> ? "complex64" : "complex128", value.shape);
}
template <class T>
void emit(mir_observer_v2::Writer &writer, std::ofstream &inventory, const std::string &prefix, const std::string &name,
          const T &value) {
    if constexpr (requires {
                      value.shape;
                      value.data;
                  })
        tensor(writer, inventory, prefix, name, value);
    else if constexpr (std::is_arithmetic_v<T>) {
        writer.write(name, value);
        if constexpr (std::is_same_v<T, bool>)
            type(inventory, name, "bool", {});
        else
            type(inventory, name, mir_observer_v2::Dtype<T>::name, {});
    } else if constexpr (std::is_same_v<T, rt::Utf8Vector>) {
        writer.write(name, value);
        const std::size_t extents[]{value.size()};
        type(inventory, name, "utf8", extents);
    } else
        throw std::runtime_error("unsupported D output layout");
}
inline void outputs(const std::string &prefix, const std::vector<rt::Output> &values) {
    mir_observer_v2::Writer writer(prefix);
    std::ofstream inventory(prefix + ".native_types");
    for (const auto &output : values)
        std::visit([&](const auto &value) { emit(writer, inventory, prefix, output.name, value); }, output.value);
    writer.finish();
    inventory.flush();
    if (!inventory)
        throw std::runtime_error("native type inventory write failed");
}
inline int status(const std::string &prefix, const rt::Error &error) {
    std::ofstream file(prefix + ".status");
    file << static_cast<int>(error.code) << " " << error.source_class << '\n' << error.message << '\n';
    if (!file)
        throw std::runtime_error("status write failed");
    return error.code == rt::Code::Ok ? 0 : (error.code == rt::Code::SourceRejected ? 20 : 1);
}
} // namespace mir_d_runtime_observer
