/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */

/*
  Silvet

  A Vamp plugin for note transcription.
  Centre for Digital Music, Queen Mary University of London.
    
  This program is free software; you can redistribute it and/or
  modify it under the terms of the GNU General Public License as
  published by the Free Software Foundation; either version 2 of the
  License, or (at your option) any later version.  See the file
  COPYING included with this distribution for more information.
*/

#ifndef SILVET_H
#define SILVET_H

#include <mir_source_time/source_feature.h>
#include <mir_reference_ports/native_fourier_service.h>
#include <map>

#include <vector>
#include <string>
#include <set>

#include <memory>

namespace mir_silvet_ports {

#ifndef MAX_EM_THREADS
#define MAX_EM_THREADS 8
#endif

using std::string;
using std::vector;
using std::set;
using std::map;

namespace cq {class Resampler; class CQSpectrogram; class CQParameters;}
class EM;
class InstrumentPack;
template<class T> class MedianFilter;
using cq::Resampler;
using cq::CQSpectrogram;
class FlattenDynamics;

class Pipeline
{
public:
    using Feature=mir_source_time::SourceFeature;
    using FeatureList=std::vector<Feature>;
    using FeatureSet=mir_source_time::SourceFeatureSet;
    Pipeline(float inputSampleRate,std::shared_ptr<const mir_fourier::NativeFourierService>);
    ~Pipeline();
    Pipeline(const Pipeline&)=delete;
    Pipeline& operator=(const Pipeline&)=delete;
    void setParameter(std::string identifier,float value);
    float getParameter(std::string identifier) const;
    std::vector<std::string> instrument_names() const;
    int source_column_hop() const;
    bool initialise(size_t channels, size_t stepSize, size_t blockSize);
    void reset();

    FeatureSet process(const float *const *inputBuffers,
                       mir_source_time::SourceRealTime timestamp);

    FeatureSet getRemainingFeatures();

    enum ProcessingMode {
        LiveMode = 0,
        HighQualityMode = 1,
    };

private:
    float m_inputSampleRate;
    std::shared_ptr<const mir_fourier::NativeFourierService> m_fourier;
    const std::vector<InstrumentPack> m_instruments;
    const std::vector<InstrumentPack> m_liveInstruments;

    const InstrumentPack& getPack(int instrument) const;
    
    Resampler *m_resampler;
    FlattenDynamics *m_flattener;
    CQSpectrogram *m_cq;

    ProcessingMode m_mode;
    
    bool m_fineTuning;
    int m_instrument;
    int m_colsPerSec;

    typedef vector<vector<double> > Grid;

    vector<MedianFilter<double> *> m_postFilter;
    vector<map<int, double> > m_pianoRoll;
    vector<map<int, int> > m_pianoRollShifts;
    map<mir_source_time::SourceRealTime, float> m_inputGains;
    set<int> m_current;

    Grid preProcess(const Grid &);

    std::pair<vector<double>, vector<int> > applyEM(const InstrumentPack &pack,
                                                    const vector<double> &column);
    
    void postProcess(const vector<double> &pitches,
                     const vector<int> &bestShifts); // -> piano roll column

    struct FeatureChunk {
        FeatureList notes;
        FeatureList onsets;
        FeatureList onOffsets;
    };

    int getShiftCount() const;
    
    FeatureChunk noteTrack(); // notes, on/offsets

    void emitNoteAndOffset(int start, int end, int note,
                           FeatureList &noteFeatures,
                           FeatureList &onOffsetFeatures);

    void emitOnset(int start, int note,
                  FeatureList &onOffsetFeatures);

    mir_source_time::SourceRealTime getColumnTimestamp(int column);
    
    Feature makeNoteFeature(int start, int end, int note, int shift, double strength);
    Feature makeOnsetFeature(int start, int note, int shift, double strength);
    Feature makeOffsetFeature(int col, int note, int shift);

    int getVelocityFor(double strength, int column);
    
    float getInputGainAt(mir_source_time::SourceRealTime t);

    void insertTemplateFeatures(FeatureSet &);
    
    void transcribe(const Grid &, FeatureSet &);

    string getChromaName(int n) const;
    string getNoteName(int n, int shift) const;
    float getNoteFrequency(int n, int shift) const;

    int m_blockSize;
    int m_columnCount;
    int m_resampledCount;
    mir_source_time::SourceRealTime m_startTime;
    bool m_haveStartTime;

    const int m_notesOutputNo=0;
    const int m_onsetsOutputNo=1;
    const int m_onOffsetsOutputNo=2;
    const int m_fcqOutputNo=3;
    const int m_pitchOutputNo=4;
    const int m_templateOutputNo=6;
    const int m_chromaOutputNo=5;
    cq::CQParameters cqt_parameters() const;
    void reset_post_filters();
    void reset_history();
    void begin_input(mir_source_time::SourceRealTime,FeatureSet&);
    std::vector<double> flatten_frame(const float*,mir_source_time::SourceRealTime);
    bool resample_frame(std::vector<double>&);
    void append_events(FeatureSet&,const FeatureChunk&);
    bool next_selected_column(int spacing);
    std::vector<double> preprocess_column(const std::vector<double>&,const InstrumentPack&);
    void map_frequency_axis(const std::vector<double>&,std::vector<double>&) const;
    using PitchCandidates=std::multimap<double,int>;
    bool live_candidate(const std::vector<double>&,int note) const;
    PitchCandidates pitch_candidates(const std::vector<double>&) const;
    std::pair<std::map<int,double>,std::map<int,int>> strongest_pitches(const PitchCandidates&,const std::vector<int>&) const;
    using EmDistribution=std::pair<std::vector<double>,std::vector<int>>;
    using EmDistributions=std::vector<EmDistribution>;
    void publish_frequency_columns(Grid&,FeatureSet&);
    EmDistributions infer_columns(const Grid&);
    EmDistribution run_em(const InstrumentPack&,const std::vector<double>&,double sum);
    void publish_frequency_column(std::vector<double>&,int index,FeatureSet&);
    void publish_pitch_features(const std::vector<double>&,FeatureSet&);
    void finish_pitch_column(const std::vector<double>&,const std::vector<int>&,FeatureSet&);
    std::pair<std::vector<double>,std::vector<int>> collect_em_result(const InstrumentPack&,const EM&,double sum);
    int best_shift(const float* const*,int note,int shifts) const;
    int note_start(int end,int note) const;
    void confirm_note_start(int start,int note,FeatureChunk&);
    void track_note(int note,int width,int threshold,FeatureChunk&);
    void restart_note(int note,int start,int width,int threshold,FeatureChunk&);
    struct NotePart {int start,shift;double strength;};
    void split_note_part(NotePart&,int column,int note,int shift,FeatureList&,FeatureList&);
    void update_note_part(NotePart&,int column,int note,int threshold,FeatureList&,FeatureList&);
    void finish_note_part(const NotePart&,int start,int end,int note,int threshold,FeatureList&,FeatureList&);
};


cq::CQParameters make_source_cqt_parameters(Pipeline::ProcessingMode,std::shared_ptr<const mir_fourier::NativeFourierService>);

} // namespace mir_silvet_ports
#endif
