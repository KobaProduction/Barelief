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
int Pipeline::note_start(int end,int note) const {
    int start=end-1;
    while (start>=0 && m_pianoRoll[start].find(note)!=m_pianoRoll[start].end()) --start;
    return start+1;
}
void Pipeline::confirm_note_start(int start,int note,FeatureChunk& events) {
    m_current.insert(note);emitOnset(start,note,events.onsets);emitOnset(start,note,events.onOffsets);
}
void Pipeline::restart_note(int note,int start,int width,int threshold,FeatureChunk& events) {
    const auto& active=m_pianoRoll[width];
    if (width-start>=threshold*2 && active.find(note)->second>1.5*m_pianoRoll[width-1][note]) {
        m_current.erase(note);emitNoteAndOffset(start,width-1,note,events.notes,events.onOffsets);
        m_pianoRoll[width-1].erase(note);
    }
}
void Pipeline::track_note(int note,int width,int threshold,FeatureChunk& events) {
    int start=note_start(width,note),duration=width-start;
    if (duration<threshold) return;
    if (duration==threshold) confirm_note_start(start,note,events);
    const auto& active=m_pianoRoll[width];
    if (active.find(note)==active.end()) {m_current.erase(note);emitNoteAndOffset(start,width,note,events.notes,events.onOffsets);}
    else restart_note(note,start,width,threshold,events);
}
void Pipeline::split_note_part(NotePart& part,int column,int note,int shift,FeatureList& notes,FeatureList& events) {
    notes.push_back(makeNoteFeature(part.start,column,note,part.shift,part.strength));
    events.push_back(makeOffsetFeature(column,note,part.shift));part.start=column;part.shift=shift;
    events.push_back(makeOnsetFeature(column,note,part.shift,part.strength));part.strength=0;
}
void Pipeline::update_note_part(NotePart& part,int column,int note,int threshold,FeatureList& notes,FeatureList& events) {
    double strength=m_pianoRoll[column][note];int shift=0;
    if (getShiftCount()>1) {
        shift=m_pianoRollShifts[column][note];
        if (column==part.start) part.shift=shift;
        if (column>part.start+threshold && shift!=part.shift) split_note_part(part,column,note,shift,notes,events);
    }
    if (strength>part.strength) part.strength=strength;
}
void Pipeline::finish_note_part(const NotePart& part,int start,int end,int note,int threshold,FeatureList& notes,FeatureList& events) {
    if (end>=part.start+threshold) {
        notes.push_back(makeNoteFeature(part.start,end,note,part.shift,part.strength));events.push_back(makeOffsetFeature(end,note,part.shift));
    } else if (part.start>start) events.push_back(makeOffsetFeature(end,note,part.shift));
}

Pipeline::FeatureChunk Pipeline::noteTrack() {
    int width=int(m_pianoRoll.size())-1;
    double columnDuration=1.0/m_colsPerSec;int threshold=floor(0.1/columnDuration);
    if (threshold<1) threshold=1;
    FeatureChunk events;
    if (width<threshold+1) return events;
    auto latest=m_pianoRoll[width-1];
    for (const auto& item:latest) track_note(item.first,width,threshold,events);
    return events;
}

void Pipeline::emitNoteAndOffset(int start,int end,int note,FeatureList& notes,FeatureList& events) {
    NotePart part{start,0,0};int threshold=floor(0.05*m_colsPerSec);
    for (int i=start;i!=end;++i) update_note_part(part,i,note,threshold,notes,events);
    finish_note_part(part,start,end,note,threshold,notes,events);
}

void
Pipeline::emitOnset(int start, int note, FeatureList &onOffsetFeatures)
{
    int len = int(m_pianoRoll.size());

    double onsetStrength = 0;

    int shift = 0;
    if (getShiftCount() > 1) {
        shift = m_pianoRollShifts[start][note];
    }
    
    for (int i = start; i < len; ++i) {
        double strength = m_pianoRoll[i][note];
        if (strength > onsetStrength) {
            onsetStrength = strength;
        }
    }

    if (onsetStrength == 0) return;
    
    onOffsetFeatures.push_back(makeOnsetFeature(start,
                                                note,
                                                shift,
                                                onsetStrength));
}

}
