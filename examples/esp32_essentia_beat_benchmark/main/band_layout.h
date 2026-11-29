#pragma once

#include <array>
#include <cstdint>

namespace article_benchmark {

template <unsigned Bands, unsigned Useful>
struct BandLayout {
    static_assert(Bands >= 1 && Bands <= Useful && Bands <= 255);
    std::array<std::uint8_t, Useful + 1> bin_group{};
    unsigned nonempty = 0;
    unsigned min_bins = 0;
    unsigned max_bins = 0;
    std::uint32_t checksum = 0;
};

} // namespace article_benchmark
