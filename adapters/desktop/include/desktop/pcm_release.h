#pragma once
#include <cstdint>
#include <limits>
#include <optional>

namespace desktop {
enum class PcmTimeBound {Lower,Upper};

// Exact sample-counter mapping. Source release waits for the upper boundary;
// a forecast's lower bound is used when proving conservative lead.
inline std::optional<std::uint64_t> pcm_clock_nanoseconds(std::uint64_t origin,std::uint64_t samples,
    std::uint32_t rate,PcmTimeBound bound) noexcept {
    constexpr std::uint64_t nanos=1000000000,maximum=std::numeric_limits<std::uint64_t>::max();
    if(!rate || samples/rate>maximum/nanos)return {};
    const auto whole=(samples/rate)*nanos;
    const auto numerator=(samples%rate)*nanos;
    const auto fraction=numerator/rate+(bound==PcmTimeBound::Upper && numerator%rate!=0);
    if(whole>maximum-fraction || origin>maximum-whole-fraction)return {};
    return origin+whole+fraction;
}
}
