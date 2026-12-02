#pragma once

#include <signal_contracts/frame.h>
#include <cstddef>
#include <optional>
#include <span>

namespace dsp_kernels {

enum class ArrayMath { Multiply, Add, Divide, Subtract };

struct ArrayMathOptions {
    ArrayMath operation=ArrayMath::Multiply;
    std::size_t lane_stride=0;
    std::size_t lane_count=0;
    std::size_t left_lane=0;
    std::size_t floor_reference_lane=0;
    std::optional<double> floor;
};

// Evaluate one column of lane-major operands. Each lane already has the
// desired shape, including any scalar or row broadcast made by the caller.
// The Float32 overload uses Float32 binary subtraction and division, and
// Float64 accumulation for sums and products. Division rejects either signed
// zero. Failure leaves the result unchanged.
signal_contracts::Status array_math_at(const ArrayMathOptions&,std::span<const float>,
    std::size_t column,double& result) noexcept;
signal_contracts::Status array_math_at(const ArrayMathOptions&,std::span<const double>,
    std::size_t column,double& result) noexcept;

// Evaluate a Float32 output prefix using the same lane layout and arithmetic.
// Operands and output must be disjoint. On failure only the completed prefix
// may be written. An empty output is a no-op.
signal_contracts::Status array_math_float32(const ArrayMathOptions&,std::span<const float> operands,
    std::span<float> output) noexcept;

}
