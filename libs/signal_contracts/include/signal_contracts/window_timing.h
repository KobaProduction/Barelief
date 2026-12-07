#pragma once
#include <signal_contracts/data_frame.h>
#include <signal_contracts/time_bounds.h>

namespace signal_contracts {
enum class WindowCenter { Interval,FirstLastSamples };
enum class WindowEnd { Exclusive,LastSample };
enum class WindowTimingStatus { Available,MissingInterval,InvalidInterval,FrequencyDependentLatency };
struct WindowTimingConvention {
    WindowCenter center=WindowCenter::Interval;
    WindowEnd end=WindowEnd::Exclusive;
    bool subtract_nominal_delay=true;
    bool operator==(const WindowTimingConvention&) const=default;
};
struct WindowTimingOrigin {
    std::int64_t sample=0;
    double source_seconds=0;
    std::optional<double> coordinate_error_s;
};
struct WindowContentTiming {
    WindowTimingStatus status=WindowTimingStatus::MissingInterval;
    double start_s=0,center_s=0,end_s=0;
    TimeBounds start_bounds,center_bounds,end_bounds;
    bool bounds_known=false;
    bool available() const noexcept {return status==WindowTimingStatus::Available;}
};
// Origin, Fs, delay policy and window conventions are explicit. This function
// knows no processing graph, provider, wall clock or upstream node.
WindowContentTiming window_content_time(const FrameStamp&,std::uint32_t sample_rate,
    const WindowTimingConvention&,const WindowTimingOrigin&) noexcept;
}
