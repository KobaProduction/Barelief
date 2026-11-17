// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <span>
#include <string>
#include <vector>
namespace mir_chordino_ports {
struct ChordTemplate {std::string suffix;std::vector<float> profile;};
struct ChordDictionary {
    std::vector<std::string> labels;
    std::vector<float> profiles;
    std::vector<std::vector<int>> notes;
};
// File/environment discovery belongs to adapters. Text is the exact chord.dict content.
std::vector<ChordTemplate> parse_chord_dictionary(const std::string&);
ChordDictionary make_chord_dictionary(float boost_no_chord,float harte_syntax,
                                    std::span<const ChordTemplate> custom={});
std::vector<double> chord_salience(std::span<const float> bass_treble,const ChordDictionary&);
struct DecodedChords {
    std::vector<int> path;
    std::vector<double> delta,scale;
    std::vector<float> change,log_likelihood;
};
DecodedChords decode_chords(const std::vector<std::vector<double>>& observation);
}
