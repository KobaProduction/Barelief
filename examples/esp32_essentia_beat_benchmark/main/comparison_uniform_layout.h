#pragma once
#include "band_layout.h"
#include <algorithm>
#include <array>
#include <cstdint>
namespace article_benchmark {
template<unsigned Bands,unsigned Useful>
BandLayout<Bands,Useful> make_uniform_comparison_layout(double bin_hz){
    static_assert(Bands==48);
    BandLayout<Bands,Useful> out{};
    out.bin_group.fill(255);
    std::array<unsigned,Bands> counts{};
    std::uint32_t hash=2166136261u;
    for(unsigned k=1;k<=Useful;++k){
        const double hz=k*bin_hz;
        if(hz<40. || hz>=16000.)continue;
        const unsigned band=std::min(Bands-1u,
            unsigned((hz-40.)*Bands/(16000.-40.)));
        out.bin_group[k]=std::uint8_t(band);
        ++counts[band];
        hash=(hash^band)*16777619u;
    }
    out.min_bins=Useful;
    for(const auto count:counts){
        out.nonempty+=count!=0u;
        out.min_bins=std::min(out.min_bins,count);
        out.max_bins=std::max(out.max_bins,count);
    }
    out.checksum=hash;
    return out;
}
}
