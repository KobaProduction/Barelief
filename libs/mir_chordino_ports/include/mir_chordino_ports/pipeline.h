// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mir_chordino_ports/spectral_stages.h"
#include "mir_chordino_ports/chord_stages.h"
#include "mir_source_time/source_real_time.h"
#include <map>
namespace mir_chordino_ports {
using SourceRealTime=mir_source_time::SourceRealTime;
struct Feature {
    bool has_timestamp=false,has_duration=false;
    SourceRealTime timestamp,duration;
    std::vector<float> values;
    std::string label;
};
using FeatureSet=std::map<int,std::vector<Feature>>;
enum class EntryPoint {NnlsChroma,Chordino,Tuning};
// Cold native processor. Retains all source history; not a prepared/noalloc operation.
class Pipeline {
public:
    Pipeline(float sample_rate,EntryPoint,const ChromaSettings& settings={});
    bool initialize(std::size_t channels,std::size_t step,std::size_t block,
                    std::span<const ChordTemplate> custom_dictionary={});
    void reset();
    void set_parameter(std::string_view name,float value) {mir_chordino_ports::set_parameter(settings_,name,value);}
    float get_parameter(std::string_view name) const {return mir_chordino_ports::get_parameter(settings_,name);}
    FeatureSet process(std::span<const float> interleaved_spectrum,SourceRealTime timestamp);
    FeatureSet remaining_features() const;
    TuningState tuning;
private:
    float sample_rate_;
    EntryPoint entry_;
    ChromaSettings settings_;
    SparseLogKernel kernel_;
    std::vector<float> dictionary_,window_;
    std::vector<Feature> spectra_;
    std::vector<float> local_tunings_;
    ChordDictionary chords_;
    std::size_t step_=0,block_=0;
    FeatureSet chroma_features() const;
    FeatureSet chord_features() const;
    FeatureSet tuning_features() const;
    std::vector<ChromaFrame> chroma_frames(bool normalize) const;
};
}
