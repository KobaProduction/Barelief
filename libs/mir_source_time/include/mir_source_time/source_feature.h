// SPDX-License-Identifier: MIT
#pragma once
#include "mir_source_time/source_real_time.h"
#include <map>
#include <string>
#include <vector>
namespace mir_source_time {
struct SourceFeature {
    bool has_timestamp=false,has_duration=false;
    SourceRealTime timestamp,duration;
    std::vector<float> values;
    std::string label;
};
using SourceFeatureSet=std::map<int,std::vector<SourceFeature>>;
}
