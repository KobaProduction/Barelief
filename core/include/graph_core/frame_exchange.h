#pragma once
#include <graph_core/frame.h>
#include <array>
#include <optional>

namespace graph_core::frame_exchange {
// BDSP V1 has a five-bit packet ID field.
inline constexpr std::uint8_t ClearSelectionId=19,ClearSelectionAckId=20;
inline constexpr std::uint8_t SubscribeId=26,AckId=27,EventsId=28,QueryId=29,SnapshotId=30,FragmentId=31;
struct ClearSelection {
    std::uint64_t nonce=0,session=0,epoch=0,revision=0,generation=0;
    bool operator==(const ClearSelection&) const=default;
    bool valid() const noexcept {return nonce && session && epoch && generation;}
};
using ClearSelectionBytes=std::array<std::uint8_t,40>;
inline ClearSelectionBytes encode_clear_selection(const ClearSelection& value) noexcept {
    const std::array fields{value.nonce,value.session,value.epoch,value.revision,value.generation};
    ClearSelectionBytes bytes{};
    for(std::size_t i=0;i<bytes.size();++i)bytes[i]=std::uint8_t(fields[i/8]>>(8*(i%8)));
    return bytes;
}
inline std::optional<ClearSelection> decode_clear_selection(std::span<const std::uint8_t> bytes) noexcept {
    if(bytes.size()!=ClearSelectionBytes{}.size())return std::nullopt;
    std::array<std::uint64_t,5> fields{};
    for(std::size_t i=0;i<bytes.size();++i)fields[i/8]|=std::uint64_t(bytes[i])<<(8*(i%8));
    const ClearSelection value{fields[0],fields[1],fields[2],fields[3],fields[4]};
    return value.valid()?std::optional{value}:std::nullopt;
}
inline constexpr std::uint16_t PayloadVersion=7,DeliveryVersion=1;
inline constexpr std::size_t StreamFragmentBytes=60000,MaxFrameBytes=2*1024*1024;
enum class Feature : std::uint32_t {Numeric=1,Structured=2,Rows=4,Query=8};
struct Negotiated {std::uint16_t payload=0;std::uint32_t features=0;};
Negotiated negotiate(std::uint16_t,std::uint16_t,std::uint32_t,std::uint32_t) noexcept;
bool supports_encoding(frames::StorageEncoding) noexcept;
// Destination uses the input's planes, extents and ring layout.
frames::Status convert_numeric_storage(const frames::NumericView&,const frames::NumericContract&,
                                      std::span<std::byte> destination) noexcept;
enum class Kind {Frame,HistoryRow,Snapshot,Query,Empty,Reset,Unavailable};
enum class Direction {Input,Output};
struct Endpoint {
    std::string_view graph;
    std::int32_t node=-1;
    Direction direction=Direction::Output;
    std::uint16_t port=0;
};
struct Delivery {
    std::uint64_t nonce=0,session=0,delivery_sequence=0,delivery_epoch=0,
        delivery_generation=0,revision=0,request=0;
};
struct History {std::uint64_t filled=0,capacity=0,ordinal=0;};
struct Reference {std::uint32_t binding=0,contract=0;};
struct Binding {
    Reference reference;
    Endpoint endpoint;
    std::string_view stream;
    frames::DataContract contract;
    frames::NumericContract history_contract;
    frames::ValueDomain values=frames::ValueDomain::FiniteOnly;
};
struct ReferenceContext {
    std::uint64_t nonce=0,session=0,revision=0;
    std::span<const Binding> bindings;
};
struct Message {
    Kind kind=Kind::Frame;
    Endpoint endpoint;
    Delivery delivery;
    frames::DataContract contract;
    frames::View frame;
    frames::ValueDomain values=frames::ValueDomain::FiniteOnly;
    frames::NumericContract history_contract;
    History history;
    Reference reference;
    std::span<const std::byte> extensions;
    bool has_payload() const noexcept {
        return frame.stamp.available && (kind==Kind::Frame || kind==Kind::HistoryRow || kind==Kind::Snapshot);
    }
};
struct Limits {
    frames::Limits frame;
    std::size_t message_bytes,text_bytes,extension_bytes,history_rows,identity_bytes;
};
constexpr Limits desktop_limits() noexcept {
    return {{16,800000,800000,65536,256,32768},900000,65536,4096,2000,256};
}
constexpr Limits device_block_limits() noexcept {
    return {{2,512,2048,1024,64,256},2281,2048,128,0,32};
}
struct Requirements {std::size_t wire=0,bytes=0,text=0,channels=0,planes=0;};
struct Result {
    frames::Status status=frames::Status::ok;
    Requirements required{};
    std::size_t produced=0,consumed=0;
    explicit operator bool() const noexcept {return status==frames::Status::ok;}
};
struct Arena {
    std::span<std::byte> bytes;
    std::span<char> text;
    std::span<std::uint32_t> channels;
    std::span<frames::PlaneLayout> planes;
};
// The DATA codec reads immutable borrowed frames and uses disjoint caller
// arenas. Decode leaves its message and arenas unchanged on failure.
Result measure(const Message&,const Limits&,ReferenceContext={}) noexcept;
Result encode(const Message&,std::span<std::byte>,std::span<std::byte>,const Limits&,ReferenceContext={}) noexcept;
Result decode(std::span<const std::byte>,Message&,Arena,const Limits&,ReferenceContext={}) noexcept;
struct FragmentResult {
    frames::Status status=frames::Status::ok;
    std::size_t required_bytes=0,written_bytes=0;
    explicit operator bool() const noexcept {return status==frames::Status::ok;}
};
FragmentResult encode_fragment(std::span<const std::uint8_t>,std::size_t,std::span<std::uint8_t>,
    std::size_t maximum_chunk=StreamFragmentBytes) noexcept;
class FrameAssembler {
public:
    explicit FrameAssembler(std::span<std::uint8_t> storage) noexcept:storage_(storage){}
    frames::Status accept(std::span<const std::uint8_t>,std::span<const std::uint8_t>&) noexcept;
    void reset() noexcept {total_=received_=0;}
    std::size_t pending_bytes() const noexcept {return received_;}
private:
    std::span<std::uint8_t> storage_;
    std::size_t total_=0,received_=0;
};
}
