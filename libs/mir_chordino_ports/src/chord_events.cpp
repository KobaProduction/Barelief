// SPDX-License-Identifier: GPL-2.0-or-later
// Source event ordering/durations from Chordino.cpp, Matthias Mauch/QMUL.
#include "mir_chordino_ports/pipeline.h"
namespace mir_chordino_ports {
namespace {
void finish_notes(std::vector<Feature>& notes,SourceRealTime end,FeatureSet& output) {
    for (auto& note:notes) {note.duration=note.duration+end;output[1].push_back(note);}
}
std::vector<Feature> start_notes(std::span<const int> notes,SourceRealTime time) {
    std::vector<Feature> result;
    for (int note:notes) result.push_back({true,true,time,-time,{float(note)}, {}});
    return result;
}
void emit_change(FeatureSet& result,const DecodedChords& decoded,const ChordDictionary& dictionary,
                 const std::vector<Feature>& spectra) {
    std::vector<Feature> notes;
    int previous=static_cast<int>(dictionary.labels.size())-1;
    result[0].push_back({true,false,spectra[0].timestamp,{}, {},dictionary.labels[decoded.path[0]]});
    for (std::size_t frame=1;frame<decoded.path.size();++frame) {
        int chord=decoded.path[frame];
        if (chord==previous) continue;
        auto timestamp=spectra[frame].timestamp;
        result[0].push_back({true,false,timestamp,{}, {},dictionary.labels[chord]});
        previous=chord;finish_notes(notes,timestamp,result);
        notes=start_notes(dictionary.notes[chord],timestamp);
    }
    result[0].push_back({true,false,spectra.back().timestamp,{}, {},"N"});
    finish_notes(notes,spectra.back().timestamp,result);
}
}
FeatureSet Pipeline::chord_features() const {
    auto frames=chroma_frames(false);
    std::vector<std::vector<double>> observation;
    for (const auto& frame:frames) observation.push_back(chord_salience(frame.both,chords_));
    auto decoded=decode_chords(observation);
    FeatureSet result;
    emit_change(result,decoded,chords_,spectra_);
    for (std::size_t frame=0;frame<spectra_.size();++frame)
        result[3].push_back({true,false,spectra_[frame].timestamp,{}, {decoded.log_likelihood[frame]}, {}});
    for (std::size_t frame=0;frame<spectra_.size();++frame)
        result[2].push_back({true,false,spectra_[frame].timestamp,{}, {decoded.change[frame]}, {}});
    return result;
}
}
