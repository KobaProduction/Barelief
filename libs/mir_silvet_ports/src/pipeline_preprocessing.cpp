// SPDX-License-Identifier: GPL-2.0-or-later
// Native source decomposition of Cannam/Benetos Silvet, pin830d348f.
#include "mir_silvet_ports/pipeline.h"
#include "Instruments.h"
#include "MedianFilter.h"
#include "EM.h"
#include "LiveInstruments.h"
#include "FlattenDynamics.h"
#include "cq/cq/CQSpectrogram.h"
#include "cq/src/dsp/Resampler.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>
namespace mir_silvet_ports {
using namespace std;
using namespace cq;
using RealTime=mir_source_time::SourceRealTime;
static constexpr int processingSampleRate=44100,binsPerSemitoneLive=1,binsPerSemitoneNormal=5;
static constexpr int minInputSampleRate=100,maxInputSampleRate=192000;
bool Pipeline::next_selected_column(int spacing) {
    int latent=m_cq->getLatency()/m_cq->getColumnHop();
    if (m_columnCount<latent) {++m_columnCount;return false;}
    int previous=(m_columnCount-1)*m_cq->getColumnHop(),sample=m_columnCount*m_cq->getColumnHop();
    bool selected=sample/spacing!=previous/spacing;++m_columnCount;return selected;
}
void Pipeline::map_frequency_axis(const vector<double>& input,vector<double>& output) const {
    int bps=m_mode==LiveMode?binsPerSemitoneLive:binsPerSemitoneNormal;
    if (m_mode==HighQualityMode) {
        for (int j=0;j<int(output.size());++j) {int index=int(input.size())-j-11*bps;output[j]=input[index];}
    } else {
        for (int j=0;j<bps;++j) output[j]=0.0;
        for (int j=bps;j<int(output.size());++j) {int index=int(input.size())-j+bps-1;output[j]=input[index];}
    }
}
vector<double> Pipeline::preprocess_column(const vector<double>& input,const InstrumentPack& pack) {
    vector<double> output(pack.templateHeight);map_frequency_axis(input,output);
    int bps=m_mode==LiveMode?binsPerSemitoneLive:binsPerSemitoneNormal;
    auto noise=MedianFilter<double>::filter(8*bps,output);
    for (int j=0;j<pack.templateHeight;++j) noise[j]=std::min(output[j],noise[j]);
    noise=MedianFilter<double>::filter(8*bps,noise);
    for (int j=0;j<pack.templateHeight;++j) output[j]=std::max(output[j]-noise[j],0.0);
    return output;
}
bool Pipeline::live_candidate(const vector<double>& pitches,int note) const {
    if (m_mode!=LiveMode || m_current.find(note)!=m_current.end()) return true;
    return !(note==0 || note+1==getPack(m_instrument).templateNoteCount || pitches[note]<pitches[note-1] || pitches[note]<pitches[note+1]);
}
Pipeline::PitchCandidates Pipeline::pitch_candidates(const vector<double>& pitches) const {
    PitchCandidates result;const auto& pack=getPack(m_instrument);
    for (int j=0;j<pack.templateNoteCount;++j) {
        double strength=pitches[j];
        if (strength<pack.levelThreshold || !live_candidate(pitches,j)) continue;
        result.insert(PitchCandidates::value_type(strength,j));
    }
    return result;
}
pair<map<int,double>,map<int,int>> Pipeline::strongest_pitches(const PitchCandidates& candidates,const vector<int>& shifts) const {
    map<int,double> active;map<int,int> activeShifts;
    auto position=candidates.end();int shiftCount=getShiftCount();
    while (int(active.size())<getPack(m_instrument).maxPolyphony && position!=candidates.begin()) {
        --position;double strength=position->first;int note=position->second;
        active[note]=strength;
        if (shiftCount>1) activeShifts[note]=shifts.empty()?0:shifts[note];
    }
    return {active,activeShifts};
}

Pipeline::Grid Pipeline::preProcess(const Grid& input) {
    int spacing=processingSampleRate/m_colsPerSec;
    assert(spacing*m_colsPerSec==processingSampleRate);
    Grid output;const auto& pack=getPack(m_instrument);
    for (const auto& column:input) if (next_selected_column(spacing)) output.push_back(preprocess_column(column,pack));
    return output;
}

void Pipeline::postProcess(const vector<double>& pitches,const vector<int>& shifts) {
    auto candidates=pitch_candidates(pitches);auto active=strongest_pitches(candidates,shifts);
    m_pianoRoll.push_back(active.first);
    if (getShiftCount()>1) m_pianoRollShifts.push_back(active.second);
}

int
Pipeline::getShiftCount() const
{
    bool wantShifts = (m_mode == HighQualityMode) && m_fineTuning;
    int shiftCount = 1;
    if (wantShifts) {
        const InstrumentPack &pack(getPack(m_instrument));
        shiftCount = pack.templateMaxShift * 2 + 1;
    }
    return shiftCount;
}

}
