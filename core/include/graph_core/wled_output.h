#pragma once
#include <graph_core/frame.h>

namespace graph_core {
struct WledDatagram {
    static constexpr std::size_t size=44;
    std::array<std::uint8_t,size> bytes{};
};

// Owns a single latest packet and the per-destination send counter.
// The caller supplies monotonic time and performs the actual datagram write.
class WledOutput {
public:
    static constexpr std::uint32_t default_cadence_ms=17,stale_threshold_ms=300;
    explicit WledOutput(std::uint32_t cadence_ms=default_cadence_ms) noexcept;
    frames::Status set_cadence(std::uint32_t value) noexcept;
    void start(std::uint64_t now_ms) noexcept;
    void stop() noexcept {running_=false;}
    void unavailable() noexcept {has_packet_=false;}
    bool running() const noexcept {return running_;}
    std::uint32_t cadence_ms() const noexcept {return cadence_ms_;}
    std::uint8_t next_counter() const noexcept {return counter_;}
    frames::Status update_frame(const frames::View&,std::uint64_t now_ms) noexcept;
    frames::Status take_due_packet(std::uint64_t now_ms,WledDatagram&) noexcept;
    void note_send_result(bool complete_write) noexcept {if(!complete_write)stop();}
private:
    bool reset_rolled_back_clock(std::uint64_t now_ms) noexcept;
    frames::Status select_packet(std::uint64_t now_ms,WledDatagram&) noexcept;
    WledDatagram latest_;
    std::uint64_t last_update_ms_=0,last_attempt_ms_=0;
    std::uint32_t cadence_ms_;
    std::uint8_t counter_=0;
    bool running_=false,has_packet_=false;
};
}
