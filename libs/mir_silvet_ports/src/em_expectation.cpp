// SPDX-License-Identifier: GPL-2.0-or-later
#include "EM.h"
#include <algorithm>
namespace mir_silvet_ports {
void EM::expectation_source(int shift,int source) {
    const auto& model=pack_->templates[source];
    for (int note=model.lowestNote;note<=model.highestNote;++note) {
        const float factor=pitches_[note]*sources_[source][note]*(use_shifts_?shifts_[shift][note]:1.f);
        const float* weights=template_for(source,note,shift);
        for (int i=0;i<bins_;++i) estimate_[i]+=weights[i]*factor;
    }
}
void EM::expectation(std::span<const float> column) {
    std::fill(estimate_.begin(),estimate_.end(),1e-10f);
    for (int shift=0;shift<shifts_count_;++shift)
        for (int source=0;source<sources_count_;++source) expectation_source(shift,source);
    for (int i=0;i<bins_;++i) quotient_[i]=column[i]/estimate_[i];
}
}
