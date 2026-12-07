#include <signal_contracts/window_timing.h>
#include <cmath>
#include <limits>

namespace signal_contracts {
namespace {
WindowContentTiming unavailable(WindowTimingStatus status) noexcept {
    WindowContentTiming result;
    result.status=status;
    return result;
}
bool valid_interval(const FrameStamp& stamp,std::uint32_t rate,const WindowTimingConvention& convention) noexcept {
    if(!rate || stamp.sample_begin<0 || !stamp.sample_count || stamp.sample_count>std::uint64_t(INT64_MAX))return false;
    if(stamp.sample_count>std::uint64_t(INT64_MAX-stamp.sample_begin) || !stamp.latency_seconds.denominator)return false;
    return (convention.center==WindowCenter::Interval || convention.center==WindowCenter::FirstLastSamples) &&
        (convention.end==WindowEnd::Exclusive || convention.end==WindowEnd::LastSample);
}
std::optional<BoundedSeconds> add(BoundedSeconds a,BoundedSeconds b) noexcept {
    const auto bounds=add_time_bounds(a.bounds,b.bounds);
    const auto value=a.value+b.value;
    if(!bounds || !std::isfinite(value))return {};
    return BoundedSeconds{value,*bounds};
}
std::optional<BoundedSeconds> subtract(BoundedSeconds a,BoundedSeconds b) noexcept {
    return add(a,{-b.value,{-b.bounds.upper,-b.bounds.lower}});
}
std::optional<BoundedSeconds> origin_value(const WindowTimingOrigin& origin) noexcept {
    const auto bounds=point_time_bounds(origin.source_seconds);
    if(!bounds)return {};
    return BoundedSeconds{origin.source_seconds,*bounds};
}
std::optional<BoundedSeconds> content_start(const FrameStamp& stamp,std::uint32_t rate,
    const WindowTimingConvention& convention,const WindowTimingOrigin& origin) noexcept {
    const auto relative=sample_time_from_origin(stamp.sample_begin,origin.sample,rate);
    const auto anchor=origin_value(origin);
    if(!relative || !anchor)return {};
    const auto value=add(*anchor,*relative);
    if(!value || !convention.subtract_nominal_delay)return value;
    const auto delay=signed_ratio_seconds(stamp.latency_seconds.numerator,stamp.latency_seconds.denominator);
    return delay?subtract(*value,*delay):std::nullopt;
}
bool set_bounds(WindowContentTiming& result,const BoundedSeconds& begin,const BoundedSeconds& center,
    const BoundedSeconds& end,const WindowTimingOrigin& origin) noexcept {
    if(!origin.coordinate_error_s)return true;
    const auto a=widen_time_bounds(begin.bounds,*origin.coordinate_error_s);
    const auto b=widen_time_bounds(center.bounds,*origin.coordinate_error_s);
    const auto c=widen_time_bounds(end.bounds,*origin.coordinate_error_s);
    if(!a || !b || !c)return false;
    result.start_bounds=*a;result.center_bounds=*b;result.end_bounds=*c;result.bounds_known=true;
    return true;
}
WindowContentTiming mapped_time(const FrameStamp& stamp,std::uint32_t rate,
    const WindowTimingConvention& convention,const WindowTimingOrigin& origin) noexcept {
    const auto begin=content_start(stamp,rate,convention,origin);
    const auto center_delta=unsigned_ratio_seconds(stamp.sample_count-(convention.center==WindowCenter::FirstLastSamples?1:0),std::uint64_t(rate)*2);
    const auto end_delta=unsigned_ratio_seconds(stamp.sample_count-(convention.end==WindowEnd::LastSample?1:0),rate);
    if(!begin || !center_delta || !end_delta)return unavailable(WindowTimingStatus::InvalidInterval);
    const auto center=add(*begin,*center_delta),end=add(*begin,*end_delta);
    if(!center || !end)return unavailable(WindowTimingStatus::InvalidInterval);
    WindowContentTiming result;result.status=WindowTimingStatus::Available;
    result.start_s=begin->value;result.center_s=center->value;result.end_s=end->value;
    if(!set_bounds(result,*begin,*center,*end,origin))return unavailable(WindowTimingStatus::InvalidInterval);
    return result;
}
}
WindowContentTiming window_content_time(const FrameStamp& stamp,std::uint32_t rate,
    const WindowTimingConvention& convention,const WindowTimingOrigin& origin) noexcept {
    if(!stamp.has_sample_interval)return {};
    if(!valid_interval(stamp,rate,convention))return unavailable(WindowTimingStatus::InvalidInterval);
    if(convention.subtract_nominal_delay && stamp.frequency_dependent_latency)return unavailable(WindowTimingStatus::FrequencyDependentLatency);
    return mapped_time(stamp,rate,convention,origin);
}
}
