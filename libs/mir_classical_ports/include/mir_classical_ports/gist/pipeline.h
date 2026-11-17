// SPDX-License-Identifier: GPL-3.0-or-later
// Local Gist PCM composition; source Gist.cpp d6a921b3, Adam Stark (2013).
#pragma once
#include <mir_classical_ports/gist/OnsetDetectionFunction.h>
#include <mir_classical_ports/gist/CoreFrequencyDomainFeatures.h>
#include <mir_classical_ports/gist/CoreTimeDomainFeatures.h>
#include <mir_classical_ports/gist/WindowFunctions.h>
#include <mir_classical_ports/gist/Yin.h>
#include <mir_reference_ports/native_fourier_backend.h>
#include <span>
#include <memory>
namespace mir_classical_ports::gist {
// Original Gist default backend is KISS Float32 for BOTH public template types.
// No implicit framing: each call is a complete caller-provided audio frame.
template<class T> class Pipeline {
public:
    // Borrowed provider must outlive this pipeline and all frame-size changes.
    // Plans own their processing resources; resize asks this provider for a new plan.
    Pipeline(int frame_size,int sample_rate,const mir_fourier::NativeFourierBackendFactory&,WindowType=HanningWindow);
    Pipeline(int,int,const mir_fourier::NativeFourierBackendFactory&&,WindowType=HanningWindow)=delete;
    bool process(std::span<const T>);
    void setAudioFrameSize(int);
    void setSamplingFrequency(int);
    // Gist has no reset. This explicit adapter reconstructs analytical history.
    void reconstruct();
    int getAudioFrameSize() const noexcept {return size_;}
    int getSamplingFrequency() const noexcept {return sample_rate_;}
    const std::vector<T>& getMagnitudeSpectrum() const noexcept {return magnitude_;}
    const std::vector<T>& real() const noexcept {return real_;}
    const std::vector<T>& imaginary() const noexcept {return imaginary_;}
    T rootMeanSquare() {return time_.rootMeanSquare(pcm_);}
    T peakEnergy() {return time_.peakEnergy(pcm_);}
    T zeroCrossingRate() {return time_.zeroCrossingRate(pcm_);}
    T spectralCentroid() {return frequency_.spectralCentroid(magnitude_);}
    T spectralCrest() {return frequency_.spectralCrest(magnitude_);}
    T spectralFlatness() {return frequency_.spectralFlatness(magnitude_);}
    T spectralRolloff() {return frequency_.spectralRolloff(magnitude_);}
    T spectralKurtosis() {return frequency_.spectralKurtosis(magnitude_);}
    T energyDifference() {return onset_.energyDifference(pcm_);}
    T spectralDifference() {return onset_.spectralDifference(magnitude_);}
    T spectralDifferenceHWR() {return onset_.spectralDifferenceHWR(magnitude_);}
    T complexSpectralDifference() {return onset_.complexSpectralDifference(real_,imaginary_);}
    T highFrequencyContent() {return onset_.highFrequencyContent(magnitude_);}
    T pitch() {return yin_.pitchYin(pcm_);}
    Yin<T>& yin() noexcept {return yin_;}
private:
    void prepare(int);
    void unpack();
    int size_,sample_rate_;
    WindowType window_type_;
    const mir_fourier::NativeFourierBackendFactory* factory_;
    std::unique_ptr<mir_fourier::NativeFourierBackend> fft_;
    std::vector<T> pcm_,window_,real_,imaginary_,magnitude_;
    std::vector<float> fft_input_,fft_output_;
    OnsetDetectionFunction<T> onset_;
    CoreFrequencyDomainFeatures<T> frequency_;
    CoreTimeDomainFeatures<T> time_;
    Yin<T> yin_;
};
extern template class Pipeline<float>;
extern template class Pipeline<double>;
}
