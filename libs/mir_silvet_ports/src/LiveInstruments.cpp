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

#include "LiveInstruments.h"



#include <iostream>

namespace mir_silvet_ports {
#define SILVET_TEMPLATE_HEIGHT 545

using namespace std;

namespace {
using Templates=InstrumentPack::Templates;
void reduce_note(vector<float>& target,const vector<float>& source,bool reset) {
    target.resize(SILVET_TEMPLATE_HEIGHT/5);
    for (int k=0;k<SILVET_TEMPLATE_HEIGHT/5;++k) {
        if (reset) target[k]=0.f;
        for (int m=0;m<5;++m) target[k]+=source[k*5+m+2];
    }
}
void reduce_template(Templates& target,const Templates& source,bool reset) {
    target.lowestNote=source.lowestNote;target.highestNote=source.highestNote;target.data.resize(source.data.size());
    for (int j=0;j<int(source.data.size());++j) reduce_note(target.data[j],source.data[j],reset);
}
void normalize_note(vector<float>& note) {
    float sum=0.f;for (float value:note) sum+=value;
    if (sum>0.f) for (float& value:note) value/=sum;
}
void normalize_templates(vector<Templates>& templates) {
    for (auto& model:templates) for (auto& note:model.data) normalize_note(note);
}

vector<Templates> reduced_templates(const InstrumentPack& original) {
    vector<Templates> result;bool merge=original.name=="Piano";Templates current;bool first=true;
    for (const auto& source:original.templates) {
        reduce_template(current,source,!merge || first);
        if (!merge) {result.push_back(current);current=Templates();}
        first=false;
    }
    if (merge) result.push_back(current);
    normalize_templates(result);
    return result;
}
}

InstrumentPack LiveAdapter::adapt(const InstrumentPack& original) {
    auto templates=reduced_templates(original);
    InstrumentPack live(original.lowestNote,original.highestNote,original.name,templates);
    live.templateHeight=SILVET_TEMPLATE_HEIGHT/5;live.templateMaxShift=0;live.templateSize=live.templateHeight;
    live.maxPolyphony=original.maxPolyphony;live.pitchSparsity=original.pitchSparsity;live.sourceSparsity=original.sourceSparsity;
    live.levelThreshold=original.levelThreshold/15;return live;
}

vector<InstrumentPack>
LiveAdapter::adaptAll(const vector<InstrumentPack> &v)
{
    vector<InstrumentPack> out;
    for (int i = 0; i < (int)v.size(); ++i) {
        InstrumentPack p(LiveAdapter::adapt(v[i]));
        out.push_back(p);
    }
    return out;
}

} // namespace mir_silvet_ports
