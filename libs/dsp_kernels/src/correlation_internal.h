#pragma once

#include <dsp_kernels/correlation.h>
#include <cfloat>

namespace dsp_kernels::detail {
// Reusing a Float32 prefix requires the same rounded square and addition
// whether the loop also carries the dot product or only extends that prefix.
#if defined(__GNUC__) && !defined(__clang__) && defined(__x86_64__) && defined(__SSE2__) && \
    !defined(__FMA__) && !defined(__FMA4__) && !defined(__FAST_MATH__) && \
    __GCC_IEC_559 >= 2 && __FINITE_MATH_ONLY__ == 0 && FLT_EVAL_METHOD == 0
inline constexpr bool exact_overlap_energy_prefix=true;
#else
inline constexpr bool exact_overlap_energy_prefix=false;
#endif

// Private interval calculation. The caller must discard the entire output on
// failure. Successful results retain the usual ascending lag indices.
bool overlap_energy_autocorrelation_prefix(std::span<const float>,std::size_t,
                                           std::span<float>,OverlapEnergyPolicy) noexcept;
}
