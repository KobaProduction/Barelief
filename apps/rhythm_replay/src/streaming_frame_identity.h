#pragma once
#include <dataflow_runtime/runtime.h>
#include <algorithm>
#include <array>
#include <string_view>
#include <tuple>

namespace rhythm_replay::detail::frame_identity {
inline bool own_text(std::string_view value,std::array<char,128>& storage,std::string_view& owned) noexcept {
    if(value.size()>storage.size())return false;
    std::copy(value.begin(),value.end(),storage.begin());
    owned={storage.data(),value.size()};return true;
}
inline bool same_lineage(const signal_contracts::FrameStamp& a,const signal_contracts::FrameStamp& b) noexcept {
    return std::tie(a.sequence,a.generation,a.epoch,a.graph_revision,a.source_sequence,a.producer_epoch,a.stream_id)==
           std::tie(b.sequence,b.generation,b.epoch,b.graph_revision,b.source_sequence,b.producer_epoch,b.stream_id);
}
inline bool same_time(const signal_contracts::FrameStamp& a,const signal_contracts::FrameStamp& b) noexcept {
    return std::tie(a.timestamp_ticks,a.discontinuity,a.sample_begin,a.sample_count,a.latency_samples,
                    a.has_sample_interval,a.latency_seconds,a.frequency_dependent_latency)==
           std::tie(b.timestamp_ticks,b.discontinuity,b.sample_begin,b.sample_count,b.latency_samples,
                    b.has_sample_interval,b.latency_seconds,b.frequency_dependent_latency);
}
inline bool valid_outcome(const dataflow_runtime::StreamingPublicationReceipt& receipt,const dataflow_runtime::NumericPortFrameView& event) noexcept {
    using D=dataflow_runtime::StreamingOutcomeDisposition;
    const auto& h=receipt.header;const auto& o=receipt.outer;const auto& s=event.frame.stamp;
    if((h.disposition!=D::Issued && h.disposition!=D::IssuedUnavailable) || h.key_presence_mask!=15 || h.reserved35 || h.reserved38 ||
        h.flags&~4095U || std::uint32_t(h.streaming_reason)>16 || o.identity_mask!=31 || o.reserved74)return false;
    return std::tie(o.frame_epoch,o.frame_producer_epoch,o.frame_generation,o.frame_graph_revision,o.frame_sequence,o.frame_source_sequence,
        o.delivery_graph_revision,o.delivery_epoch,o.analyzer_node_id)==
        std::tie(s.epoch,s.producer_epoch,s.generation,s.graph_revision,s.sequence,s.source_sequence,event.delivery.graph_revision,event.delivery.epoch,event.identity.node);
}
}
