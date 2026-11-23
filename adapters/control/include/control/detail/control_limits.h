#pragma once
#include <bdsp_protocol/numeric_control_limits.h>
#include <graph_core/control_exchange.h>
#include <graph_core/detail/frame_bridge.h>

namespace control::detail {
inline bdsp_protocol::numeric_control::Limits wire_limits(const graph_core::control_exchange::Limits& value) noexcept {
    return {value.wire_bytes,value.arena_bytes,value.string_bytes,value.total_text_bytes,value.records,
        value.nodes,value.edges,value.ports,value.parameters,value.channels,value.capability_rows,
        value.extensions,value.extension_bytes,value.depth,graph_core::frames::detail::wire_limits(value.frame)};
}
}
