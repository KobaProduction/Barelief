#include <rhythm_replay/window_timing.h>

namespace rhythm_replay {
WindowContentTiming window_content_time(const signal_contracts::FrameStamp& stamp,std::uint32_t rate,const WindowTimingConvention& convention) noexcept {
    return signal_contracts::window_content_time(stamp,rate,convention,{});
}
}
