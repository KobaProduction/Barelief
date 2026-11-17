// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
namespace mir_native_runtime {
// Exact source representation, with no conversion through floating-point time.
// Normalization and negative-time rules belong to the originating algorithm.
struct SecondsNanoseconds {std::int32_t sec=0,nsec=0;};
// Presence flags distinguish absent fields from a present zero timestamp/duration.
struct EventFeature {
    bool has_timestamp=false,has_duration=false;
    SecondsNanoseconds timestamp,duration;
    std::vector<float> values;
    std::string label;
};
// Missing groups, present empty groups, ordering and ragged values are retained.
using EventGroups=std::map<std::int32_t,std::vector<EventFeature>>;
}
