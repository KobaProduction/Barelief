// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from NNLSBase.cpp, Matthias Mauch and QMUL, 2008-2010.
#include "mir_chordino_ports/spectral_stages.h"
#include <cmath>
#include <numbers>
namespace mir_chordino_ports {
namespace {
std::vector<float> magnitudes(const SparseLogKernel& kernel,std::span<const float> spectrum) {
    std::vector<float> result(kernel.block_size/2);
    for (std::size_t i=0;i<result.size();++i) {
        result[i]=std::sqrt(spectrum[2*i]*spectrum[2*i]+spectrum[2*i+1]*spectrum[2*i+1]);
        if (result[i]>kernel.block_size*1.0) result[i]=kernel.block_size;
    }
    return result;
}
void apply_rollon(std::vector<float>& magnitude,float rollon) {
    float energy=0,cumulative=0;
    if (!(rollon>0)) return;
    for (float value:magnitude) energy+=std::pow(value,2);
    for (std::size_t i=2;i<magnitude.size();++i) {
        cumulative+=std::pow(magnitude[i],2);
        if (cumulative<energy*rollon/100) magnitude[i-2]=0;
        else break;
    }
}
void update_local(std::array<float,3>& local,std::span<const float> spectrum,int tone) {
    float ratio=0.997;
    for (int i=0;i<3;++i) {local[i]*=ratio;local[i]+=spectrum[tone+i]*(1-ratio);}
}
float tuning_angle(const std::array<float,3>& values,const TuningState& state) {
    float real=0,imaginary=0;
    for (int i=0;i<3;++i) {
        real+=values[i]*state.cosines[i];
        imaginary+=values[i]*state.sines[i];
    }
    return std::atan2(imaginary,real)/(2*std::numbers::pi);
}
}
std::vector<float> log_spectrum(const SparseLogKernel& kernel,std::span<const float> spectrum,float rollon) {
    auto magnitude=magnitudes(kernel,spectrum);
    // Source maxmag is measured before rollon modifies the bins.
    float maximum=-10000;
    for (float value:magnitude) if (maximum<value) maximum=value;
    apply_rollon(magnitude,rollon);
    if (maximum<kernel.block_size*2.0/16384.0) std::fill(magnitude.begin(),magnitude.end(),0);
    std::vector<float> result(log_bins,0);
    for (std::size_t i=0;i<kernel.weights.size();++i)
        result[kernel.note_bins[i]]+=magnitude[kernel.fft_bins[i]]*kernel.weights[i];
    return result;
}
TuningState::TuningState() {
    for (int i=0;i<3;++i) {
        sines[i]=std::sin(2*std::numbers::pi*(i*1.0/3));
        cosines[i]=std::cos(2*std::numbers::pi*(i*1.0/3));
    }
}
void TuningState::reset() {frames=0;mean.fill(0);local.fill(0);}
float TuningState::push(std::span<const float> spectrum) {
    ++frames;
    float reciprocal=1.0/frames;
    for (int i=0;i<3;++i) mean[i]*=float(frames-1)*reciprocal;
    for (int tone=0;tone<std::round(log_bins*0.62/3)*3+1;tone+=3) {
        for (int i=0;i<3;++i) mean[i]+=spectrum[tone+i]*reciprocal;
        update_local(local,spectrum,tone);
    }
    return tuning_angle(local,*this);
}
float TuningState::global() const {return tuning_angle(mean,*this);}
float TuningState::global_hz() const {
    float real=0,imaginary=0;
    for (int i=0;i<3;++i) {real+=mean[i]*cosines[i];imaginary+=mean[i]*sines[i];}
    return 440*std::pow(2,std::atan2(imaginary,real)/(24*std::numbers::pi));
}
}
