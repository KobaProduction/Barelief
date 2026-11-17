// SPDX-License-Identifier: ISC
#pragma once
#include "config.h"
#include <algorithm>
#include <functional>
#include <type_traits>
namespace mir_librosa_native::detail {
struct Slices {
    std::vector<std::size_t> leading;
    std::size_t count = 1, rows = 1, columns = 0;
};
inline Slices slices(std::span<const std::size_t> shape, std::size_t trailing) {
    if (shape.size() < trailing)
        throw rt::SourceError("ParameterError", "Source input has too few axes");
    Slices result;
    result.leading.assign(shape.begin(), shape.end() - static_cast<std::ptrdiff_t>(trailing));
    for (auto extent : result.leading)
        result.count *= extent;
    result.columns = shape.back();
    if (trailing == 2)
        result.rows = shape[shape.size() - 2];
    return result;
}
template <class T>
source::Matrix<T> matrix_slice(const rt::DenseTensor<T> &input, const Slices &layout, std::size_t index) {
    source::Matrix<T> result(layout.rows, std::vector<T>(layout.columns));
    for (std::size_t row = 0; row < layout.rows; ++row)
        std::copy_n(input.data.begin() + static_cast<std::ptrdiff_t>((index * layout.rows + row) * layout.columns),
                    layout.columns, result[row].begin());
    return result;
}
template <class T>
std::span<const T> audio_slice(const rt::DenseTensor<T> &input, const Slices &layout, std::size_t index) {
    return std::span<const T>(input.data).subspan(index * layout.columns, layout.columns);
}
template <class T> rt::Output vector_output(std::string name, std::vector<T> data) {
    const auto count = data.size();
    return {std::move(name), rt::DenseTensor<T>{{count}, std::move(data)}, {}};
}
template <class T> rt::Output matrix_output(std::string name, const source::Matrix<T> &rows) {
    rt::DenseTensor<T> value{{rows.size(), rows.empty() ? 0 : rows[0].size()}, {}};
    for (const auto &row : rows)
        value.data.insert(value.data.end(), row.begin(), row.end());
    return {std::move(name), std::move(value), {}};
}
inline rt::Output matrix_output(std::string name, const source::FeatureMatrix &matrix) {
    return std::visit([&](const auto &rows) { return matrix_output(name, rows); }, matrix);
}
template <class T> rt::Output shaped_output(std::string name, std::vector<std::size_t> shape, bool zero_fill = false) {
    rt::DenseTensor<T> value{std::move(shape), {}};
    if (zero_fill) {
        std::size_t count = 1;
        for (auto n : value.shape)
            count *= n;
        value.data.resize(count);
    }
    return {std::move(name), std::move(value), {}};
}
inline void append(rt::Value &destination, const rt::Value &source) {
    std::visit(
        [&](auto &tensor) {
            using Tensor = std::decay_t<decltype(tensor)>;
            if constexpr (requires {
                              tensor.shape;
                              tensor.data;
                          }) {
                const auto *next = std::get_if<Tensor>(&source);
                if (!next || tensor.shape != next->shape)
                    throw std::logic_error("Source slice output shape/dtype changed");
                tensor.data.insert(tensor.data.end(), next->data.begin(), next->data.end());
            } else
                throw std::logic_error("Source slice output is not a native tensor");
        },
        destination);
}
inline void prepend(rt::Value &value, std::span<const std::size_t> leading) {
    std::visit(
        [&](auto &tensor) {
            if constexpr (requires {
                              tensor.shape;
                              tensor.data;
                          })
                tensor.shape.insert(tensor.shape.begin(), leading.begin(), leading.end());
            else
                throw std::logic_error("Source slice output is not a native tensor");
        },
        value);
}
inline void append_outputs(std::vector<rt::Output> &output, const std::vector<rt::Output> &current) {
    for (std::size_t k = 0; k < output.size(); ++k) {
        if (current[k].name != output[k].name)
            throw std::logic_error("Source slice output identity changed");
        append(output[k].value, current[k].value);
    }
}
template <class Function> std::vector<rt::Output> map_slices(const Slices &layout, Function function) {
    std::vector<rt::Output> output;
    for (std::size_t index = 0; index < layout.count; ++index) {
        auto current = function(index);
        if (index == 0)
            output = std::move(current);
        else
            append_outputs(output, current);
    }
    for (auto &item : output)
        prepend(item.value, layout.leading);
    return output;
}
inline std::vector<std::size_t> output_shape(const Slices &layout, std::initializer_list<std::size_t> trailing) {
    auto result = layout.leading;
    result.insert(result.end(), trailing.begin(), trailing.end());
    return result;
}
template <class T>
inline constexpr bool complex_value = std::is_same_v<T, std::complex<float>> || std::is_same_v<T, std::complex<double>>;
template <class T>
std::vector<rt::Output> real(std::string_view, const rt::Settings &, const source::FourierService &,
                             const dsp_kernels::ResamplerBackendFactory *, const rt::DenseTensor<T> &);
template <class T> std::vector<rt::Output> complex_hpss(const rt::Settings &, const rt::DenseTensor<std::complex<T>> &);
std::string input_name(std::string_view, const rt::Settings &);
rt::MethodDescription description(std::string_view, const rt::Settings &);
} // namespace mir_librosa_native::detail
