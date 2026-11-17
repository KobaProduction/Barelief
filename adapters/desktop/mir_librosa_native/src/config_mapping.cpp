// SPDX-License-Identifier: ISC
#include "config.h"
#include <algorithm>
namespace mir_librosa_native::detail {
namespace {
template <class T> source::FeatureMatrix mapping_tensor(const rt::DenseTensor<T> &tensor) {
    if (tensor.shape.size() > 2)
        throw rt::SourceError("ValueError", "Source convolve inputs must have equal dimensionality");
    const auto rows = tensor.shape.size() == 2 ? tensor.shape[0] : 1;
    const auto columns = tensor.shape.empty() ? 1 : tensor.shape.back();
    if (rows && columns > SIZE_MAX / rows)
        throw std::length_error("Mapping window shape overflow");
    if (rows * columns != tensor.data.size())
        throw rt::SourceError("ValueError", "Window shape/data length mismatch");
    source::Matrix<T> out(rows, std::vector<T>(columns));
    for (std::size_t r = 0; r < rows; ++r)
        std::copy_n(tensor.data.begin() + static_cast<std::ptrdiff_t>(r * columns), columns, out[r].begin());
    return out;
}
std::optional<source::FeatureMatrix> mapping_value(const rt::Value &value) {
    return std::visit(
        [](const auto &item) -> std::optional<source::FeatureMatrix> {
            using V = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<V, rt::None>)
                return {};
            else if constexpr (std::is_same_v<V, rt::Float32Vector> || std::is_same_v<V, rt::Float64Vector> ||
                               std::is_same_v<V, rt::Complex32Vector> || std::is_same_v<V, rt::Complex64Vector>)
                return source::Matrix<typename V::value_type>{item};
            else if constexpr (std::is_same_v<V, rt::Float32Tensor> || std::is_same_v<V, rt::Float64Tensor> ||
                               std::is_same_v<V, rt::Complex32Tensor> || std::is_same_v<V, rt::Complex64Tensor>)
                return mapping_tensor(item);
            else if constexpr (std::is_same_v<V, float> || std::is_same_v<V, double>)
                return source::Matrix<V>{{item}};
            else
                throw rt::SourceError("TypeError", "CQ mapping window requires a declared IEEE real/complex form");
        },
        value);
}
} // namespace
std::optional<source::FeatureMatrix> mapping_window(const rt::Settings &settings) {
    const auto *value = rt::find_setting(settings, "window");
    return value ? mapping_value(*value) : std::optional<source::FeatureMatrix>{};
}
} // namespace mir_librosa_native::detail
