#pragma once
#include <core_app/numeric_shared_rhythm_frontend.h>
#include <signal_contracts/data_frame.h>
#include <bit>
#include <cmath>

namespace rhythm_frontend {
struct SnapshotExtent {
    double origin_seconds=0,frame_grid_end_seconds=0,processed_until_seconds=0;
    std::size_t frames=0;
};
namespace detail {
inline bool snapshot_axis(const signal_contracts::NumericView& view) noexcept {
    using namespace signal_contracts;
    if(!view.contract || !view.actual[0] || (view.contract->shape.rank!=Rank::Vector && view.contract->shape.rank!=Rank::Matrix))return false;
    const auto& axis=view.contract->coordinates[0];
    return axis.mode==CoordinateMode::ExplicitFloat64LE && axis.unit==NumericUnit::Seconds && view.actual[0]<=view.coordinates.axes[0].size()/8;
}
inline double snapshot_coordinate(std::span<const std::byte> bytes,std::size_t index) noexcept {
    std::uint64_t bits=0;
    for(std::size_t b=0;b<8;++b)bits|=std::uint64_t(std::to_integer<unsigned char>(bytes[index*8+b]))<<(b*8);
    return std::bit_cast<double>(bits);
}
inline bool snapshot_grid(std::span<const std::byte> bytes,std::size_t count,double origin,double step) noexcept {
    auto previous=origin;
    for(std::size_t i=0;i<count;++i){
        const auto actual=snapshot_coordinate(bytes,i),expected=origin+double(i)*step;
        if(!std::isfinite(actual) || (i && actual<=previous) || std::abs(actual-expected)>1e-8)return false;
        previous=actual;
    }
    return true;
}
}
// Synchronous observation of an explicit oldest-to-newest time axis. This
// maps local result indices; it never changes a frame stamp or DSP setting.
// Empty/malformed/nonuniform snapshots return false and clear the result.
inline bool snapshot_extent(const signal_contracts::NumericView& view,const Profile& p,SnapshotExtent& out) noexcept {
    using namespace signal_contracts;out={};
    if(!valid_profile(p) || !detail::snapshot_axis(view))return false;
    const auto bytes=view.coordinates.axes[0];const auto count=view.actual[0];
    const auto first=detail::snapshot_coordinate(bytes,0),last=detail::snapshot_coordinate(bytes,count-1);
    const auto step=double(p.hop_samples)/p.sample_rate;
    if(!std::isfinite(first) || !detail::snapshot_grid(bytes,count,first,step))return false;
    const auto end=last+step,processed=last+double(p.fft_size)/p.sample_rate;
    if(!std::isfinite(end) || !std::isfinite(processed))return false;
    out={first,end,processed,count};return true;
}
}
