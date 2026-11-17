// SPDX-License-Identifier: GPL-2.0-or-later
// Rubber Band PercussiveAudioCurve/BinClassifier e4296ac8. Copyright 2007-2024 Particular Programs Ltd.
// Explicit owned histories/lifecycle Copyright 2026 Koba Production.
#include <mir_classical_ports/rubber_band/analysis.h>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace mir_classical_ports::rubber_band {
PercussiveAudioCurve::PercussiveAudioCurve(Parameters p):parameters_(p) {setFftSize(p.fftSize);}
void PercussiveAudioCurve::recalculate() {
    if(parameters_.sampleRate==0){last_bin_=0;return;}
    last_bin_=int((std::int64_t(16000)*parameters_.fftSize)/parameters_.sampleRate);
    if(last_bin_>parameters_.fftSize/2)last_bin_=parameters_.fftSize/2;
}
void PercussiveAudioCurve::setSampleRate(int value) {parameters_.sampleRate=value;recalculate();}
void PercussiveAudioCurve::setFftSize(int value) {
    if(value<0)throw std::invalid_argument("negative FFT size");
    parameters_.fftSize=value;previous_.resize(std::size_t(value)/2+1);recalculate();reset();
}
void PercussiveAudioCurve::reset() noexcept {std::fill(previous_.begin(),previous_.end(),0.);}
namespace {
template<class T> T sourceRatio(T magnitude,double previous,T threshold,T zero) noexcept {
    if(previous>zero)return magnitude/previous;return magnitude>zero?threshold:T{};
}
}
template<class T> T PercussiveAudioCurve::process(const T* mag,T threshold,T zero) {
    int count=0,nonzero=0;
    for(int n=1;n<=last_bin_;++n) {
        T v=sourceRatio(mag[n],previous_[n],threshold,zero);
        if(v>=threshold)++count;if(mag[n]>zero)++nonzero;
    }
    for(int n=0;n<=last_bin_;++n)previous_[n]=mag[n];
    return nonzero==0?T{}:T(count)/T(nonzero);
}
float PercussiveAudioCurve::processFloat(const float* mag,int) {return process(mag,powf(10.f,.15f),powf(10.f,-8));}
double PercussiveAudioCurve::processDouble(const double* mag,int) {return process(mag,pow(10.,.15),pow(10.,-8));}
template<class T> BasicBinClassifier<T>::BasicBinClassifier(Parameters p):parameters_(p),vertical_(p.verticalFilterLength) {
    if(p.binCount<0 || p.horizontalFilterLength<0 || p.verticalFilterLength<0 || p.horizontalFilterLag<0 || (p.binCount>0 && (!p.horizontalFilterLength || !p.verticalFilterLength)))
        throw std::invalid_argument("invalid classifier geometry");
    horizontal_.assign(p.binCount,MovingMedian<T>(p.horizontalFilterLength));
    hf_.resize(p.binCount);vf_.resize(p.binCount);lag_.assign(p.horizontalFilterLag,std::vector<T>(p.binCount));
}
template<class T> void BasicBinClassifier<T>::reset() {
    for(auto& frame:lag_)std::fill(frame.begin(),frame.end(),T{});
    for(auto& filter:horizontal_)filter.reset();lag_head_=0;
}
template<class T> void BasicBinClassifier<T>::filter(const T* mag) {
    for(int i=0;i<parameters_.binCount;++i){horizontal_[i].push(mag[i]);hf_[i]=horizontal_[i].get();}
    std::copy_n(mag,parameters_.binCount,vf_.begin());vertical_.filter(vf_);
    if(!lag_.empty()){vf_.swap(lag_[lag_head_]);lag_head_=(lag_head_+1)%lag_.size();}
}
template<class T> typename BasicBinClassifier<T>::Classification BasicBinClassifier<T>::classify_bin(std::size_t i) const noexcept {
    T eps=1.e-7;
    if(T(hf_[i])/(T(vf_[i])+eps)>parameters_.harmonicThreshold)return Classification::Harmonic;
    if(T(vf_[i])/(T(hf_[i])+eps)>parameters_.percussiveThreshold)return Classification::Percussive;
    return Classification::Residual;
}
template<class T> void BasicBinClassifier<T>::classify(const T* mag,Classification* result) {
    filter(mag);for(int i=0;i<parameters_.binCount;++i)result[i]=classify_bin(i);
}
template class BasicBinClassifier<float>;
template class BasicBinClassifier<double>;
}
