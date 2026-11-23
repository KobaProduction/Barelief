#pragma once
#include <bdsp_protocol/numeric_control_limits.h>
#include <graph_core/control_exchange.h>

namespace test_fixture {
inline bdsp_protocol::numeric_control::Limits wire_limits(const graph_core::control_exchange::Limits& limits) {
    return {limits.wire_bytes,limits.arena_bytes,limits.string_bytes,limits.total_text_bytes,limits.records,
        limits.nodes,limits.edges,limits.ports,limits.parameters,limits.channels,limits.capability_rows,
        limits.extensions,limits.extension_bytes,limits.depth,
        {limits.frame.max_planes,limits.frame.max_elements,limits.frame.max_payload_bytes,limits.frame.max_metadata_bytes,
            limits.frame.max_string_bytes,limits.frame.max_coordinate_bytes}};
}
}
