// SPDX-License-Identifier: GPL-2.0-or-later
// Decomposed from NNLSChroma.cpp and Chordino.cpp, Mauch/QMUL, 2008-2010.
#include "mir_chordino_ports/spectral_stages.h"
#include "mir_nnls_math/nnls.h"
#include "chord_tables.h"
#include <algorithm>
#include <cmath>
namespace mir_chordino_ports {
namespace {
std::vector<float> direct_semitones(std::span<const float> spectrum) {
    std::vector<float> result(semitones,0);
    int output=0;
    for (int note=3;note<log_bins-1;note+=3) {
        float value=0;
        for (int offset=-1;offset<2;++offset) value+=spectrum[note+offset]*(1-std::abs(offset*1.0/2));
        result[output++]=value;
    }
    return result;
}
std::vector<int> significant_notes(std::span<const float> spectrum) {
    std::vector<int> result;
    int index=0;
    for (int note=3;note<log_bins-1;note+=3) {
        float value=0;
        for (int offset=-1;offset<2;++offset) value+=spectrum[note+offset];
        if (value>0) result.push_back(index);
        ++index;
    }
    return result;
}
std::vector<float> transcribe(std::span<const float> spectrum,std::span<const float> dictionary) {
    auto indices=significant_notes(spectrum);
    std::vector<float> active_dictionary(log_bins*indices.size()),result(semitones,0);
    for (std::size_t note=0;note<indices.size();++note)
        for (int bin=0;bin<log_bins;++bin) active_dictionary[note*log_bins+bin]=1.0*dictionary[indices[note]*log_bins+bin];
    auto fit=mir_nnls_math::solve_nnls(active_dictionary,log_bins,static_cast<int>(indices.size()),spectrum);
    for (std::size_t note=0;note<indices.size();++note) result[indices[note]]=fit.activation[note];
    return result;
}
float chroma_norm(std::span<const float> values,int mode) {
    if (mode==1) return *std::max_element(values.begin(),values.end());
    float result=0;
    if (mode==2) for (float value:values) result+=value;
    if (mode==3) {for (float value:values) result+=std::pow(value,2);result=std::sqrt(result);}
    return result;
}
void project_chroma(ChromaFrame& result) {
    for (int note=0;note<semitones;++note) {
        result.treble[note%12]+=result.semitone[note]*detail::treblewindow[note];
        result.bass[note%12]+=result.semitone[note]*detail::basswindow[note];
    }
}
void divide_positive(std::vector<float>& values,float denominator) {
    if (denominator>0) for (float& value:values) value/=denominator;
}
void normalize(ChromaFrame& frame,float mode) {
    if (!(mode>0)) return;
    float treble=chroma_norm(frame.treble,static_cast<int>(mode));
    float bass=chroma_norm(frame.bass,static_cast<int>(mode));
    float both=int(mode)==1?std::max(treble,bass):chroma_norm(frame.both,static_cast<int>(mode));
    divide_positive(frame.treble,treble);divide_positive(frame.bass,bass);divide_positive(frame.both,both);
}
}
ChromaFrame infer_chroma(std::span<const float> spectrum,std::span<const float> dictionary,const ChromaSettings& settings) {
    ChromaFrame result;
    result.semitone.assign(semitones,0);result.treble.assign(12,0);result.bass.assign(12,0);
    bool positive=std::any_of(spectrum.begin(),spectrum.end(),[](float value){return value>0;});
    if (positive) result.semitone=settings.use_nnls==0?direct_semitones(spectrum):transcribe(spectrum,dictionary);
    project_chroma(result);
    result.both=result.bass;
    result.both.insert(result.both.end(),result.treble.begin(),result.treble.end());
    normalize(result,settings.normalization);
    return result;
}
}
