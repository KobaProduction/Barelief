#pragma once
#include <graph_core/byte_transport.h>
#include <array>

namespace graph_core {
struct PacketView {std::uint8_t id;std::span<const std::uint8_t> payload;};
enum class PacketError {
    Ok,MissingHandler,ReadError,PacketTooLarge,InsufficientStorage,Checksum,
    UnsupportedProtocol,UnknownReader
};
using PacketHandler=void (*)(PacketView,void*);
using PacketErrorHandler=void (*)(PacketError,void*);

// Caller owns the packet buffers and serializes access. Packet payloads are
// borrowed for the duration of the callback. The parser uses inline storage.
class PacketStream {
public:
    PacketStream(std::span<std::uint8_t> incoming,std::span<std::uint8_t> outgoing) noexcept;
    ~PacketStream();
    PacketStream(const PacketStream&)=delete;
    PacketStream& operator=(const PacketStream&)=delete;
    void set_packet_handler(PacketHandler,void*) noexcept;
    void set_error_handler(PacketErrorHandler,void*) noexcept;
    frames::Status feed(std::span<const std::uint8_t>) noexcept;
    frames::Status enqueue(std::uint8_t,std::span<const std::uint8_t>) noexcept;
    ByteTransfer flush(ByteTransport&) noexcept;
    void reset() noexcept;
    std::size_t pending_bytes() const noexcept;
    bool discard_unstarted_outgoing() noexcept;
    std::uint64_t overflow_count() const noexcept;
private:
    struct Impl;
    Impl& impl() noexcept;
    const Impl& impl() const noexcept;
    alignas(std::max_align_t) std::array<std::byte,512> storage_;
};
}
