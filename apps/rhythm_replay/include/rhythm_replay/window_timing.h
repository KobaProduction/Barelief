#pragma once
#include <signal_contracts/window_timing.h>
#include <cstdint>

namespace rhythm_replay {
using signal_contracts::WindowCenter;
using signal_contracts::WindowEnd;
using signal_contracts::WindowTimingStatus;
using signal_contracts::WindowTimingConvention;
using signal_contracts::WindowContentTiming;
// Explicit Fs and conventions: interval center/exclusive end for native PCM;
// first/last sample midpoint/inclusive end without correction for old traces.
// Unavailable numerical fields are ignored and serialized as null by adapters.
WindowContentTiming window_content_time(const signal_contracts::FrameStamp&,
    std::uint32_t sample_rate,const WindowTimingConvention& = {}) noexcept;
}
