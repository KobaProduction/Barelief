#pragma once
#include <signal_contracts/data_frame.h>
#include <optional>

namespace graph_core::data_exchange {
using signal_contracts::Status;
inline constexpr std::uint8_t SubscribeId=26,AckId=27,EventsId=28,QueryId=29,SnapshotId=30,FragmentId=31;
inline constexpr std::uint16_t PayloadVersion=7,DeliveryVersion=1;
inline constexpr std::size_t StreamFragmentBytes=60000;
inline constexpr std::size_t MaxFrameBytes=2*1024*1024;
enum class Kind {Frame,HistoryRow,Snapshot,Query,Empty,Reset,Unavailable};
enum class Direction {Input,Output};
enum class Feature : std::uint32_t {Numeric=1,Structured=2,Rows=4,Query=8};
struct Negotiated {std::uint16_t payload=0;std::uint32_t features=0;};
struct Endpoint {
    std::string_view graph;
    std::int32_t node=-1;
    Direction direction=Direction::Output;
    std::uint16_t port=0;
};
struct Envelope {
    std::uint64_t nonce=0,session=0,delivery_sequence=0,delivery_epoch=0,
        delivery_generation=0,revision=0,request=0;
};
struct History {std::uint64_t filled=0,capacity=0,ordinal=0;};
struct NumericPayload {
    std::span<const std::byte> storage;
    std::span<const signal_contracts::PlaneLayout> planes;
    std::array<std::size_t,2> actual{1,1};
    signal_contracts::RingRows ring;
    signal_contracts::CoordinateView coordinates;
    bool semantic_silence=false;
};
struct Reference {std::uint32_t binding=0,contract=0;};
struct Binding {
    Reference reference;
    Endpoint endpoint;
    std::string_view stream;
    signal_contracts::DataContract contract;
    signal_contracts::NumericContract history_contract;
    signal_contracts::ValueDomain values=signal_contracts::ValueDomain::FiniteOnly;
};
struct ReferenceContext {
    std::uint64_t nonce=0,session=0,revision=0;
    std::span<const Binding> bindings;
};
struct Message {
    Kind kind=Kind::Frame;
    Endpoint endpoint;
    Envelope envelope;
    signal_contracts::DataContract contract;
    signal_contracts::FrameStamp stamp;
    signal_contracts::ValueDomain values=signal_contracts::ValueDomain::FiniteOnly;
    NumericPayload numeric;
    std::span<const std::byte> structured;
    signal_contracts::NumericContract history_contract;
    History history;
    Reference reference;
    std::span<const std::byte> extensions;
    bool has_payload() const noexcept {
        return stamp.available && (kind==Kind::Frame || kind==Kind::HistoryRow || kind==Kind::Snapshot);
    }
    signal_contracts::DataFrameView frame_view() const noexcept;
};
struct Limits {
    signal_contracts::FrameLimits frame;
    std::size_t message_bytes,text_bytes,extension_bytes,history_rows,identity_bytes;
};
constexpr Limits desktop_limits() noexcept {
    return {{16,800000,800000,65536,256,32768},900000,65536,4096,2000,256};
}
constexpr Limits device_block_limits() noexcept {
    return {{2,512,2048,1024,64,256},2281,2048,128,0,32};
}
Negotiated negotiate(std::uint16_t,std::uint16_t,std::uint32_t,std::uint32_t) noexcept;
bool supports_encoding(signal_contracts::StorageEncoding) noexcept;
struct Requirements {std::size_t wire=0,bytes=0,text=0,channels=0,planes=0;};
struct Result {
    Status status=Status::ok;
    Requirements required;
    std::size_t produced=0,consumed=0;
    explicit operator bool() const noexcept {return status==Status::ok;}
};
struct Arena {
    std::span<std::byte> bytes;
    std::span<char> text;
    std::span<std::uint32_t> channels;
    std::span<signal_contracts::PlaneLayout> planes;
};
// Callers provide storage. Decode preserves the output and arena on error.
// Result views borrow the caller arena. No SDK DTO crosses this interface.
Result measure(const Message&,const Limits&,ReferenceContext={}) noexcept;
Result encode(const Message&,std::span<std::byte> output,std::span<std::byte> scratch,
    const Limits&,ReferenceContext={}) noexcept;
Result inspect(std::span<const std::byte>,const Limits&,ReferenceContext={}) noexcept;
Result decode(std::span<const std::byte>,Message&,Arena,const Limits&,ReferenceContext={}) noexcept;
struct FragmentResult {
    Status status=Status::ok;
    std::size_t required_bytes=0,written_bytes=0;
    explicit operator bool() const noexcept {return status==Status::ok;}
};
FragmentResult encode_fragment(std::span<const std::uint8_t>,std::size_t,std::span<std::uint8_t>,
    std::size_t maximum_chunk=StreamFragmentBytes) noexcept;
class FrameAssembler {
public:
    explicit FrameAssembler(std::span<std::uint8_t> storage) noexcept:storage_(storage){}
    Status accept(std::span<const std::uint8_t>,std::span<const std::uint8_t>&) noexcept;
    void reset() noexcept {total_=received_=0;}
    std::size_t pending_bytes() const noexcept {return received_;}
private:
    std::span<std::uint8_t> storage_;
    std::size_t total_=0,received_=0;
};
}
