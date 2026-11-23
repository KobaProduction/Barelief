#pragma once

#include <graph_core/detail/frame_bridge.h>
#include <core_app/numeric_snapshot_extent.h>

namespace rhythm_snapshot_fixture {
inline bool extent(const signal_contracts::NumericView& view,const rhythm_frontend::Profile& profile,
    rhythm_frontend::SnapshotExtent& out) noexcept {
    const auto frame=graph_core::frames::detail::own_view({{},view});
    return rhythm_frontend::snapshot_extent(std::get<graph_core::frames::NumericView>(frame.payload),profile,out);
}
}
