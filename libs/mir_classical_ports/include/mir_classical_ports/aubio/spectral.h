// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <span>
#include <vector>
#include <cstddef>
namespace mir_classical_ports::aubio {
enum class SpectralStatistic {Centroid,Spread,Skewness,Kurtosis,Slope,Decrease,Rolloff};
bool spectral_statistic(SpectralStatistic,std::span<const float>,float&) noexcept;
class TransientSteadySeparation {
public:
    TransientSteadySeparation(std::size_t frame,std::size_t hop);
    unsigned set_threshold(float) noexcept;
    unsigned set_alpha(float v) noexcept {alpha_=v;return 0;}
    unsigned set_beta(float v) noexcept {beta_=v;return 0;}
    bool process(std::span<const float> magnitude,std::span<const float> phase,
                 std::span<float> transient_magnitude,std::span<float> transient_phase,
                 std::span<float> steady_magnitude,std::span<float> steady_phase) noexcept;
    // Source has no reset. Explicit adapter restores history, preserving controls.
    void reconstruct() noexcept;
    std::size_t workspace_bytes() const noexcept {return (theta1_.capacity()+theta2_.capacity()+oft1_.capacity()+oft2_.capacity())*sizeof(float);}
    bool copy_state_from(const TransientSteadySeparation&) noexcept;
private:
    void advance(std::size_t,float,float,float&,float&,float&,float&) noexcept;
    static float probability(float,float,float) noexcept;
    float threshold_=.25f,alpha_=3,beta_=4,factor_=0,parameter_=0;
    std::vector<float> theta1_,theta2_,oft1_,oft2_;
};
}
