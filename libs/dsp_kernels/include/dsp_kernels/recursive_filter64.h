// SPDX-License-Identifier: MIT
#pragma once
#include <span>
#include <vector>
namespace dsp_kernels {
// Prepared generic direct-I filter with Double coefficients and internal state.
// Explicit raw IEEE route; Float32 I/O narrows only the externally written sample,
// retaining its unrounded Double output in history. No hidden framing or reset.
class PreparedRecursiveFilter64 {
public:
    bool prepare(std::span<const double> numerator,std::span<const double> denominator,double input_zero_threshold=0);
    static bool storage_bytes(std::size_t numerator_count,std::size_t denominator_count,std::size_t&) noexcept;
    std::size_t workspace_bytes() const noexcept;
    bool ready() const noexcept {return !state_.empty();}
    bool state_compatible(const PreparedRecursiveFilter64&) const noexcept;
    bool copy_state_from(const PreparedRecursiveFilter64&) noexcept;
    void reset() noexcept;
    bool process_ieee(double input,double& output) noexcept;
    bool process_ieee(std::span<const float>,std::span<float>) noexcept;
    std::span<const double> state() const noexcept {return state_;}
private:
    bool configure(std::span<const double>,std::span<const double>,double);
    std::vector<double> numerator_,denominator_,state_,pending_;
    double input_zero_threshold_=0;
};
}
