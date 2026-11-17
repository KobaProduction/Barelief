// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from NNLSChroma.cpp/chromamethods.cpp, Mauch/QMUL, 2008-2010.
#include "mir_chordino_ports/spectral_stages.h"
#include <cmath>
#include <numbers>
namespace mir_chordino_ports {
std::vector<float> make_whitening_window() {
    std::vector<float> result;
    append_whitening_window(result);
    return result;
}
void append_whitening_window(std::vector<float>& result) {
    float sum=0;
    for (int i=0;i<19;++i) {
        result.push_back(0.54-0.46*std::cos((2*std::numbers::pi*i)/18));
        sum+=0.54-0.46*std::cos((2*std::numbers::pi*i)/18);
    }
    for (int i=0;i<19;++i) result[i]=result[i]/sum;
}
namespace {
float convolution_point(std::span<const float> values,std::span<const float> kernel,int n) {
    float sum=0;
    for (int m=0;m<static_cast<int>(kernel.size());++m) sum+=values[n-m]*kernel[m];
    return sum;
}
}
std::vector<float> special_convolution(std::span<const float> values,std::span<const float> kernel) {
    std::vector<float> result(log_bins,0);
    int length=static_cast<int>(values.size()),count=static_cast<int>(kernel.size());
    for (int n=count-1;n<length;++n) {
        result[n-count/2]=convolution_point(values,kernel,n);
    }
    for (int n=0;n<count/2;++n) result[n]=result[count/2];
    for (int n=length;n<length+count/2;++n) result[n-count/2]=result[length-count/2-1];
    return result;
}
namespace {
std::vector<float> interpolate(std::span<const float> spectrum,float tuning) {
    int shift=std::floor(tuning*3);
    float fraction=tuning*3-shift;
    std::vector<float> result(log_bins,0);
    for (int k=2;k<log_bins-3;++k)
        result[k]=spectrum[k+shift]*(1-fraction)+spectrum[k+shift+1]*fraction;
    return result;
}
std::vector<float> variance(std::span<const float> spectrum,std::span<const float> mean,
                            std::span<const float> window) {
    std::vector<float> result(log_bins);
    for (int i=0;i<log_bins;++i) result[i]=(spectrum[i]-mean[i])*(spectrum[i]-mean[i]);
    return special_convolution(result,window);
}
}
std::vector<float> tune_and_whiten(std::span<const float> spectrum,float tuning,float whitening,
                                  std::span<const float> window) {
    auto result=interpolate(spectrum,tuning);
    auto mean=special_convolution(result,window);
    auto stddev=variance(result,mean,window);
    for (int i=0;i<log_bins;++i) {
        stddev[i]=std::sqrt(stddev[i]);
        if (stddev[i]>0) result[i]=result[i]-mean[i]>0 ?
            (result[i]-mean[i])/std::pow(stddev[i],whitening) : 0;
    }
    return result;
}
}
