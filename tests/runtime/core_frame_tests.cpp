#include <graph_core/frame.h>
#include <graph_core/frame_contract.h>
#include <graph_core/frame_exchange.h>
#include <array>
#include <cstdio>

namespace {
namespace cf=graph_core::frames;
namespace wire=graph_core::frame_exchange;
constexpr std::array<std::uint32_t,1> channels{9};
constexpr std::array<cf::PlaneLayout,1> planes{{{0,{0,0}}}};
constexpr std::uint64_t exact=9007199254740993ULL;

cf::NumericContract contract(cf::StorageEncoding encoding) {
    cf::NumericContract value;
    value.dtype=cf::DType::UInt64;
    value.channel_order=channels;
    value.clock={"signal.clock",{1,48000},48000};
    value.representation.encoding=encoding;
    return value;
}

cf::View frame(std::span<const std::byte> bytes,cf::StorageEncoding encoding) {
    cf::Stamp stamp;
    stamp.sequence=7;
    stamp.source_sequence=11;
    stamp.generation=2;
    stamp.producer_epoch=3;
    stamp.graph_revision=4;
    stamp.epoch=5;
    stamp.stream_id="source";
    stamp.timestamp_ticks=551;
    stamp.sample_begin=551;
    stamp.sample_count=1;
    stamp.has_sample_interval=true;
    stamp.latency_seconds={1,48000};
    return {stamp,cf::NumericView{contract(encoding),bytes,cf::PlaneLayouts(planes)}};
}

bool immutable_lease_reuses_preallocated_storage() {
    cf::Pool pool(1,{1,16,64,1024,64,64});
    std::uint64_t producer=exact;
    auto input=frame(std::as_bytes(std::span(&producer,1)),cf::StorageEncoding::Native);
    cf::OwnedFrame stored;
    if(pool.retain(input,stored)!=cf::Status::ok)return false;
    producer=0;
    auto copy=stored.with_discontinuity();
    stored={};
    const auto borrowed=copy.view();
    const auto number=copy.number(0);
    return borrowed.stamp.discontinuity && borrowed.stamp.timestamp_ticks==551 && borrowed.stamp.stream_id=="source" &&
        borrowed.stamp.latency_seconds==cf::Ratio{1,48000} && number && std::get<std::uint64_t>(*number)==exact;
}
bool unsigned_silence_uses_valid_width() {
    auto input=contract(cf::StorageEncoding::Native);
    input.representation.normalization=cf::Normalization::UnsignedUnit;
    constexpr auto midpoint=std::uint64_t{1}<<63;
    if(cf::unsigned_silence(input)!=midpoint)return false;
    input.representation.valid_bits=64;
    if(cf::unsigned_silence(input)!=midpoint)return false;
    input.representation.valid_bits=65;
    if(cf::unsigned_silence(input)!=0)return false;
    input.dtype=cf::DType::UInt8;
    input.representation.valid_bits=9;
    return cf::unsigned_silence(input)==0;
}

struct CodecStorage {
    std::array<std::byte,2048> input{},scratch{};
    alignas(8) std::array<std::byte,2048> payload{};
    std::array<char,128> text{};
    std::array<std::uint32_t,8> channels{};
    std::array<cf::PlaneLayout,1> planes{};
    wire::Arena arena() noexcept {return {payload,text,channels,planes};}
};
bool typed_data_preserves_shape_and_lineage() {
    CodecStorage storage;
    constexpr std::array<std::byte,8> payload{std::byte{1},std::byte{0},std::byte{0},std::byte{0},
        std::byte{0},std::byte{0},std::byte{32},std::byte{0}};
    auto source=frame(payload,cf::StorageEncoding::FixedLittleEndian);
    const auto descriptor=*std::get<cf::NumericView>(source.payload).contract;
    const wire::Message message{wire::Kind::Frame,{"graph",7,wire::Direction::Output,0},
        {1,2,3,4,5,6,0},descriptor,source};
    const auto bounds=wire::desktop_limits();
    const auto encoded=wire::encode(message,storage.input,storage.scratch,bounds);
    if(!encoded)return false;
    wire::Message decoded;
    if(!wire::decode(std::span(storage.input).first(encoded.produced),decoded,storage.arena(),bounds))return false;
    const auto& observed=std::get<cf::NumericView>(decoded.frame.payload);
    const auto& stamp=decoded.frame.stamp;
    return observed.contract && observed.contract->dtype==cf::DType::UInt64 &&
        observed.contract->clock.tick_seconds==cf::Ratio{1,48000} &&
        observed.planes.size()==1 && observed.planes[0].offset==0 &&
        stamp.source_sequence==11 && stamp.graph_revision==4 &&
        stamp.latency_seconds==cf::Ratio{1,48000} && decoded.delivery.delivery_generation==5;
}
}
int main() {
    if(!unsigned_silence_uses_valid_width()) {
        std::fputs("Core unsigned silence accepted an invalid effective bit width.\n",stderr);
        return 1;
    }
    if(!immutable_lease_reuses_preallocated_storage()) {
        std::fputs("Core frame lease lost exact value, lifetime, or source stamp.\n",stderr);
        return 1;
    }
    if(typed_data_preserves_shape_and_lineage())return 0;
    std::fputs("Core DATA boundary lost exact frame geometry or lineage.\n",stderr);
    return 1;
}
