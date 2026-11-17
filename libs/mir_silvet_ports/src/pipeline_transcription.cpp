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
void Pipeline::publish_frequency_column(vector<double>& column,int index,FeatureSet& output) {
    const auto& pack=getPack(m_instrument);Feature feature;double rms=0.0;
    auto time=getColumnTimestamp(int(m_pianoRoll.size())-1+index);float gain=getInputGainAt(time);
    for (int j=0;j<pack.templateHeight;++j) {double value=column[j];rms+=value*value;feature.values.push_back(float(value));}
    rms=sqrt(rms/pack.templateHeight);
    if (rms/gain<0.01) column.clear();
    output[m_fcqOutputNo].push_back(feature);
}
void Pipeline::publish_pitch_features(const vector<double>& filtered,FeatureSet& output) {
    const auto& pack=getPack(m_instrument);Feature feature;
    float gain=getInputGainAt(getColumnTimestamp(int(m_pianoRoll.size())-1));
    for (double value:filtered) {float v=value;if (v<pack.levelThreshold) v=0.f;feature.values.push_back(v/gain);}
    output[m_pitchOutputNo].push_back(feature);feature.values.clear();feature.values.resize(12);
    for (int j=0;j<int(filtered.size());++j) feature.values[j%12]+=filtered[j]/gain;
    output[m_chromaOutputNo].push_back(feature);
}
void Pipeline::finish_pitch_column(const vector<double>& pitches,const vector<int>& shifts,FeatureSet& output) {
    vector<double> filtered;const auto& pack=getPack(m_instrument);
    for (int j=0;j<pack.templateNoteCount;++j) {m_postFilter[j]->push(pitches[j]);filtered.push_back(m_postFilter[j]->get());}
    publish_pitch_features(filtered,output);postProcess(filtered,shifts);append_events(output,noteTrack());
}
int Pipeline::best_shift(const float* const* shifts,int note,int count) const {
    int best=0;float maximum=0.0;
    for (int i=0;i<count;++i) {float value=shifts[i][note];if (i==0 || value>maximum) {maximum=value;best=i;}}
    return best;
}
pair<vector<double>,vector<int>> Pipeline::collect_em_result(const InstrumentPack& pack,const EM& em,double sum) {
    vector<double> pitches(pack.templateNoteCount,0.0);vector<int> shifts;
    const float* distribution=em.getPitchDistribution();const float* const* shiftDistribution=em.getShifts();
    int count=getShiftCount();
    for (int j=0;j<pack.templateNoteCount;++j) {pitches[j]=distribution[j]*sum;if (count>1) shifts.push_back(best_shift(shiftDistribution,j,count));}
    return {pitches,shifts};
}

void Pipeline::publish_frequency_columns(Grid& filtered,FeatureSet& output) {
    for (int i=0;i<int(filtered.size());++i) publish_frequency_column(filtered[i],i,output);
}
Pipeline::EmDistributions Pipeline::infer_columns(const Grid& filtered) {
    const auto& pack=getPack(m_instrument);EmDistributions result(filtered.size());
    for (int i=0;i<int(filtered.size());++i) result[i]=applyEM(pack,filtered.at(i));
    return result;
}
namespace {
pair<vector<double>,vector<int>> empty_distribution(const InstrumentPack& pack) {
    return {vector<double>(pack.templateNoteCount,0.0),vector<int>{}};
}
double column_sum(const InstrumentPack& pack,const vector<double>& column) {
    double sum=0.0;
    for (int j=0;j<pack.templateHeight;++j) sum+=column.at(j);
    return sum;
}
}
Pipeline::EmDistribution Pipeline::run_em(const InstrumentPack& pack,const vector<double>& column,double sum) {
    EM em(&pack,m_mode==HighQualityMode);em.setPitchSparsity(pack.pitchSparsity);em.setSourceSparsity(pack.sourceSparsity);
    int iterations=m_mode==HighQualityMode?20:10;
    for (int j=0;j<iterations;++j) em.iterate(column.data());
    return collect_em_result(pack,em,sum);
}

void Pipeline::transcribe(const Grid& cq,FeatureSet& output) {
    auto filtered=preProcess(cq);if (filtered.empty()) return;
    publish_frequency_columns(filtered,output);auto distributions=infer_columns(filtered);
    for (const auto& distribution:distributions) finish_pitch_column(distribution.first,distribution.second,output);
}

pair<vector<double>,vector<int>> Pipeline::applyEM(const InstrumentPack& pack,const vector<double>& column) {
    double threshold=1e-5;if (m_mode==LiveMode) threshold/=15;
    if (column.empty()) return empty_distribution(pack);
    double sum=column_sum(pack,column);
    if (sum<threshold) return empty_distribution(pack);
    return run_em(pack,column,sum);
}

}
