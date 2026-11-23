#pragma once
#include <graph_core/byte_transport.h>
#include <driver/uart.h>
#include <freertos/queue.h>
namespace esp_idf_adapter {
// Descriptor/driver lifetime remains host-owned. Calls serialized in transport
// task only. attach sets O_NONBLOCK; no endpoint discovery, connect or close.
class TcpTransport final : public graph_core::ByteTransport {
public:
    graph_core::frames::Status attach(int socket_descriptor) noexcept;
    void detach() noexcept {descriptor_=-1;state_=graph_core::TransportState::Disconnected;}
    graph_core::TransportState state() const noexcept override {return state_;}
    graph_core::ByteTransfer read(std::span<std::uint8_t>) noexcept override;
    graph_core::ByteTransfer write(std::span<const std::uint8_t>) noexcept override;
private:
    int descriptor_=-1;
    graph_core::TransportState state_=graph_core::TransportState::Disconnected;
};
// Host installs UART driver with TX ring size ZERO (uart_tx_chars writes FIFO
// without waiting). Pass its bounded event queue; overflow terminates session.
// Host must flush/reset driver and queue before attach/reconnect.
class UartTransport final : public graph_core::ByteTransport {
public:
    graph_core::frames::Status attach(uart_port_t, QueueHandle_t events) noexcept;
    void detach() noexcept {events_=nullptr;state_=graph_core::TransportState::Disconnected;}
    graph_core::TransportState state() const noexcept override {return state_;}
    graph_core::ByteTransfer read(std::span<std::uint8_t>) noexcept override;
    graph_core::ByteTransfer write(std::span<const std::uint8_t>) noexcept override;
    std::uint64_t overflow_count() const noexcept {return overflows_;}
private:
    uart_port_t port_=UART_NUM_1;QueueHandle_t events_=nullptr;
    graph_core::TransportState state_=graph_core::TransportState::Disconnected;
    std::uint64_t overflows_=0;
};
}
