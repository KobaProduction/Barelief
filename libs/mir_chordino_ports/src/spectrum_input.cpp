// SPDX-License-Identifier: MIT
// Decomposed from Vamp SDK2.10 PluginInputDomainAdapter/Window, pin67adfc2b.
// Double window+FFT, Float32 interleaved publication, ShiftTimestamp source default.
#include "mir_chordino_ports/spectrum_input.h"
#include <cmath>
#include <numbers>
#include <stdexcept>
namespace mir_chordino_ports {
SpectrumInput::SpectrumInput(float rate,std::size_t block,std::shared_ptr<const mir_fourier::NativeFourierService> service)
    :sample_rate_(rate),block_(block),window_(block,1.0),fourier_(std::move(service)) {
    if (block<2 || block%2 || !fourier_) throw std::invalid_argument("source frequency host requires even block>=2 and Fourier service");
    for (std::size_t i=0;i<block;++i) window_[i]*=0.50-0.50*std::cos((2*std::numbers::pi*i)/block)
        +0.0*std::cos((4*std::numbers::pi*i)/block)-0.0*std::cos((6*std::numbers::pi*i)/block);
}
std::vector<float> SpectrumInput::spectrum(std::span<const float> pcm) const {
    if (pcm.size()!=block_) throw std::invalid_argument("source frequency host PCM block shape");
    std::vector<double> frame(block_);
    for (std::size_t i=0;i<block_;++i) frame[(i+block_/2)%block_]=pcm[i]*window_[i];
    auto bins=fourier_->rfft(frame);
    std::vector<float> result(block_+2);
    for (std::size_t i=0;i<bins.size();++i) {result[2*i]=float(bins[i].real());result[2*i+1]=float(bins[i].imag());}
    return result;
}
mir_source_time::SourceRealTime SpectrumInput::timestamp(mir_source_time::SourceRealTime time) const {
    using Time=mir_source_time::SourceRealTime;
    auto rounded=sample_rate_>0?unsigned(std::round(sample_rate_)):1u;
    time=time+Time::from_frames(long(block_/2),unsigned(sample_rate_+0.5f));
    Time nsec(0,1);
    if (Time::to_frames(time,rounded)<Time::to_frames(time+nsec,rounded)) time=time+nsec;
    return time;
}
}
