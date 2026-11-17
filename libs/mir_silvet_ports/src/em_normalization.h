// SPDX-License-Identifier: GPL-2.0-or-later
// bqvec scalar Float32 operations retained in source order; no external runtime.
#pragma once
#include <cmath>
#include <span>
#include <vector>
namespace mir_silvet_ports::em_detail {
inline float sum(std::span<const float> values) {
    float result=0;
    for (float value:values) result+=value;
    return result;
}
inline void normalize(std::span<float> values) {
    double scale=1.0/sum(values);
    for (float& value:values) value*=scale;
}
inline void normalize_grid(std::vector<std::vector<float>>& grid,int columns) {
    std::vector<float> denominators(columns,0);
    for (const auto& row:grid) for (int j=0;j<columns;++j) denominators[j]+=row[j];
    for (auto& row:grid) for (int j=0;j<columns;++j) row[j]/=denominators[j];
}
inline void power(std::span<float> values,float exponent) {
    if (exponent!=1.0) for (float& value:values) value=std::pow(value,exponent);
}
}
