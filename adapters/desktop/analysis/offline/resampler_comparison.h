#pragma once
#include <application/frequency_analysis.h>
#include <atomic>
#include <vector>

namespace desktop_analysis::offline {
struct ComparisonRequest {
    std::uint32_t input_rate=48000, output_rate=32768;
    unsigned quality=5;
    std::size_t block_samples=480, blocks=200;
};
struct ComparisonResources {
    std::size_t owned_bytes=0,coefficient_bytes=0,state_bytes=0;
    std::uint32_t fixed_delay_input_samples=0;
    bool frequency_dependent_delay=false,experimental=false,alias_warning=false;
};
struct ComparisonResult {
    application::frequency_analysis::ResamplerMode mode{};
    std::uint32_t rate=0;
    double prepare=0, p50=0, p95=0;
    ComparisonResources resources;
    bool valid=false;
};
// Silent, bounded synthetic processing. No widgets, threads or audio devices.
std::vector<ComparisonResult> compare_host_resamplers(const ComparisonRequest&, const std::atomic_bool&);
}
