// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from chromamethods.cpp, Matthias Mauch and QMUL, 2008-2010.
#include "mir_chordino_ports/spectral_stages.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <stdexcept>
namespace mir_chordino_ports {
namespace {
constexpr double pi=std::numbers::pi;
float cosine_pulse(float x,float centre,float width) {
    float reciprocal=1.0/width;
    if (std::abs(x-centre)<=0.5*width) return std::cos((x-centre)*2*pi*reciprocal)*.5+.5;
    return 0;
}
float pitch_pulse(float x,float centre) {
    float warped=-36*(std::log2(centre)-std::log2(x));
    float result=cosine_pulse(warped,0,2);
    float density=std::log(2.0)/36;
    return x>0 ? result/(density*x) : 0;
}
std::vector<float> pitch_frequencies() {
    std::vector<float> result;
    float reciprocal=1.0/bins_per_semitone;
    for (int note=20;note<105;++note)
        for (int bin=0;bin<bins_per_semitone;++bin)
            result.push_back(440*std::pow(2.0,0.083333333333*(note+reciprocal*bin-69)));
    result.push_back(440*std::pow(2.0,0.083333*(105-69)));
    return result;
}
std::vector<float> oversampled_frequencies(int fs,int block) {
    std::vector<float> result(80*block/2);
    for (std::size_t i=0;i<result.size();++i) result[i]=i*((fs*1.0/block)/80);
    return result;
}
std::vector<float> fft_activation(std::span<const float> frequencies,int fs,int block) {
    std::vector<float> result(160);
    float centre=fs*1.0/block;
    float width=fs*2.0/block;
    for (int i=0;i<160;++i) result[i]=cosine_pulse(frequencies[i],centre,width);
    return result;
}
float kernel_weight(int fft,float cq,float fft_width,std::span<const float> over,
                    std::span<const float> activation) {
    float result=0;
    for (int offset=0;offset<160;++offset)
        result+=pitch_pulse(over[80*fft-80+offset],cq)*activation[offset];
    return result;
}
void append_frequency(SparseLogKernel& out,int fft,float fft_frequency,float width,
                      std::span<const float> cq,std::span<const float> over,
                      std::span<const float> activation) {
    for (int note=0;note<log_bins;++note) {
        if (!(cq[note]*std::pow(2.0,0.084)+width>fft_frequency &&
              cq[note]*std::pow(2.0,-0.084*2)-width<fft_frequency)) continue;
        float weight=kernel_weight(fft,cq[note],width,over,activation);
        if (weight<=0) continue;
        out.weights.push_back(weight);
        out.fft_bins.push_back(fft);
        out.note_bins.push_back(note);
    }
}
}
namespace {
SparseLogKernel note_major(const SparseLogKernel& result) {
    std::vector<std::size_t> order(result.weights.size());
    for (std::size_t i=0;i<order.size();++i) order[i]=i;
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return result.note_bins[a]<result.note_bins[b];});
    SparseLogKernel sorted;sorted.block_size=result.block_size;
    for (auto i:order) {sorted.weights.push_back(result.weights[i]);sorted.fft_bins.push_back(result.fft_bins[i]);sorted.note_bins.push_back(result.note_bins[i]);}
    return sorted;
}
}
SparseLogKernel make_log_kernel(int fs,int block) {
    if (block<4 || block>std::numeric_limits<int>::max()/80)
        throw std::domain_error("NNLS source kernel oversampled lookup/integer product domain");
    SparseLogKernel result;
    result.block_size=block;
    auto over=oversampled_frequencies(fs,block);
    auto activation=fft_activation(over,fs,block);
    auto cq=pitch_frequencies();
    for (int fft=1;fft<block/2;++fft)
        append_frequency(result,fft,float(fft*(fs*1.0/block)),float(fs*2.0/block),cq,over,activation);
    return note_major(result);
}
std::vector<float> make_note_dictionary(float shape) {
    std::vector<float> result(log_bins*semitones,0);
    add_note_dictionary(result,shape);
    return result;
}
void add_note_dictionary(std::vector<float>& result,float shape) {
    for (int note=0;note<semitones;++note) {
        for (int harmonic=1;harmonic<=20;++harmonic) {
            float bin=((note+1)*bins_per_semitone+1)+bins_per_semitone*12*std::log2(harmonic);
            float amplitude=std::pow(shape,float(harmonic-1));
            for (int i=0;i<log_bins;++i)
                if (std::abs(i+1.0-bin)<2) result[i+log_bins*note]+=cosine_pulse(i+1.0,bin,3.0)*amplitude;
        }
    }
}
}
