// SPDX-License-Identifier: GPL-2.0-or-later
#include "EM.h"
#include "em_normalization.h"
#include <algorithm>
namespace mir_silvet_ports {
void EM::maximisation_source(int shift,int source,std::span<float> contributions) {
    const auto& model=pack_->templates[source];
    for (int note=model.lowestNote;note<=model.highestNote;++note) {
        const float factor=pitches_[note]*sources_[source][note]*(use_shifts_?shifts_[shift][note]:1.f);
        const float* weights=template_for(source,note,shift);
        for (int i=0;i<bins_;++i) contributions[i]=weights[i]*quotient_[i];
        const float total=factor*em_detail::sum(contributions);
        update_pitches_[note]+=total;update_sources_[source][note]+=total;
        if (use_shifts_) update_shifts_[shift][note]+=total;
    }
}
void EM::clear_updates() {
    std::fill(update_pitches_.begin(),update_pitches_.end(),1e-10f);
    for (auto& row:update_sources_) std::fill(row.begin(),row.end(),1e-10f);
    for (auto& row:update_shifts_) std::fill(row.begin(),row.end(),1e-10f);
}
void EM::apply_sparsity() {
    em_detail::power(update_pitches_,pitch_sparsity_);
    for (auto& row:update_shifts_) em_detail::power(row,shift_sparsity_);
    for (auto& row:update_sources_) em_detail::power(row,source_sparsity_);
}
void EM::commit_updates() {
    em_detail::normalize(update_pitches_);pitches_.swap(update_pitches_);
    em_detail::normalize_grid(update_sources_,notes_);sources_.swap(update_sources_);
    if (use_shifts_) {em_detail::normalize_grid(update_shifts_,notes_);shifts_.swap(update_shifts_);}
}

void EM::maximisation() {
    clear_updates();std::vector<float> contributions(bins_);
    for (int shift=0;shift<shifts_count_;++shift)
        for (int source=0;source<sources_count_;++source) maximisation_source(shift,source,contributions);
    apply_sparsity();commit_updates();
}
}
