#pragma once
#include <cstdint>
#include <optional>

namespace signal_contracts {
// Finite outward enclosures. Absence is an unusable arithmetic proof, never 0.
struct TimeBounds {
    double lower=0,upper=0;
    bool operator==(const TimeBounds&) const=default;
};
struct BoundedSeconds {
    double value=0;
    TimeBounds bounds;
};
bool time_bounds_supported() noexcept;
bool valid_time_bounds(TimeBounds) noexcept;
std::optional<TimeBounds> point_time_bounds(double) noexcept;
std::optional<TimeBounds> add_time_bounds(TimeBounds,TimeBounds) noexcept;
std::optional<TimeBounds> subtract_time_bounds(TimeBounds,TimeBounds) noexcept;
std::optional<TimeBounds> multiply_time_bounds(TimeBounds,TimeBounds) noexcept;
std::optional<TimeBounds> divide_time_bounds(TimeBounds,TimeBounds) noexcept;
std::optional<TimeBounds> widen_time_bounds(TimeBounds,double absolute_error) noexcept;
// Integer origins are removed before any floating conversion. Quotient and
// remainder conversion avoids losing adjacent absolute counters above 2^53.
std::optional<BoundedSeconds> unsigned_ratio_seconds(std::uint64_t,std::uint64_t) noexcept;
std::optional<BoundedSeconds> signed_ratio_seconds(std::int64_t,std::uint64_t) noexcept;
std::optional<BoundedSeconds> nanoseconds_from_origin(std::uint64_t,std::uint64_t) noexcept;
std::optional<BoundedSeconds> sample_time_from_origin(std::int64_t,std::int64_t,std::uint64_t) noexcept;
}
