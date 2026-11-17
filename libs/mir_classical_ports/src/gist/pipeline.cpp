// SPDX-License-Identifier: GPL-3.0-or-later
// Gist.cpp @ d6a921b3, Copyright Adam Stark 2013. Local composition 2026 Koba Production.
#include <mir_classical_ports/gist/pipeline.h>
#include <algorithm>
#include <stdexcept>
namespace mir_classical_ports::gist {
template<class T> Pipeline<T>::Pipeline(int n,int fs,const mir_fourier::NativeFourierBackendFactory& factory,WindowType w):
    size_(n),sample_rate_(fs),window_type_(w),factory_(&factory),onset_(n),yin_(fs) {prepare(n);}
template<class T> void Pipeline<T>::prepare(int n) {
    if(n<1)throw std::invalid_argument("Gist frame size must be positive");
    auto plan=factory_->prepare_native({std::size_t(n),dsp_kernels::FourierBackendTransform::ComplexForward});
    if(!plan)throw std::invalid_argument("Gist complex FFT configuration rejected");
    size_=n;pcm_.resize(n);window_=WindowFunctions<T>::createWindow(n,window_type_);
    real_.resize(n);imaginary_.resize(n);magnitude_.resize(n/2);
    fft_input_.resize(2*std::size_t(n));fft_output_.resize(2*std::size_t(n));fft_=std::move(plan);
    onset_.setFrameSize(n);yin_.reserveFrameSize(n);
}
template<class T> void Pipeline<T>::setAudioFrameSize(int n) {prepare(n);}
template<class T> void Pipeline<T>::setSamplingFrequency(int fs) {sample_rate_=fs;yin_.setSamplingFrequency(fs);}
template<class T> void Pipeline<T>::reconstruct() {onset_.setFrameSize(size_);yin_.reconstruct();}
template<class T> void Pipeline<T>::unpack() {
    for(int i=0;i<size_;++i){real_[i]=T(fft_output_[2*i]);imaginary_[i]=T(fft_output_[2*i+1]);}
    for(int i=0;i<size_/2;++i)magnitude_[i]=sqrt(real_[i]*real_[i]+imaginary_[i]*imaginary_[i]);
}
template<class T> bool Pipeline<T>::process(std::span<const T> frame) {
    if(frame.size()!=pcm_.size())return false;
    std::copy(frame.begin(),frame.end(),pcm_.begin());
    for(int i=0;i<size_;++i){fft_input_[2*i]=float(double(pcm_[i]*window_[i]));fft_input_[2*i+1]=0;}
    if(!fft_->process_ieee(fft_input_,fft_output_))return false;
    unpack();return true;
}
template class Pipeline<float>;
template class Pipeline<double>;
}
