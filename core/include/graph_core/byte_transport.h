#pragma once
#include <graph_core/frame.h>
#include <span>

namespace graph_core {
enum class TransportState {Disconnected,Connecting,Connected,Failed};
struct ByteTransfer {
    frames::Status status;
    std::size_t transferred;
};

// Nonblocking platform port. A terminal status can accompany a partial transfer.
class ByteTransport {
public:
    virtual ~ByteTransport()=default;
    virtual TransportState state() const noexcept=0;
    virtual ByteTransfer read(std::span<std::uint8_t>) noexcept=0;
    virtual ByteTransfer write(std::span<const std::uint8_t>) noexcept=0;
};
}
