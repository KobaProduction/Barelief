#include <embedded_support/session.h>
#include <algorithm>
#include <graph_core/frame_contract.h>
namespace embedded_support {
namespace {
bool terminal(Status s) noexcept {return s!=Status::ok && s!=Status::would_block;}
}
namespace frames=graph_core::frames;
namespace nd=graph_core::frame_exchange;
NumericSession::NumericSession(Role role,const NumericSessionBinding& binding,NumericSessionBuffers buffers,nd::Limits limits,
    PacketSender sender,void* sender_user,std::size_t packet_payload_capacity) noexcept
    :role_(role),sender_(sender),sender_user_(sender_user),packet_payload_capacity_(packet_payload_capacity),binding_(binding),buffers_(buffers),limits_(limits),packets_(buffers.packet_in,buffers.packet_out),assembler_(buffers.assembly) {
    packets_.set_packet_handler([](graph_core::PacketView packet,void* user){static_cast<NumericSession*>(user)->packet(packet);},this);
}
Status NumericSession::validate_binding(const frames::NumericContract*& numeric) const noexcept {
    const auto& b=binding_;
    numeric=std::get_if<frames::NumericContract>(&b.binding.contract);
    if(b.negotiated.payload!=nd::PayloadVersion || !(b.negotiated.features&unsigned(nd::Feature::Numeric)) ||
       !b.nonce || !b.session || !b.publisher_epoch || !b.binding.reference.binding || !b.binding.reference.contract || b.binding.endpoint.graph.empty() || b.binding.endpoint.node<0 ||
       b.binding.stream.empty() || (!sender_ && buffers_.read.empty()) ||
       frames::validate_contract(b.binding.contract,limits_.frame)!=frames::Status::ok ||
       !numeric || !nd::supports_encoding(numeric->representation.encoding) ||
       (role_==Role::publisher && (buffers_.transmit_frame.size()<limits_.message_bytes || buffers_.encode_scratch.size()<limits_.message_bytes)))
        return Status::incompatible_contract;
    return Status::ok;
}
Status NumericSession::validate_buffers() const noexcept {
    if(packet_payload_capacity_<=8 || packet_payload_capacity_>65535)return Status::invalid_argument;
    const auto chunk=std::min(graph_core::frame_exchange::StreamFragmentBytes,packet_payload_capacity_-8);
    const auto fragment=std::min(limits_.message_bytes,chunk)+8;
    if(!limits_.message_bytes || limits_.message_bytes>nd::MaxFrameBytes ||
       buffers_.fragment.size()<fragment || (!sender_ && (buffers_.packet_in.size()<fragment+4 ||
       buffers_.packet_out.size()<2*fragment+16)) || (role_==Role::subscriber && buffers_.assembly.size()<limits_.message_bytes))
        return Status::buffer_too_small;
    return Status::ok;
}
Status NumericSession::validate_marker(const frames::NumericContract& numeric) const noexcept {
    const auto& b=binding_;
    nd::Message marker;marker.kind=nd::Kind::Unavailable;marker.contract=b.binding.contract;marker.endpoint=b.binding.endpoint;
    marker.frame.stamp.available=false;marker.frame.stamp.stream_id=b.binding.stream;marker.values=b.binding.values;
    marker.delivery={b.nonce,b.session,1,b.publisher_epoch,0,b.revision,0};marker.reference=b.binding.reference;
    const auto metadata=nd::measure(marker,limits_,{b.nonce,b.session,b.revision,std::span(&b.binding,1)});
    if(!metadata)return Status(metadata.status);
    if(role_==Role::subscriber && (buffers_.decode.text.size()<metadata.required.text ||
       buffers_.decode.channels.size()<metadata.required.channels || buffers_.decode.planes.size()<numeric.channel_order.size()))
        return Status::buffer_too_small;
    return Status::ok;
}
Status NumericSession::begin() noexcept {
    stop();
    const frames::NumericContract* numeric=nullptr;
    auto status=validate_binding(numeric);if(status!=Status::ok)return fail(status);
    status=validate_buffers();if(status!=Status::ok)return fail(status);
    status=validate_marker(*numeric);if(status!=Status::ok)return fail(status);
    sequence_=binding_.initial_delivery_sequence;
    state_=SessionState::ready;return Status::ok;
}
void NumericSession::stop() noexcept {
    packets_.reset();assembler_.reset();tx_size_=tx_offset_=0;sequence_=received_=0;gap_=true;
    state_=SessionState::stopped;last_=Status::ok;
}
Status NumericSession::fail(Status s) noexcept {
    packets_.reset();assembler_.reset();tx_size_=tx_offset_=0;state_=SessionState::failed;return last_=s;
}
bool NumericSession::matches(const nd::Message& m) const noexcept {
    const auto& b=binding_.binding;
    return (m.kind==nd::Kind::Frame || m.kind==nd::Kind::Unavailable) && m.endpoint.graph==b.endpoint.graph &&
        m.endpoint.node==b.endpoint.node && m.endpoint.direction==b.endpoint.direction && m.endpoint.port==b.endpoint.port &&
        m.frame.stamp.stream_id==b.stream && m.values==b.values && frames::same_contract(m.contract,b.contract);
}
void NumericSession::stamp_outgoing(nd::Message& message) const noexcept {
    message.delivery.nonce=binding_.nonce;
    message.delivery.session=binding_.session;
    message.delivery.revision=binding_.revision;
    message.delivery.delivery_epoch=binding_.publisher_epoch;
    message.delivery.delivery_sequence=sequence_+1;
    message.frame.stamp.discontinuity|=gap_;
    message.reference=binding_.binding.reference;
}
Status NumericSession::publish(const nd::Message& input) noexcept {
    if(role_!=Role::publisher || state_!=SessionState::ready)return Status::unavailable;
    if(!matches(input))return Status::incompatible_contract;
    if(tx_size_ || packets_.pending_bytes()) {
        ++dropped_;gap_=true;return input.frame.stamp.available?Status::overflow:fail(Status::overflow);
    }
    if(sequence_==UINT64_MAX)return fail(Status::exhausted);
    auto m=input;stamp_outgoing(m);
    return encode_outgoing(m);
}
Status NumericSession::encode_outgoing(const nd::Message& message) noexcept {
    const nd::ReferenceContext context{binding_.nonce,binding_.session,binding_.revision,std::span(&binding_.binding,1)};
    auto result=nd::encode(message,std::as_writable_bytes(buffers_.transmit_frame),std::as_writable_bytes(buffers_.encode_scratch),limits_,context);
    if(!result)return Status(result.status);
    ++sequence_;tx_size_=result.produced;tx_offset_=0;gap_=false;return pump();
}
Status NumericSession::pump() noexcept {
    if(!tx_size_ || packets_.pending_bytes())return Status::ok;
    auto result=graph_core::frame_exchange::encode_fragment(buffers_.transmit_frame.first(tx_size_),tx_offset_,buffers_.fragment,
        std::min(graph_core::frame_exchange::StreamFragmentBytes,packet_payload_capacity_-8));
    if(!result)return fail(Status(result.status));
    const auto fragment=buffers_.fragment.first(result.written_bytes);
    auto s=sender_?sender_(sender_user_,nd::FragmentId,fragment):Status(packets_.enqueue(nd::FragmentId,fragment));
    if(s==Status::would_block)return s;
    if(s!=Status::ok)return fail(s);
    tx_offset_+=result.written_bytes-8;if(tx_offset_==tx_size_)tx_size_=tx_offset_=0;return Status::ok;
}
Status NumericSession::accept_packet(graph_core::PacketView incoming) noexcept {
    if(!sender_ || state_==SessionState::stopped)return Status::unavailable;
    if(state_==SessionState::failed)return last_;
    packet(incoming);return state_==SessionState::failed?last_:Status::ok;
}
Status NumericSession::accept_platform_packet(graph_core::PacketView incoming) noexcept {
    return accept_packet({incoming.id,incoming.payload});
}
Status NumericSession::drain_packets() noexcept {
    if(!sender_ || state_==SessionState::stopped)return Status::unavailable;
    if(state_==SessionState::failed)return last_;
    return pump();
}
bool NumericSession::accepts_envelope(const nd::Message& message) const noexcept {
    return matches(message) && message.delivery.nonce==binding_.nonce &&
        message.delivery.session==binding_.session && message.delivery.revision==binding_.revision &&
        message.delivery.delivery_epoch==binding_.publisher_epoch && message.delivery.delivery_sequence;
}
void NumericSession::accept_message(nd::Message& message) noexcept {
    if(!accepts_envelope(message)){fail(Status::incompatible_contract);return;}
    if(message.delivery.delivery_sequence<=received_)return;
    message.frame.stamp.discontinuity|=gap_ || (received_ && message.delivery.delivery_sequence-received_!=1);
    received_=message.delivery.delivery_sequence;gap_=!message.frame.stamp.available;
    if(handler_)handler_(user_,message);
}
void NumericSession::accept_fragment(std::span<const std::uint8_t> payload) noexcept {
    std::span<const std::uint8_t> complete;auto s=Status(assembler_.accept(payload,complete));
    if(s==Status::would_block)return;
    if(s!=Status::ok){fail(s);return;}
    decode_complete(complete);
}
void NumericSession::packet(graph_core::PacketView packet) noexcept {
    if(state_!=SessionState::ready)return;
    if(packet.payload.size()>packet_payload_capacity_){fail(Status::buffer_too_small);return;}
    if(role_!=Role::subscriber || packet.id!=nd::FragmentId){fail(Status::malformed);return;}
    accept_fragment(packet.payload);
}
void NumericSession::decode_complete(std::span<const std::uint8_t> complete) noexcept {
    nd::Message message;const nd::ReferenceContext context{binding_.nonce,binding_.session,binding_.revision,std::span(&binding_.binding,1)};
    auto result=nd::decode(std::as_bytes(complete),message,buffers_.decode,limits_,context);
    if(!result){fail(Status(result.status));return;}
    accept_message(message);
}
Status NumericSession::read_packets(graph_core::ByteTransport& transport) noexcept {
    auto read=transport.read(buffers_.read);if(read.transferred>buffers_.read.size())return fail(Status::invalid_argument);
    if(read.transferred){const auto status=Status(packets_.feed(buffers_.read.first(read.transferred)));
        if(state_==SessionState::failed)return last_;
        if(terminal(status))return fail(status);
    }
    if(terminal(Status(read.status)))return fail(Status(read.status));
    return Status::ok;
}
Status NumericSession::poll(graph_core::ByteTransport& transport) noexcept {
    if(sender_ || state_==SessionState::stopped)return Status::unavailable;
    if(state_==SessionState::failed)return last_;
    if(transport.state()!=graph_core::TransportState::Connected)return fail(Status::disconnected);
    const auto status=pump();if(terminal(status))return status;
    const auto sent=packets_.flush(transport);if(terminal(Status(sent.status)))return fail(Status(sent.status));
    return read_packets(transport);
}
Status DeliveryFencedRuntime::apply(graph_core::PreparedExecution&& prepared) {
    const auto status=executor_.apply(std::move(prepared));if(status==Status::ok && fence_)fence_(user_);return status;
}
Status DeliveryFencedRuntime::shutdown(){const auto status=executor_.shutdown();if(status==Status::ok && fence_)fence_(user_);return status;}
}
