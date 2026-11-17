// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "typed_observer_writer.h"
namespace mir_e_test {
// One row for every actual process/EOF call, including an empty FeatureSet.
struct CallGroups {
    std::vector<std::int32_t> calls;
    std::vector<std::vector<std::int32_t>> keys,sizes;
    template<class Features> void append(const Features& features,int call) {
        calls.push_back(call);keys.emplace_back();sizes.emplace_back();
        for (const auto& [group,events]:features) {
            keys.back().push_back(group);sizes.back().push_back(std::int32_t(events.size()));
        }
    }
    void write(mir_observer_v2::Writer& writer) const {
        writer.write("featureCalls",calls);writer.write("featureGroups",keys);writer.write("featureGroupSizes",sizes);
    }
};
}
