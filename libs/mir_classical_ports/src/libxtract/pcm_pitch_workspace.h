// SPDX-License-Identifier: Zlib
#pragma once
#include <algorithm>
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract::detail {
inline int sample_rate(int n,const void* argv,double* result,double& sr) noexcept {
    if(n<1 || !argv)return zero_result(result,XTRACT_ARGUMENT_ERROR);
    sr=*static_cast<const double*>(argv);
    if(!std::isfinite(sr) || sr<0.)return zero_result(result,XTRACT_ARGUMENT_ERROR);
    if(sr==0.)sr=44100.;return XTRACT_SUCCESS;
}
inline double positive_peak(const double* data,int n) noexcept {
    double maximum=0.;for(int i=0;i<n;++i)if(data[i]>maximum)maximum=data[i];return maximum;
}
inline void peak_clip(std::vector<double>& input,double threshold) noexcept {
    for(auto& sample:input){if(sample>threshold)sample=threshold;else if(sample<-threshold)sample=-threshold;}
}
inline void center_clip(std::vector<double>& input,double threshold) noexcept {
    for(auto& sample:input){if(sample>threshold)sample-=threshold;else if(sample<-threshold)sample+=threshold;else sample=0.;}
}
inline double difference_error(const std::vector<double>& input,int m,int tau) noexcept {
    double error=0.;for(int n=1;n<m;++n)error=error+fabs(input[n]-input[n+tau]);return error;
}
inline int f0_from_clipped(const std::vector<double>& input,int m,double sr,double* result) noexcept {
    double first_error=difference_error(input,m,1);
    for(int tau=2;tau<m;++tau){double error=difference_error(input,m,tau);if(error<first_error){*result=sr/(tau+(error/first_error));return XTRACT_SUCCESS;}}
    *result=-0;return XTRACT_NO_RESULT;
}
inline int f0_with_workspace(const double* data,int n,const void* argv,double* result,std::vector<double>& input) {
    double sr=0.;int status=sample_rate(n,argv,result,sr);if(status)return status;
    input.resize(n);std::copy_n(data,n,input.data());double maximum=positive_peak(input.data(),n);
    peak_clip(input,XTRACT_F0_PEAK_CLIP*maximum);center_clip(input,XTRACT_F0_CENTRE_CLIP*maximum);
    return f0_from_clipped(input,n>>1,sr,result);
}
inline int mcleod_with_workspace(const double* data,int n,const void* argv,double* result,std::vector<double>& nsdf) {
    double sr=0.;int status=sample_rate(n,argv,result,sr);if(status)return status;
    int lags=mcleod_lags(n),best_tau=0;nsdf.resize(lags+1);mcleod_nsdf(data,n,lags,nsdf.data());
    if(!mcleod_pitch_peak(nsdf.data(),lags,&best_tau))return zero_result(result,XTRACT_NO_RESULT);
    double offset=0.,height=0.;mcleod_interpolate(nsdf.data(),best_tau,&offset,&height);
    *result=sr/(best_tau+offset);return XTRACT_SUCCESS;
}
}
