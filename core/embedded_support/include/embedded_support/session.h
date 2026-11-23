#pragma once
#include <graph_core/frame_exchange.h>
#include <dataflow_runtime/runtime.h>
#include <graph_core/packet_stream.h>
#include <array>
namespace embedded_support {
using graph_core::Status;
enum class Role { publisher, subscriber };
enum class SessionState { stopped, ready, failed };
struct NumericSessionBuffers {
    std::span<std::uint8_t> packet_in, packet_out, read, transmit_frame, encode_scratch, fragment, assembly;
    graph_core::frame_exchange::Arena decode;
};
struct NumericSessionBinding {
    graph_core::frame_exchange::Binding binding;
    graph_core::frame_exchange::Negotiated negotiated;
    std::uint64_t nonce=0, session=0, revision=0, publisher_epoch=0;
    std::uint64_t initial_delivery_sequence=0;
};
using SessionFrameHandler=void (*)(void*,const graph_core::frame_exchange::Message&);
// Positive negotiation and endpoint binding come from the trusted control plane.
// This DATA channel opens only after that exchange; no speculative downgrade.
// Caller metadata/storage are stable, distinct and outlive this object. Handler
// sees decoded borrowed views only during callback. No heap/ticks/OS ownership.
class NumericSession {
public:
    // Optional shared PacketStream composition: sender copies/enqueues the full
    // fragment on ok, accepts nothing on would_block. It never owns OS reads.
    using PacketSender=Status (*)(void*,std::uint8_t,std::span<const std::uint8_t>);
    NumericSession(Role,const NumericSessionBinding&,NumericSessionBuffers,
        graph_core::frame_exchange::Limits,PacketSender=nullptr,void* sender_user=nullptr,
        std::size_t packet_payload_capacity=65535) noexcept;
    Status begin() noexcept;
    void stop() noexcept;
    Status poll(graph_core::ByteTransport&) noexcept;
    Status publish(const graph_core::frame_exchange::Message&) noexcept;
    Status accept_packet(graph_core::PacketView) noexcept;
    Status accept_platform_packet(graph_core::PacketView) noexcept;
    Status drain_packets() noexcept;
    void set_frame_handler(SessionFrameHandler h,void* p) noexcept {handler_=h;user_=p;}
    SessionState state() const noexcept {return state_;}
    Status last_status() const noexcept {return last_;}
    std::size_t pending_bytes() const noexcept {return packets_.pending_bytes()+tx_size_-tx_offset_;}
    std::uint64_t dropped() const noexcept {return dropped_;}
    std::uint64_t last_delivery_sequence() const noexcept {return sequence_;}
private:
    void accept_fragment(std::span<const std::uint8_t>) noexcept;
    void packet(graph_core::PacketView) noexcept;
    void decode_complete(std::span<const std::uint8_t>) noexcept;
    Status encode_outgoing(const graph_core::frame_exchange::Message&) noexcept;
    Status validate_binding(const graph_core::frames::NumericContract*&) const noexcept;
    Status validate_buffers() const noexcept;
    Status validate_marker(const graph_core::frames::NumericContract&) const noexcept;
    void stamp_outgoing(graph_core::frame_exchange::Message&) const noexcept;
    bool accepts_envelope(const graph_core::frame_exchange::Message&) const noexcept;
    void accept_message(graph_core::frame_exchange::Message&) noexcept;
    Status read_packets(graph_core::ByteTransport&) noexcept;
    Status pump() noexcept;
    Status fail(Status) noexcept;
    bool matches(const graph_core::frame_exchange::Message&) const noexcept;
    Role role_;
    PacketSender sender_=nullptr;
    void* sender_user_=nullptr;
    std::size_t packet_payload_capacity_=65535;
    const NumericSessionBinding& binding_;
    NumericSessionBuffers buffers_;
    graph_core::frame_exchange::Limits limits_;
    graph_core::PacketStream packets_;
    graph_core::frame_exchange::FrameAssembler assembler_;
    SessionState state_=SessionState::stopped;
    Status last_=Status::ok;
    std::size_t tx_size_=0,tx_offset_=0;
    std::uint64_t sequence_=0,received_=0,dropped_=0;
    bool gap_=true;
    SessionFrameHandler handler_=nullptr;void* user_=nullptr;
};
using DeliveryFence=void (*)(void*) noexcept;
// Composition injects the one executor and a non-failing queue/binding retirement
// callback. Only accepted Apply/Stop retire old DATA. The callback runs before
// the application publishes its new revision: it must retire, never inspect or
// rebind the new graph. Host owns partially transmitted socket/UART cleanup.
class DeliveryFencedRuntime final : public graph_core::GraphRuntimePort {
public:
    DeliveryFencedRuntime(dataflow_runtime::GraphExecutor& executor,DeliveryFence fence,void* user) noexcept
        :executor_(executor),fence_(fence),user_(user) {}
    Status apply(graph_core::PreparedExecution&&) override;
    Status shutdown() override;
private:
    dataflow_runtime::GraphExecutor& executor_;
    DeliveryFence fence_;
    void* user_;
};
}
