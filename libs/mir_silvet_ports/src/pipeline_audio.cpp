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
void Pipeline::begin_input(RealTime timestamp,FeatureSet& output) {
    if (m_haveStartTime) return;
    m_startTime=timestamp;m_haveStartTime=true;insertTemplateFeatures(output);
}
vector<double> Pipeline::flatten_frame(const float* input,RealTime timestamp) {
    vector<float> flattened(m_blockSize);float gain=1.f;
    if(input)m_flattener->process({input,static_cast<std::size_t>(m_blockSize)},flattened,gain);
    m_inputGains[timestamp]=gain;
    vector<double> data;
    for (int i=0;i<m_blockSize;++i) {double value=flattened[i];data.push_back(value);}
    return data;
}
bool Pipeline::resample_frame(vector<double>& data) {
    if (!m_resampler) return true;
    data=m_resampler->process(data.data(),data.size());
    int had=m_resampledCount;m_resampledCount+=data.size();
    int latency=m_resampler->getLatency();
    if (had<latency) {
        int drop=latency-had;
        if (drop>=int(data.size())) return false;
        data=vector<double>(data.begin()+drop,data.end());
    }
    return true;
}
void Pipeline::append_events(FeatureSet& output,const FeatureChunk& events) {
    for (const auto& feature:events.notes) output[m_notesOutputNo].push_back(feature);
    for (const auto& feature:events.onsets) output[m_onsetsOutputNo].push_back(feature);
    for (const auto& feature:events.onOffsets) output[m_onOffsetsOutputNo].push_back(feature);
}

Pipeline::FeatureSet Pipeline::process(const float* const* input,RealTime timestamp) {
    FeatureSet output;begin_input(timestamp,output);
    auto data=flatten_frame(input[0],timestamp);
    if (!resample_frame(data)) return output;
    transcribe(m_cq->process(data),output);return output;
}

Pipeline::FeatureSet Pipeline::getRemainingFeatures() {
    auto cq=m_cq->getRemainingOutput();FeatureSet output;
    if (m_columnCount==0) insertTemplateFeatures(output);
    else {transcribe(cq,output);m_pianoRoll.push_back({});append_events(output,noteTrack());}
    return output;
}

void
Pipeline::insertTemplateFeatures(FeatureSet &fs)
{
    const InstrumentPack &pack = getPack(m_instrument);
    for (int i = 0; i < int(pack.templates.size()) * pack.templateNoteCount; ++i) {
        RealTime timestamp = RealTime::from_seconds(double(i) / m_colsPerSec);
        Feature f;
        char buffer[50];
        sprintf(buffer, "Note %d", i + 1);
        f.label = buffer;
        f.has_timestamp = true;
        f.timestamp = timestamp;
        f.values = pack.templates[i / pack.templateNoteCount]
            .data[i % pack.templateNoteCount];
        fs[m_templateOutputNo].push_back(f);
    }
}

}
