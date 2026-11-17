// SPDX-License-Identifier: GPL-2.0-or-later
// Decomposed from chromamethods.cpp, Matthias Mauch/QMUL, 2008-2010.
#include "mir_chordino_ports/chord_stages.h"
#include "chord_tables.h"
#include <cmath>
#include <sstream>
#include <stdexcept>
namespace mir_chordino_ports {
namespace {
std::vector<ChordTemplate> defaults(float harte) {
    std::vector<ChordTemplate> result;
    int offset=harte==1.0?18:0;
    for (int type=0;type<18;++type)
        result.push_back({detail::chord_suffixes[offset+type],
            {detail::chord_profiles+24*type,detail::chord_profiles+24*(type+1)}});
    return result;
}
std::vector<std::string> tokenize(const std::string& line) {
    std::vector<std::string> result;
    std::string token;
    for (char c:line) {
        if (c==',' || c==';' || c==' ' || c=='=') {
            if (!token.empty()) {result.push_back(token);token.clear();}
            if (c=='=') result.emplace_back("=");
        } else token+=c;
    }
    if (!token.empty()) result.push_back(token);
    return result;
}
float dictionary_number(const std::string& token) {
    std::istringstream input(token);float value=0;input>>std::noskipws>>value;
    if (!input || !input.eof()) throw std::invalid_argument("invalid chord dictionary number");
    return value;
}
ChordTemplate parse_line(const std::string& line) {
    auto tokens=tokenize(line);
    if (tokens.empty()) throw std::invalid_argument("empty chord dictionary definition");
    ChordTemplate result;
    std::size_t first=tokens[0]=="="?1:2;
    if (first==2) result.suffix=tokens[0];
    for (std::size_t i=first;i<tokens.size();++i) {
        result.profile.push_back(dictionary_number(tokens[i]));
    }
    // Source indexes each definition at24 fixed columns: malformed width is undefined upstream.
    if (result.profile.size()!=24) throw std::invalid_argument("chord dictionary needs24 profile columns");
    return result;
}
std::string slash(const ChordTemplate& chord,int root,float harte) {
    std::string result;
    for (int semitone=1;semitone<12;++semitone)
        if (chord.profile[semitone]>0.99) result=detail::bass_names[harte==0.0?root:12][semitone];
    return result;
}
void bass_profile(ChordDictionary& out,const ChordTemplate& chord,int root,std::vector<int>& notes) {
    for (int note=0;note<12;++note) {
        int relative=(note-root+12)%12;
        float value=0;
        if (chord.profile[relative]==1) {value=1;notes.push_back(45+(note+12)%12);}
        else if (chord.profile[relative+12]==1) value=0.5;
        out.profiles.push_back(value);
    }
}
void treble_profile(ChordDictionary& out,const ChordTemplate& chord,int root,std::vector<int>& notes) {
    for (int note=0;note<12;++note) {
        float value=chord.profile[(note-root+12)%12+12];
        out.profiles.push_back(value);
        if (value>0) notes.push_back(45+(note+12+6)%12-6+24);
    }
}
void transpose(ChordDictionary& out,const ChordTemplate& chord,int root,float harte) {
    auto inversion=slash(chord,root,harte);
    std::vector<int> notes;
    if (inversion.empty()) notes.push_back(45+(root+12)%12);
    bass_profile(out,chord,root,notes);
    treble_profile(out,chord,root,notes);
    out.labels.push_back(std::string(detail::root_names[root])+chord.suffix+
                         (inversion.empty()?"":"/"+inversion));
    out.notes.push_back(std::move(notes));
}
void normalize(ChordDictionary& out,float boost) {
    for (std::size_t chord=0;chord<out.labels.size();++chord) {
        float standard=0,exponent=2.0;
        for (int note=0;note<24;++note) standard+=std::pow(std::abs(out.profiles[24*chord+note]),exponent)/24;
        standard=std::pow(standard,1.0f/exponent);
        if (chord+1==out.labels.size()) standard/=(1+boost);
        for (int note=0;note<24;++note) out.profiles[24*chord+note]/=standard;
    }
}
}
std::vector<ChordTemplate> parse_chord_dictionary(const std::string& text) {
    std::vector<ChordTemplate> result;
    std::istringstream input(text);
    std::string line;
    while (std::getline(input,line)) if (!line.empty() && line[0]!='#') result.push_back(parse_line(line));
    return result;
}
ChordDictionary make_chord_dictionary(float boost,float harte,std::span<const ChordTemplate> custom) {
    auto fallback=defaults(harte);
    auto templates=custom.empty()?std::span<const ChordTemplate>(fallback):custom;
    ChordDictionary result;
    for (const auto& chord:templates) for (int root=0;root<12;++root) transpose(result,chord,root,harte);
    result.labels.emplace_back("N");result.notes.emplace_back();
    result.profiles.insert(result.profiles.end(),12,0.5f);result.profiles.insert(result.profiles.end(),12,1.0f);
    normalize(result,boost);
    return result;
}
}
