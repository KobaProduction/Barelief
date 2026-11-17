#pragma once
#include <span>
#include <string>

struct Settings {
    std::string family,variant;
    int n,hop,fs;
};

namespace mir_observer_v2 {class Writer;}
namespace mir_aubio_graph_observer {
void capture(const Settings&,std::span<const float> magnitude_or_pcm,std::span<const float> phase,
             mir_observer_v2::Writer&,const std::string& prefix);
}
