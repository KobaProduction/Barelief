#pragma once
#include <graph_core/byte_transport.h>
#include <bdsp_protocol/byte_stream.h>

namespace control::detail {
class WireTransport final : public bdsp_protocol::ByteTransport {
    graph_core::ByteTransport& platform_;
public:
    explicit WireTransport(graph_core::ByteTransport& platform) noexcept:platform_(platform){}
    bdsp_protocol::TransportState state() const noexcept override {
        using Core=graph_core::TransportState;
        using Wire=bdsp_protocol::TransportState;
        switch(platform_.state()) {
        case Core::Disconnected:return Wire::disconnected;
        case Core::Connecting:return Wire::connecting;
        case Core::Connected:return Wire::connected;
        case Core::Failed:return Wire::failed;
        }
        return Wire::failed;
    }
    bdsp_protocol::IoResult read(std::span<std::uint8_t> bytes) noexcept override {
        const auto result=platform_.read(bytes);
        return {signal_contracts::Status(result.status),result.transferred};
    }
    bdsp_protocol::IoResult write(std::span<const std::uint8_t> bytes) noexcept override {
        const auto result=platform_.write(bytes);
        return {signal_contracts::Status(result.status),result.transferred};
    }
};
}
