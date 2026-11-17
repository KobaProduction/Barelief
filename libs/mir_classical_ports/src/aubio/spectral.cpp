// SPDX-License-Identifier: GPL-3.0-or-later
// aubio spectral/tss.c/statistics.c @ad5cf975, Paul Brossier 2003-2009.
#include <mir_classical_ports/aubio/spectral.h>
#include "native_internal.h"
namespace mir_classical_ports::aubio {
bool spectral_statistic(SpectralStatistic method,std::span<const float> mag,float& result) noexcept {
    if(mag.empty())return false;
    detail::cvec_t spectrum;spectrum.length=unsigned(mag.size());spectrum.norm=const_cast<float*>(mag.data());detail::fvec_t output(1,&result);
    using Fn=void(*)(detail::aubio_specdesc_t*,const detail::cvec_t*,detail::fvec_t*);
    static constexpr Fn functions[]={detail::aubio_specdesc_centroid,detail::aubio_specdesc_spread,detail::aubio_specdesc_skewness,
        detail::aubio_specdesc_kurtosis,detail::aubio_specdesc_slope,detail::aubio_specdesc_decrease,detail::aubio_specdesc_rolloff};
    auto index=std::size_t(method);if(index>=std::size(functions))return false;
    functions[index](nullptr,&spectrum,&output);return true;
}
TransientSteadySeparation::TransientSteadySeparation(std::size_t frame,std::size_t hop):
    theta1_(frame/2+1),theta2_(frame/2+1),oft1_(frame/2+1),oft2_(frame/2+1) {
    factor_=TWO_PI*hop/(frame/2+1);set_threshold(.25f);
}
unsigned TransientSteadySeparation::set_threshold(float value) noexcept {threshold_=value;parameter_=threshold_*factor_;return 0;}
float TransientSteadySeparation::probability(float mag,float alpha,float beta) noexcept {
    unsigned test=mag==0.;float probability=test;
    test=mag>0.;probability+=alpha*test;test=probability>1. && mag>0.;probability+=beta*test;return probability;
}
void TransientSteadySeparation::advance(std::size_t i,float mag,float phase,float& tm,float& tp,float& sm,float& sp) noexcept {
    float dev=detail::aubio_unwrap2pi(phase-2.0*theta1_[i]+theta2_[i]);theta2_[i]=theta1_[i];theta1_[i]=phase;
    unsigned test=ABS(dev)>parameter_*oft1_[i];tm=mag*test;tp=phase*test;
    test=ABS(dev)<parameter_*oft2_[i];sm=mag*test;sp=phase*test;
    oft1_[i]=probability(tm,alpha_,beta_);oft2_[i]=probability(sm,alpha_,beta_);
}
bool TransientSteadySeparation::process(std::span<const float> mag,std::span<const float> phase,
    std::span<float> tm,std::span<float> tp,std::span<float> sm,std::span<float> sp) noexcept {
    auto n=theta1_.size();if(mag.size()!=n || phase.size()!=n || tm.size()!=n || tp.size()!=n || sm.size()!=n || sp.size()!=n)return false;
    for(std::size_t i=0;i<n;++i)advance(i,mag[i],phase[i],tm[i],tp[i],sm[i],sp[i]);return true;
}
bool TransientSteadySeparation::copy_state_from(const TransientSteadySeparation& other) noexcept {
    if(theta1_.size()!=other.theta1_.size() || factor_!=other.factor_)return false;
    threshold_=other.threshold_;alpha_=other.alpha_;beta_=other.beta_;parameter_=other.parameter_;
    std::copy(other.theta1_.begin(),other.theta1_.end(),theta1_.begin());std::copy(other.theta2_.begin(),other.theta2_.end(),theta2_.begin());
    std::copy(other.oft1_.begin(),other.oft1_.end(),oft1_.begin());std::copy(other.oft2_.begin(),other.oft2_.end(),oft2_.begin());return true;
}
void TransientSteadySeparation::reconstruct() noexcept {
    std::fill(theta1_.begin(),theta1_.end(),0.);std::fill(theta2_.begin(),theta2_.end(),0.);
    std::fill(oft1_.begin(),oft1_.end(),0.);std::fill(oft2_.begin(),oft2_.end(),0.);
}
}
