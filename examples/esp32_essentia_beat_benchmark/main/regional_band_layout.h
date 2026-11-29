#pragma once

// ESP32 standalone reproduction of the Barelief seven-region band boundaries.
// The frequencies are passed through float, as in the NumericArray graph.
#include "band_layout.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace article_benchmark {

struct FrequencyRegion {
    double low_hz;
    double high_hz;
    unsigned groups;
};

inline std::array<float, 49> regional_boundaries_hz() {
    constexpr std::array<FrequencyRegion, 7> regions{{
        {40, 250, 12}, {250, 800, 4}, {800, 1500, 6},
        {1500, 3500, 8}, {3500, 6000, 6},
        {6000, 10000, 4}, {10000, 16000, 8}
    }};
    std::array<float, 49> edges{};
    edges[0] = 40.f;
    unsigned index = 1;
    for (const auto& region : regions) {
        for (unsigned i = 1; i <= region.groups; ++i) {
            const double fraction = double(i) / region.groups;
            const double edge = i == region.groups ? region.high_hz :
                std::lerp(region.low_hz, region.high_hz, fraction);
            edges[index++] = float(edge);
        }
    }
    return edges;
}

template <unsigned Bands, unsigned Useful>
void summarize_regional_bands(BandLayout<Bands, Useful>& layout, const std::array<unsigned, Bands>& counts) {
    layout.min_bins = Useful;
    for (unsigned count : counts) {
        layout.nonempty += count != 0;
        layout.min_bins = std::min(layout.min_bins, count);
        layout.max_bins = std::max(layout.max_bins, count);
    }
}

template <unsigned Bands, unsigned Useful>
void fill_regional_bands(BandLayout<Bands, Useful>& result, std::array<unsigned, Bands>& counts,
                         const std::array<float, 49>& edges, double bin_hz) {
    unsigned group = 0;
    for (unsigned k = 1; k <= Useful; ++k) {
        const double frequency = double(k) * bin_hz;
        if (frequency < double(edges.front()) || frequency > double(edges.back())) continue;
        while (group + 1 < Bands && frequency >= double(edges[group + 1])) ++group;
        result.bin_group[k] = std::uint8_t(group);
        ++counts[group];
        result.checksum = (result.checksum ^ group) * 16777619u;
    }
}

template <unsigned Bands, unsigned Useful>
BandLayout<Bands, Useful> make_regional_band_layout(double bin_hz) {
    static_assert(Bands == 48, "Seven-region profile requires 48 broadband channels");
    BandLayout<Bands, Useful> result{};
    result.bin_group.fill(255);
    result.checksum = 2166136261u;
    std::array<unsigned, Bands> counts{};
    fill_regional_bands<Bands, Useful>(result, counts, regional_boundaries_hz(), bin_hz);
    summarize_regional_bands<Bands, Useful>(result, counts);
    return result;
}

} // namespace article_benchmark
