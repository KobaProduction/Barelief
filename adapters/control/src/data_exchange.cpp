#include <graph_core/data_exchange.h>
#include <graph_core/packet_stream.h>
#include <graph_core/frame_exchange.h>
#include <graph_core/frame_contract.h>
#include <graph_core/detail/frame_bridge.h>
#include <control/detail/wire_transport.h>
#include <new>
#include <algorithm>
#include <bdsp_protocol/numeric_data_codec.h>
#include <bdsp_protocol/stream_fragments.h>

namespace graph_core::data_exchange {
namespace {
namespace wire=bdsp_protocol::numeric_data;
static_assert(PayloadVersion==wire::PayloadVersion && DeliveryVersion==wire::DeliveryVersion &&
    SubscribeId==wire::SubscribeId && AckId==wire::AckId && EventsId==wire::EventsId &&
    QueryId==wire::QueryId && SnapshotId==wire::SnapshotId && FragmentId==wire::FragmentId &&
    StreamFragmentBytes==bdsp_protocol::StreamFragmentBytes && MaxFrameBytes==bdsp_protocol::MaxFrameBytes);

template<class To,class From> To message(const From& from) noexcept {
    using EndpointType=decltype(To::endpoint);
    using OutputDirection=decltype(EndpointType::direction);
    return {decltype(To::kind)(from.kind),
        {from.endpoint.graph,from.endpoint.node,OutputDirection(from.endpoint.direction),from.endpoint.port},
        {from.envelope.nonce,from.envelope.session,from.envelope.delivery_sequence,from.envelope.delivery_epoch,
            from.envelope.delivery_generation,from.envelope.revision,from.envelope.request},
        from.contract,from.stamp,from.values,
        {from.numeric.storage,from.numeric.planes,from.numeric.actual,from.numeric.ring,from.numeric.coordinates,
            from.numeric.semantic_silence},from.structured,from.history_contract,
        {from.history.filled,from.history.capacity,from.history.ordinal},
        {from.reference.binding,from.reference.contract},from.extensions};
}
template<class To,class From> To convert_limits(const From& from) noexcept {
    return {from.frame,from.message_bytes,from.text_bytes,from.extension_bytes,from.history_rows,from.identity_bytes};
}
wire::Binding read_binding(const void* table,std::size_t index) noexcept {
    const auto& binding=static_cast<const Binding*>(table)[index];
    const auto& endpoint=binding.endpoint;
    return {{binding.reference.binding,binding.reference.contract},
        {endpoint.graph,endpoint.node,wire::Direction(endpoint.direction),endpoint.port},
        binding.stream,binding.contract,binding.history_contract,binding.values};
}
wire::ReferenceContext references(ReferenceContext context) noexcept {
    return {context.nonce,context.session,context.revision,{},
        context.bindings.data(),context.bindings.size(),read_binding};
}
Result result(const wire::Result& encoded) noexcept {
    const auto& r=encoded.required;
    return {encoded.status,{r.wire,r.bytes,r.text,r.channels,r.planes},encoded.produced,encoded.consumed};
}
}
Negotiated negotiate(std::uint16_t local,std::uint16_t peer,std::uint32_t local_features,std::uint32_t peer_features) noexcept {
    const auto result=wire::negotiate(local,peer,local_features,peer_features);
    return {result.payload,result.features};
}
bool supports_encoding(signal_contracts::StorageEncoding encoding) noexcept {
    std::uint8_t symbol=0;
    return wire::symbol_id(encoding,symbol);
}
signal_contracts::DataFrameView Message::frame_view() const noexcept {
    using namespace signal_contracts;
    if(const auto* value=std::get_if<NumericContract>(&contract))
        return {stamp,NumericView{value,numeric.storage,numeric.planes,numeric.actual,numeric.ring,
            numeric.coordinates,numeric.semantic_silence}};
    return {stamp,StructuredView{&std::get<StructuredContract>(contract),structured}};
}
Result measure(const Message& from,const Limits& bounds,ReferenceContext context) noexcept {
    return result(wire::measure(message<wire::Message>(from),convert_limits<wire::Limits>(bounds),references(context)));
}
Result encode(const Message& from,std::span<std::byte> output,std::span<std::byte> scratch,
              const Limits& bounds,ReferenceContext context) noexcept {
    return result(wire::encode(message<wire::Message>(from),output,scratch,convert_limits<wire::Limits>(bounds),references(context)));
}
Result inspect(std::span<const std::byte> input,const Limits& bounds,ReferenceContext context) noexcept {
    return result(wire::inspect(input,convert_limits<wire::Limits>(bounds),references(context)));
}
Result decode(std::span<const std::byte> input,Message& output,Arena storage,
              const Limits& bounds,ReferenceContext context) noexcept {
    wire::Message decoded;
    const auto read=wire::decode(input,decoded,{storage.bytes,storage.text,storage.channels,storage.planes},
        convert_limits<wire::Limits>(bounds),references(context));
    if(read)output=message<Message>(decoded);
    return result(read);
}
FragmentResult encode_fragment(std::span<const std::uint8_t> frame,std::size_t offset,
                               std::span<std::uint8_t> output,std::size_t maximum_chunk) noexcept {
    const auto result=bdsp_protocol::encode_fragment(frame,offset,output,maximum_chunk);
    return {result.status,result.required_bytes,result.written_bytes};
}
Status FrameAssembler::accept(std::span<const std::uint8_t> fragment,
                              std::span<const std::uint8_t>& complete) noexcept {
    return bdsp_protocol::accept_fragment(storage_,total_,received_,fragment,complete);
}
}

