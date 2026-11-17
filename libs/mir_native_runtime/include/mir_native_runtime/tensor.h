// SPDX-License-Identifier: MIT
#pragma once
#include <complex>
#include <cstddef>
#include <cstdint>
#include <variant>
#include <vector>
namespace mir_native_runtime {
// Dense native C-order layout; shape is explicit and never inferred from clocks.
// Empty shape denotes one scalar; any zero extent requires empty data. The
// execution boundary validates product/overflow and exact payload cardinality.
template<class T> struct DenseTensor {std::vector<std::size_t> shape;std::vector<T> data;};
using Float32Tensor=DenseTensor<float>;
using Float64Tensor=DenseTensor<double>;
using Complex32Tensor=DenseTensor<std::complex<float>>; // NumPy complex64
using Complex64Tensor=DenseTensor<std::complex<double>>; // NumPy complex128
using Int32Tensor=DenseTensor<std::int32_t>;
using Int64Tensor=DenseTensor<std::int64_t>;
// Logical bool uses byte storage, validated to exactly {0,1}; no numeric cast.
using BoolTensor=DenseTensor<std::uint8_t>;
struct BoolVector {std::vector<std::uint8_t> data;};
using None=std::monostate;
}
