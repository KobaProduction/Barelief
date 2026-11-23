#include <graph_core/wled_output.h>
#include <wled_protocol/wled_packet.h>
#include <cstring>

namespace graph_core {
namespace {
static_assert(WledDatagram::size==wled_protocol::packet_size);
constexpr wled_protocol::Limits wire_limits{0,WledDatagram::size};

bool is_audio_sync(const frames::StructuredView* packet) noexcept {
    return packet && packet->contract && packet->contract->schema=="wled-audio-sync" &&
        packet->contract->version==1 && packet->contract->encoding=="audio-sync-44-le" &&
        packet->contract->payload_bytes.minimum==WledDatagram::size &&
        packet->contract->payload_bytes.maximum==WledDatagram::size;
}
}
WledOutput::WledOutput(std::uint32_t cadence_ms) noexcept
    :cadence_ms_(cadence_ms?cadence_ms:default_cadence_ms) {}
frames::Status WledOutput::set_cadence(std::uint32_t value) noexcept {
    if(!value)return frames::Status::invalid_argument;
    cadence_ms_=value;
    return frames::Status::ok;
}
void WledOutput::start(std::uint64_t now_ms) noexcept {
    running_=true;
    last_attempt_ms_=now_ms;
}
frames::Status WledOutput::update_frame(const frames::View& input,std::uint64_t now_ms) noexcept {
    const auto* packet=std::get_if<frames::StructuredView>(&input.payload);
    if(!is_audio_sync(packet))return frames::Status::incompatible_contract;
    if(!input.stamp.available){unavailable();return frames::Status::unavailable;}
    const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(packet->bytes.data()),packet->bytes.size());
    if(wled_protocol::validate_packet(bytes,wire_limits)!=wled_protocol::Status::Ok)return frames::Status::invalid_argument;
    std::memcpy(latest_.bytes.data(),bytes.data(),latest_.bytes.size());
    last_update_ms_=now_ms;
    has_packet_=true;
    return frames::Status::ok;
}
frames::Status WledOutput::take_due_packet(std::uint64_t now_ms,WledDatagram& output) noexcept {
    if(!running_)return frames::Status::unavailable;
    if(reset_rolled_back_clock(now_ms) || now_ms-last_attempt_ms_<cadence_ms_)return frames::Status::would_block;
    WledDatagram candidate;
    if(select_packet(now_ms,candidate)!=frames::Status::ok)return frames::Status::invalid_argument;
    if(wled_protocol::write_counter(candidate.bytes,counter_,wire_limits)!=wled_protocol::Status::Ok)
        return frames::Status::invalid_argument;
    output=candidate;
    counter_=static_cast<std::uint8_t>(unsigned(counter_)+1);
    last_attempt_ms_=now_ms;
    return frames::Status::ok;
}
bool WledOutput::reset_rolled_back_clock(std::uint64_t now_ms) noexcept {
    if(now_ms>=last_attempt_ms_)return false;
    has_packet_=false;
    last_attempt_ms_=now_ms;
    return true;
}
frames::Status WledOutput::select_packet(std::uint64_t now_ms,WledDatagram& candidate) noexcept {
    if(has_packet_ && now_ms>=last_update_ms_ && now_ms-last_update_ms_<=stale_threshold_ms) {
        candidate=latest_;
        return frames::Status::ok;
    }
    has_packet_=false;
    const auto result=wled_protocol::silence(0,candidate.bytes,wire_limits);
    return result.status==wled_protocol::Status::Ok?frames::Status::ok:frames::Status::invalid_argument;
}
}