namespace graph_core {
namespace {
PacketError packet_error(BDSP::parse_packet_status_t error) noexcept {
    switch(error) {
    case BDSP::PARSE_PACKET_BYTE_OK:return PacketError::Ok;
    case BDSP::PACKET_HANDLER_NOT_SET_ERROR:return PacketError::MissingHandler;
    case BDSP::STREAM_READING_ERROR:return PacketError::ReadError;
    case BDSP::EXCEEDING_THE_MAXIMUM_PACKET_SIZE_ERROR:return PacketError::PacketTooLarge;
    case BDSP::NOT_ENOUGH_RAM_FOR_PACKET_ERROR:return PacketError::InsufficientStorage;
    case BDSP::CHECKSUM_ERROR:return PacketError::Checksum;
    case BDSP::UNSUPPORTED_PROTOCOL_ERROR:return PacketError::UnsupportedProtocol;
    case BDSP::UNKNOWN_READER_ERROR:return PacketError::UnknownReader;
    }
    return PacketError::UnknownReader;
}
}
struct PacketStream::Impl {
    bdsp_protocol::PacketStream wire;
    PacketHandler packet=nullptr;
    PacketErrorHandler error=nullptr;
    void* packet_context=nullptr;
    void* error_context=nullptr;
    Impl(std::span<std::uint8_t> incoming,std::span<std::uint8_t> outgoing):wire(incoming,outgoing){}
    static void on_packet(bdsp_protocol::PacketView event,void* user) {
        auto& self=*static_cast<Impl*>(user);
        self.packet({event.id,event.payload},self.packet_context);
    }
    static void on_error(BDSP::parse_packet_status_t error,void* user) {
        auto& self=*static_cast<Impl*>(user);
        self.error(packet_error(error),self.error_context);
    }
};

PacketStream::PacketStream(std::span<std::uint8_t> incoming,std::span<std::uint8_t> outgoing) noexcept {
    static_assert(sizeof(Impl)<=sizeof(storage_) && alignof(Impl)<=alignof(std::max_align_t));
    ::new (static_cast<void*>(storage_.data())) Impl(incoming,outgoing);
}
PacketStream::~PacketStream() {impl().~Impl();}
PacketStream::Impl& PacketStream::impl() noexcept {
    return *std::launder(reinterpret_cast<Impl*>(storage_.data()));
}
const PacketStream::Impl& PacketStream::impl() const noexcept {
    return *std::launder(reinterpret_cast<const Impl*>(storage_.data()));
}
void PacketStream::set_packet_handler(PacketHandler handler,void* user) noexcept {
    impl().packet=handler;
    impl().packet_context=user;
    impl().wire.set_packet_handler(handler?Impl::on_packet:nullptr,&impl());
}
void PacketStream::set_error_handler(PacketErrorHandler handler,void* user) noexcept {
    impl().error=handler;
    impl().error_context=user;
    impl().wire.set_error_handler(handler?Impl::on_error:nullptr,&impl());
}
frames::Status PacketStream::feed(std::span<const std::uint8_t> bytes) noexcept {
    return frames::Status(impl().wire.feed(bytes));
}
frames::Status PacketStream::enqueue(std::uint8_t id,std::span<const std::uint8_t> bytes) noexcept {
    return frames::Status(impl().wire.enqueue(id,bytes));
}
ByteTransfer PacketStream::flush(ByteTransport& platform) noexcept {
    control::detail::WireTransport transport(platform);
    const auto result=impl().wire.flush(transport);
    return {frames::Status(result.status),result.transferred};
}
void PacketStream::reset() noexcept {impl().wire.reset();}
std::size_t PacketStream::pending_bytes() const noexcept {return impl().wire.pending_bytes();}
bool PacketStream::discard_unstarted_outgoing() noexcept {return impl().wire.discard_unstarted_outgoing();}
std::uint64_t PacketStream::overflow_count() const noexcept {return impl().wire.overflow_count();}
}

