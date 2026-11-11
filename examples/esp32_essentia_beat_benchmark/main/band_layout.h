#pragma once

// Precomputed wide-band layout for the standalone ESP32 article benchmark.
// Keep identical on the host test and the device.
#include <algorithm>
#include <array>
#include <cmath>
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

template <unsigned Bands, unsigned Useful>
BandLayout<Bands, Useful> make_band_layout(bool legacy) {
    BandLayout<Bands, Useful> result{};
    result.bin_group.fill(255); // DC is not a wide-band channel.
    if (legacy) {
        for (unsigned k = 1; k <= Useful; ++k) {
            const float x = std::log1p(float(k)) / std::log1p(float(Useful));
            result.bin_group[k] = std::uint8_t(std::min(Bands - 1, unsigned(x * Bands)));
        }
    } else {
        // Article eq: b_q^(0) = (K+1)^((q-1)/Q).
        // Integer boundaries are floor(candidate), clamped to guarantee
        // at least one bin in every remaining band.
        std::array<unsigned, Bands + 1> boundary{};
        boundary[0] = 1;
        boundary[Bands] = Useful + 1;
        for (unsigned q = 1; q < Bands; ++q) {
            const unsigned candidate = unsigned(std::pow(
                double(Useful + 1), double(q) / double(Bands)));
            boundary[q] = std::clamp(candidate, boundary[q - 1] + 1,
                                      Useful - Bands + q + 1);
        }
        for (unsigned q = 0; q < Bands; ++q) {
            for (unsigned k = boundary[q]; k < boundary[q + 1]; ++k)
                result.bin_group[k] = std::uint8_t(q);
        }
    }
    std::array<unsigned, Bands> counts{};
    std::uint32_t hash = 2166136261u;
    for (unsigned k = 1; k <= Useful; ++k) {
        const auto group = result.bin_group[k];
        if (group >= Bands) return result;
        ++counts[group];
        hash = (hash ^ group) * 16777619u;
    }
    result.min_bins = Useful;
    for (const auto count : counts) {
        result.nonempty += count != 0;
        result.min_bins = std::min(result.min_bins, count);
        result.max_bins = std::max(result.max_bins, count);
    }
    result.checksum = hash;
    return result;
}

} // namespace article_benchmark
