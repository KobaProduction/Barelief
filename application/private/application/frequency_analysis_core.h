#pragma once
#include <application/frequency_analysis.h>
#include <graph_core/offline_analysis.h>

namespace application::frequency_analysis::detail {
graph_core::offline_analysis::ProfileCompatibility to_core(const ProfileCompatibility&) noexcept;
graph_core::offline_analysis::ResamplerMode to_core(ResamplerMode) noexcept;
graph_core::offline_analysis::CompositionStatistics to_core(CompositionStatistics);
CompositionStatistics::RmsBand from_core(graph_core::offline_analysis::CompositionStatistics::RmsBand);
}