namespace graph_core::frame_exchange {
namespace {
signal_contracts::Status copy_numeric_cell(const signal_contracts::NumericView& source,
    signal_contracts::MutableNumericView& target,signal_contracts::ElementIndex index,
    signal_contracts::DType dtype) noexcept {
    std::uint64_t bits=0;
    const auto result=signal_contracts::load_bits(source,index,dtype,bits);
    if(result!=signal_contracts::Status::ok)return result;
    return signal_contracts::store_bits(target,index,dtype,bits);
}
signal_contracts::Status copy_numeric_cells(const signal_contracts::NumericView& source,
    signal_contracts::MutableNumericView& target) noexcept {
    using signal_contracts::Status;
    const auto dtype=target.contract->dtype;
    const auto columns=target.contract->shape.rank==signal_contracts::Rank::Matrix?source.actual[1]:1;
    for(std::size_t plane=0;plane<source.planes.size();++plane)
        for(std::size_t row=0;row<source.actual[0];++row)
            for(std::size_t column=0;column<columns;++column){
                const auto result=copy_numeric_cell(source,target,{plane,row,column},dtype);
                if(result!=Status::ok)return result;
            }
    return Status::ok;
}
}
frames::Status convert_numeric_storage(const frames::NumericView& input,const frames::NumericContract& output,
                                      std::span<std::byte> destination) noexcept {
    namespace sc=signal_contracts;
    std::array<sc::PlaneLayout,128> planes;
    frames::detail::WireView projection;
    const auto status=projection.assign(frames::View{{},input},planes);
    if(status!=sc::Status::ok)return frames::Status(status);
    const auto& source=std::get<sc::NumericView>(projection.frame.payload);
    const auto contract=frames::detail::wire_contract(output);
    sc::MutableNumericView target{&contract,destination,source.planes,source.actual,source.ring,source.coordinates};
    return frames::Status(copy_numeric_cells(source,target));
}
Negotiated negotiate(std::uint16_t local,std::uint16_t peer,std::uint32_t local_features,
                      std::uint32_t peer_features) noexcept {
    const auto result=data_exchange::negotiate(local,peer,local_features,peer_features);
    return {result.payload,result.features};
}
bool supports_encoding(frames::StorageEncoding value) noexcept {
    return data_exchange::supports_encoding(signal_contracts::StorageEncoding(value));
}
FragmentResult encode_fragment(std::span<const std::uint8_t> frame,std::size_t offset,
                               std::span<std::uint8_t> output,std::size_t maximum_chunk) noexcept {
    const auto result=data_exchange::encode_fragment(frame,offset,output,maximum_chunk);
    return {frames::Status(result.status),result.required_bytes,result.written_bytes};
}
frames::Status FrameAssembler::accept(std::span<const std::uint8_t> fragment,
                                      std::span<const std::uint8_t>& complete) noexcept {
    return frames::Status(bdsp_protocol::accept_fragment(storage_,total_,received_,fragment,complete));
}
namespace {
namespace wire=bdsp_protocol::numeric_data;
namespace sc=signal_contracts;
namespace bridge=frames::detail;
wire::Endpoint endpoint(const Endpoint& value) noexcept {
    return {value.graph,value.node,wire::Direction(value.direction),value.port};
}
wire::Limits limits(const Limits& value) noexcept {
    return {bridge::wire_limits(value.frame),value.message_bytes,value.text_bytes,value.extension_bytes,
        value.history_rows,value.identity_bytes};
}
wire::Binding read_binding(const void* table,std::size_t index) noexcept {
    const auto& value=static_cast<const Binding*>(table)[index];
    return {{value.reference.binding,value.reference.contract},endpoint(value.endpoint),value.stream,
        bridge::wire_contract(value.contract),bridge::wire_contract(value.history_contract),
        sc::ValueDomain(value.values)};
}
wire::ReferenceContext context(const ReferenceContext& value) noexcept {
    return {value.nonce,value.session,value.revision,{},value.bindings.data(),value.bindings.size(),read_binding};
}
Result result(const wire::Result& value) noexcept {
    const auto& r=value.required;
    return {frames::Status(value.status),{r.wire,r.bytes,r.text,r.channels,r.planes},value.produced,value.consumed};
}
template<class To,class From> To delivery(const From& value) noexcept {
    return {value.nonce,value.session,value.delivery_sequence,value.delivery_epoch,value.delivery_generation,
        value.revision,value.request};
}
struct FrameProjection {
    wire::Message output;
    bridge::WireView view;
    std::array<sc::PlaneLayout,16> layout;
    sc::Status assign_payload(const frames::View&) noexcept;
    sc::Status assign(const Message&) noexcept;
};
sc::Status FrameProjection::assign_payload(const frames::View& source) noexcept {
    const auto status=view.assign(source,layout);
    if(status!=sc::Status::ok)return status;
    if(!sc::same_contract(output.contract,view.contract))return sc::Status::incompatible_contract;
    if(const auto* value=std::get_if<sc::NumericView>(&view.frame.payload)) {
        output.numeric={value->storage,value->planes,value->actual,value->ring,value->coordinates,value->semantic_silence};
    } else {
        output.structured=std::get<sc::StructuredView>(view.frame.payload).bytes;
    }
    return sc::Status::ok;
}
sc::Status FrameProjection::assign(const Message& value) noexcept {
    output.kind=wire::Kind(value.kind);
    output.endpoint=endpoint(value.endpoint);
    output.envelope=delivery<wire::Envelope>(value.delivery);
    output.contract=bridge::wire_contract(value.contract);
    output.stamp=bridge::wire_stamp(value.frame.stamp);
    output.values=sc::ValueDomain(value.values);
    output.history_contract=bridge::wire_contract(value.history_contract);
    output.history={value.history.filled,value.history.capacity,value.history.ordinal};
    output.reference={value.reference.binding,value.reference.contract};
    output.extensions=value.extensions;
    return output.has_payload()?assign_payload(value.frame):sc::Status::ok;
}
void copy_layout(frames::View& view,std::span<const sc::PlaneLayout> source,
                 std::span<frames::PlaneLayout> destination) noexcept {
    if(auto* value=std::get_if<frames::NumericView>(&view.payload)) {
        for(std::size_t i=0;i<source.size();++i)destination[i]={source[i].offset,source[i].stride_bytes};
        value->planes=frames::PlaneLayouts(destination.first(source.size()));
    }
}
Message receive(const wire::Message& source,std::span<frames::PlaneLayout> planes) noexcept {
    auto frame=bridge::own_view(source.frame_view());
    copy_layout(frame,source.numeric.planes,planes);
    return {Kind(source.kind),{source.endpoint.graph,source.endpoint.node,Direction(source.endpoint.direction),source.endpoint.port},
        delivery<Delivery>(source.envelope),bridge::own_contract(source.contract),frame,
        frames::ValueDomain(source.values),bridge::own_contract(source.history_contract),
        {source.history.filled,source.history.capacity,source.history.ordinal},
        {source.reference.binding,source.reference.contract},source.extensions};
}
}
Result measure(const Message& value,const Limits& bounds,ReferenceContext references) noexcept {
    FrameProjection encoded;
    const auto projected=encoded.assign(value);
    if(projected!=sc::Status::ok)return {frames::Status(projected)};
    return result(wire::measure(encoded.output,limits(bounds),context(references)));
}
Result encode(const Message& value,std::span<std::byte> output,std::span<std::byte> scratch,
              const Limits& bounds,ReferenceContext references) noexcept {
    FrameProjection encoded;
    const auto projected=encoded.assign(value);
    if(projected!=sc::Status::ok)return {frames::Status(projected)};
    return result(wire::encode(encoded.output,output,scratch,limits(bounds),context(references)));
}
Result decode(std::span<const std::byte> input,Message& output,Arena arena,
              const Limits& bounds,ReferenceContext references) noexcept {
    std::array<sc::PlaneLayout,16> planes;
    wire::Message decoded;
    const auto layout=std::span(planes).first(std::min(planes.size(),arena.planes.size()));
    const auto received=wire::decode(input,decoded,{arena.bytes,arena.text,arena.channels,layout},
        limits(bounds),context(references));
    if(received)output=receive(decoded,arena.planes);
    return result(received);
}
}

