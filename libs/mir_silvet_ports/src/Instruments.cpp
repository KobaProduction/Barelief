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

#include "Instruments.h"

#include "model/templates.h"

#include <iostream>

namespace mir_silvet_ports {

using std::string;
using std::vector;
using std::cerr;
using std::endl;

InstrumentPack::InstrumentPack(int lowest, int highest,
                               std::string n, std::vector<Templates> tt) :
    templateNoteCount(SILVET_TEMPLATE_NOTE_COUNT),
    templateHeight(SILVET_TEMPLATE_HEIGHT),
    templateMaxShift(SILVET_TEMPLATE_MAX_SHIFT),
    templateSize(SILVET_TEMPLATE_SIZE),
    lowestNote(lowest),
    highestNote(highest),
    maxPolyphony(5),
    pitchSparsity(1.1),
    sourceSparsity(1.2),
    levelThreshold(5),
    name(n),
    templates(tt)
{
}

const char *simpleInstruments[] = {
    // Each instrument has two consecutive slots, one for the pack
    // name and one for the template to look up
    "Guitar", "guitar",
    "Violin", "violin",
    "Viola", "viola",
    "Cello", "cello",
    "Horn", "horn",
    "Flute", "flute",
    "Oboe", "oboe",
    "Clarinet", "clarinet",
    "Tenor Sax", "tenorsax",
    "Bassoon", "bassoon",
};

static bool
isBowedString(int i)
{
    string tname(simpleInstruments[i+1]);
    return tname == "violin"
	|| tname == "viola"
	|| tname == "cello"
	;
}

static bool
isWind(int i)
{
    string tname(simpleInstruments[i+1]);
    return tname == "horn"
	|| tname == "flute"
	|| tname == "oboe"
	|| tname == "clarinet"
	|| tname == "tenorsax"
	|| tname == "bassoon"
	;
}

static InstrumentPack::Templates copy_template(const silvet_template_t& source) {
    InstrumentPack::Templates target;target.lowestNote=source.lowest;target.highestNote=source.highest;
    target.data=vector<vector<float>>(SILVET_TEMPLATE_NOTE_COUNT,vector<float>(SILVET_TEMPLATE_SIZE,0.f));
    for (int j=0;j<SILVET_TEMPLATE_NOTE_COUNT;++j)
        for (int k=0;k<SILVET_TEMPLATE_SIZE;++k) target.data[j][k]=source.data[j][k];
    return target;
}

static InstrumentPack::Templates templatesFor(string name) {
    for (int i=0;i<SILVET_TEMPLATE_COUNT;++i) if (string(silvet_templates[i].name)==name) return copy_template(silvet_templates[i]);
    return InstrumentPack::Templates();
}

static bool 
isOK(InstrumentPack &d)
{
    if (d.name == "") {
	cerr << "ERROR: Silvet::InstrumentPack: Empty name in instrument definition" << endl;
	return false;
    }
    if (d.templates.empty()) {
	cerr << "ERROR: Silvet::InstrumentPack: Instrument definition \"" << d.name << "\" contains no templates!" << endl;
	return false;
    }
    for (int i = 0; i < int(d.templates.size()); ++i) {
	if (d.templates[i].data.empty()) {
	    cerr << "ERROR: Silvet::InstrumentPack: Instrument definition \"" << d.name << "\" contains one or more empty templates!" << endl;
	    return false;
	}
    }
    return true;
}

InstrumentPack InstrumentPack::configuredPack(string name,const vector<Templates>& templates,int lowest,int highest,int polyphony,float threshold) {
    InstrumentPack pack(lowest,highest,name,templates);pack.maxPolyphony=polyphony;pack.levelThreshold=threshold;return pack;
}
InstrumentPack InstrumentPack::pianoPack() {
    vector<Templates> templates;templates.push_back(templatesFor("piano1"));templates.push_back(templatesFor("piano2"));
    templates.push_back(templatesFor("piano3"));templates.push_back(templatesFor("pianorwc"));
    auto piano=configuredPack("Piano",templates,silvet_templates_lowest_note,silvet_templates_highest_note,6,5);
    piano.pitchSparsity=1.0;piano.sourceSparsity=1.0;return piano;
}
InstrumentPack InstrumentPack::simplePack(int index,const Templates& source) {
    vector<Templates> templates;templates.push_back(source);
    auto pack=configuredPack(simpleInstruments[index],templates,source.lowestNote,source.highestNote,5,6);
    if (isBowedString(index)) {pack.maxPolyphony=2;pack.levelThreshold=5;}
    if (isWind(index)) pack.maxPolyphony=2;
    return pack;
}
void InstrumentPack::appendSimplePacks(vector<InstrumentPack>& output,vector<Templates>& all,vector<Templates>& strings,vector<Templates>& winds) {
    for (int i=0;i<int(sizeof(simpleInstruments)/sizeof(simpleInstruments[0]));i+=2) {
        auto source=templatesFor(simpleInstruments[i+1]);all.push_back(source);auto pack=simplePack(i,source);
        if (isBowedString(i)) strings.push_back(source);
        if (isWind(i)) winds.push_back(source);
        if (isOK(pack)) output.push_back(pack);
    }
}
void InstrumentPack::appendCompoundPacks(vector<InstrumentPack>& output,const vector<Templates>& all,const vector<Templates>& strings,const vector<Templates>& winds) {
    auto combined=configuredPack("Multiple or unknown instruments",all,silvet_templates_lowest_note,silvet_templates_highest_note,5,6);
    if (isOK(combined)) output.insert(output.begin(),combined);
    auto quartet=configuredPack("String quartet",strings,silvet_templates_lowest_note,silvet_templates_highest_note,6,3);
    if (isOK(quartet)) output.push_back(quartet);
    auto wind=configuredPack("Wind ensemble",winds,silvet_templates_lowest_note,silvet_templates_highest_note,5,5);
    if (isOK(wind)) output.push_back(wind);
}

vector<InstrumentPack> InstrumentPack::listInstrumentPacks() {
    vector<InstrumentPack> result;vector<Templates> all;all.push_back(templatesFor("piano1"));
    auto piano=pianoPack();if (isOK(piano)) result.push_back(piano);
    vector<Templates> strings,winds;appendSimplePacks(result,all,strings,winds);appendCompoundPacks(result,all,strings,winds);
    return result;
}


} // namespace mir_silvet_ports
