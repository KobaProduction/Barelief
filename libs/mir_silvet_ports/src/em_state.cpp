// SPDX-License-Identifier: GPL-2.0-or-later
#include "EM.h"
#include "em_normalization.h"
namespace mir_silvet_ports {
EM::EM(const InstrumentPack* pack,bool shifts)
    :pack_(pack),notes_(pack->templateNoteCount),shifts_count_(shifts?pack->templateMaxShift*2+1:1),
     bins_(pack->templateHeight),sources_count_(int(pack->templates.size())),use_shifts_(shifts),
     pitches_(notes_,1),update_pitches_(notes_),estimate_(bins_),quotient_(bins_),
     shifts_(shifts?shifts_count_:0,std::vector<float>(notes_,1)),update_shifts_(shifts_),
     sources_(sources_count_,std::vector<float>(notes_,0)),update_sources_(sources_) {initialize_sources();}
void EM::initialize_sources() {
    for (int source=0;source<sources_count_;++source) {
        const auto& model=pack_->templates[source];
        for (int note=0;note<notes_;++note) sources_[source][note]=(note>=model.lowestNote && note<=model.highestNote)?1.f:0.f;
    }
}
const float* EM::template_for(int source,int note,int shift) const {
    return pack_->templates.at(source).data.at(note).data()+(use_shifts_?shift:pack_->templateMaxShift);
}
const float* const* EM::getShifts() const {
    if (!use_shifts_) return nullptr;
    shift_view_.clear();
    for (const auto& row:shifts_) shift_view_.push_back(row.data());
    return shift_view_.data();
}
const float* const* EM::getSources() const {
    source_view_.clear();
    for (const auto& row:sources_) source_view_.push_back(row.data());
    return source_view_.data();
}
void EM::iterate(const double* column) {
    std::vector<float> normalized(bins_);
    for (int i=0;i<bins_;++i) normalized[i]=float(column[i]);
    em_detail::normalize(normalized);
    expectation(normalized);
    maximisation();
}
}
