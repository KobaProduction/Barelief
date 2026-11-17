// SPDX-License-Identifier: MIT
#pragma once
// Test-only configuration and rectangular layout bridge to F's typed transport.
#include <complex>
#include <variant>
#include <typed_observer_io.h>
#include <typed_observer_writer.h>
#include <algorithm>
#include <map>
#include <optional>
#include <sstream>
#include <span>
#include <string>
namespace mir_d_observer {
struct Tensor {
    std::string path, dtype;
    std::vector<std::size_t> shape;
};
struct Arguments {
    std::string method, prefix;
    std::map<std::string, std::string> settings;
    std::map<std::string, Tensor> inputs;
    double number(const std::string &key, double fallback) const {
        const auto found = settings.find(key);
        return found == settings.end() ? fallback : std::stod(found->second);
    }
    std::string text(const std::string &key, std::string fallback) const {
        const auto found = settings.find(key);
        return found == settings.end() ? fallback : found->second;
    }
    bool boolean(const std::string &key, bool fallback) const {
        return text(key, fallback ? "true" : "false") == "true";
    }
};
inline Tensor parse_tensor(int &i, int argc, char **argv) {
    if (i + 2 >= argc)
        throw std::runtime_error("truncated tensor argument");
    Tensor result;
    result.dtype = argv[i++];
    const auto rank = std::stoul(argv[i++]);
    if (rank > 8 || i + static_cast<int>(rank) >= argc)
        throw std::runtime_error("invalid tensor rank");
    for (std::size_t n = 0; n < rank; ++n)
        result.shape.push_back(std::stoull(argv[i++]));
    result.path = argv[i++];
    return result;
}
inline void argument(Arguments &result, const std::string &flag, const std::string &name, int &i, int argc,
                     char **argv) {
    if (flag == "--setting" && i < argc)
        result.settings.emplace(name, argv[i++]);
    else if (flag == "--tensor")
        result.inputs.emplace(name, parse_tensor(i, argc, argv));
    else
        throw std::runtime_error("unknown observer argument");
}
inline Arguments arguments(int argc, char **argv) {
    if (argc < 3)
        throw std::runtime_error("method and output prefix required");
    Arguments result;
    result.method = argv[1];
    result.prefix = argv[2];
    for (int i = 3; i < argc;) {
        const std::string flag = argv[i++];
        if (i >= argc)
            throw std::runtime_error("truncated named argument");
        const std::string name = argv[i++];
        argument(result, flag, name, i, argc, argv);
    }
    return result;
}
template <class T> std::vector<T> vector(const Arguments &a, const std::string &name) {
    const auto &tensor = a.inputs.at(name);
    if (tensor.dtype != mir_observer_v2::Dtype<T>::name || tensor.shape.size() != 1)
        throw std::runtime_error("vector dtype/rank mismatch");
    auto values = mir_observer::read_vector<T>(tensor.path);
    if (values.size() != tensor.shape[0])
        throw std::runtime_error("vector extent mismatch");
    return values;
}
template <class T> std::vector<std::vector<T>> matrix(const Arguments &a, const std::string &name) {
    const auto &tensor = a.inputs.at(name);
    if (tensor.dtype != mir_observer_v2::Dtype<T>::name || tensor.shape.size() != 2)
        throw std::runtime_error("matrix dtype/rank mismatch");
    const auto flat = mir_observer::read_vector<T>(tensor.path);
    if (tensor.shape[0] * tensor.shape[1] != flat.size())
        throw std::runtime_error("matrix extents mismatch");
    std::vector<std::vector<T>> result(tensor.shape[0], std::vector<T>(tensor.shape[1]));
    for (std::size_t k = 0; k < result.size(); ++k)
        std::copy_n(flat.begin() + static_cast<std::ptrdiff_t>(k * tensor.shape[1]), tensor.shape[1],
                    result[k].begin());
    return result;
}
inline void shape(const std::string &prefix, const std::string &name, std::span<const std::size_t> extents,
                  const char *dtype) {
    std::ofstream stream(prefix + "." + name + ".layout");
    stream << dtype << " " << extents.size();
    for (auto extent : extents)
        stream << " " << extent;
    stream << '\n';
    if (!stream)
        throw std::runtime_error("layout write failure");
}
template <class T>
void matrix(mir_observer_v2::Writer &writer, const std::string &prefix, const std::string &name,
            const std::vector<std::vector<T>> &rows) {
    const auto columns = rows.empty() ? 0 : rows[0].size();
    std::vector<T> flat;
    for (const auto &row : rows) {
        if (row.size() != columns)
            throw std::runtime_error("ragged native matrix");
        flat.insert(flat.end(), row.begin(), row.end());
    }
    writer.write(name, flat);
    const std::size_t extents[]{rows.size(), columns};
    shape(prefix, name, extents, mir_observer_v2::Dtype<T>::name);
}
template <class T>
void matrix(mir_observer_v2::Writer &writer, const std::string &prefix, const std::string &name,
            const std::vector<std::vector<std::complex<T>>> &values) {
    std::vector<std::vector<T>> real(values.size()), imag(values.size());
    for (std::size_t k = 0; k < values.size(); ++k)
        for (auto value : values[k]) {
            real[k].push_back(value.real());
            imag[k].push_back(value.imag());
        }
    matrix(writer, prefix, name + "_real", real);
    matrix(writer, prefix, name + "_imag", imag);
}
template<class... T> void matrix(mir_observer_v2::Writer &writer, const std::string &prefix, const std::string &name,
                   const std::variant<T...> &values) {
    std::visit([&](const auto &rows) { matrix(writer, prefix, name, rows); }, values);
}
inline void boolean_vector(mir_observer_v2::Writer &writer, const std::string &prefix, const std::string &name,
                           const std::vector<std::uint8_t> &values) {
    writer.write(name, values);
    const std::size_t extents[]{values.size()};
    shape(prefix, name, extents, "bool");
}
} // namespace mir_d_observer
