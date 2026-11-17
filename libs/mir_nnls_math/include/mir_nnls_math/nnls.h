// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <span>
#include <vector>
namespace mir_nnls_math {
// Lawson/Hanson active-set NNLS, Float32 arithmetic and original tie order.
struct NnlsResult {std::vector<float> activation,dual;float residual=0;int mode=1;};
// Source-compatible cold in-place entry: preserves column-major leading dimension,
// A/B/X/W/ZZ/INDEX mutations, mode/residual and return code. No work arrays escape.
int solve_in_place(float* a,int leading_dimension,int rows,int columns,float* b,float* x,
                   float* residual,float* dual,float* workspace,int* index,int* mode);
NnlsResult solve_nnls(std::span<const float> column_major,int rows,int columns,std::span<const float> target);
}
