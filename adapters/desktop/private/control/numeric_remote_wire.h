#pragma once
#include <pipeline/session_frame_access.h>
#include <graph_core/control_exchange.h>
#include <pipeline/numeric_delivery.h>
#include <graph_core/frame_exchange.h>
#include <deque>
#include <set>
#include <bit>
#include <limits>
#include <atomic>
#include <memory>
#include <new>
#include <algorithm>

namespace pipeline::remote_numeric {
namespace nd=graph_core::frame_exchange;
namespace frames=graph_core::frames;
namespace nc=graph_core::control_exchange;
using frames::Status;
inline constexpr std::size_t MaxBindings=128,QueueSize=8;
inline constexpr std::size_t OrdinaryQueueSize=32;
inline constexpr std::uint16_t RowMetadataTag=1024;
inline std::uint64_t number(std::span<const std::uint8_t> bytes,std::size_t at,unsigned width) {
    if(at>bytes.size()||width>bytes.size()-at)return 0;
    std::uint64_t value=0;for(unsigned i=0;i<width;++i)value|=std::uint64_t(bytes[at+i])<<(8*i);return value;
}
inline void put(std::span<std::byte> bytes,std::size_t at,std::uint64_t value,unsigned width) {
    for(unsigned i=0;i<width;++i)bytes[at+i]=std::byte(value>>(8*i));
}
inline frames::DataContract wire_contract(frames::DataContract value) {
    if(auto* n=std::get_if<frames::NumericContract>(&value))
        if(n->representation.encoding==frames::StorageEncoding::Native)
            n->representation.encoding=frames::StorageEncoding::FixedLittleEndian;
    return value;
}
inline frames::NumericContract compact_contract(frames::NumericContract value) {
    value.semantic=value.history_element;value.history_element=frames::Semantic::Numeric;
    if(value.shape.rank==frames::Rank::Matrix){
        value.shape={frames::Rank::Vector,{value.shape.axes[1],frames::Axis::None},{value.shape.extents[1],frames::ExtentBounds{}}};
        value.coordinates={value.coordinates[1],frames::AxisCoordinates{}};
    }else if(value.shape.rank==frames::Rank::Vector){
        value.shape={frames::Rank::Scalar,{frames::Axis::None,frames::Axis::None},{frames::ExtentBounds{},frames::ExtentBounds{}}};
        value.coordinates={frames::AxisCoordinates{},frames::AxisCoordinates{}};
    }
    return value;
}
struct ArenaBudget {
    static constexpr std::size_t MaximumBytes=192*1024*1024;
    const std::size_t maximum;
    std::atomic<std::size_t> used{0};
    explicit ArenaBudget(std::size_t bytes=MaximumBytes):maximum(std::min(bytes,MaximumBytes)){}
};
struct ArenaLease {
    std::shared_ptr<ArenaBudget> budget;
    std::size_t bytes=0;
    ~ArenaLease(){if(budget)budget->used.fetch_sub(bytes,std::memory_order_relaxed);}
};
struct Arena {
    static constexpr std::size_t Slots=16;
    // Selected renderer owners + ordinary Host/endpoint queues + History row
    // and cold-snapshot queues at both boundaries + one replacement slot.
    // The endpoint cold state and snapshot queue share the same frame owners.
    static constexpr std::size_t DeliveryReserve=2*OrdinaryQueueSize+4*QueueSize+1;
    std::shared_ptr<ArenaLease> lease;
    frames::Limits limits;
    const std::size_t slot_count;
    frames::Pool pool;
    explicit Arena(frames::Limits l,std::size_t arena_slot_count=Slots,std::shared_ptr<ArenaLease> charge={}):
        lease(std::move(charge)),limits(l),slot_count(arena_slot_count),pool(slot_count,l){}
    static std::shared_ptr<ArenaLease> reserve_lease(std::size_t bytes,const std::shared_ptr<ArenaBudget>& budget) {
        const auto maximum=budget->maximum;
        auto used=budget->used.load(std::memory_order_relaxed);
        do {if(used>maximum-bytes)return {};}
        while(!budget->used.compare_exchange_weak(used,used+bytes,std::memory_order_relaxed));
        std::shared_ptr<ArenaLease> charge;
        try {charge=std::make_shared<ArenaLease>();}
        catch(const std::bad_alloc&){budget->used.fetch_sub(bytes,std::memory_order_relaxed);return {};}
        charge->budget=budget;
        charge->bytes=bytes;
        return charge;
    }
    static std::shared_ptr<Arena> prepare(frames::Limits l,std::size_t selected,
        const std::shared_ptr<ArenaBudget>& budget) {
        if(!budget||selected>MaxBindings)return {};
        const auto arena_slot_count=selected+DeliveryReserve;
        const auto bytes=frames::Pool::reservation_bytes(arena_slot_count,l);
        if(!bytes || *bytes>budget->maximum)return {};
        // Charge survives through all contexts retaining this generation. Failed
        // cold allocations roll it back; no pool grows while DATA is processed.
        auto charge=reserve_lease(*bytes,budget);
        if(!charge)return {};
        try {return std::make_shared<Arena>(l,arena_slot_count,std::move(charge));}
        catch(const std::bad_alloc&){return {};}
    }
    static std::shared_ptr<Arena> prepare_rebind(frames::Limits l,std::size_t selected,
        const std::shared_ptr<ArenaBudget>& budget,const std::shared_ptr<Arena>& current) {
        if(selected>MaxBindings)return {};
        if(reusable(l,selected,budget,current))return current;
        return prepare(l,selected,budget);
    }
    static bool reusable(frames::Limits l,std::size_t selected,const std::shared_ptr<ArenaBudget>& budget,
                         const std::shared_ptr<Arena>& current) {
        return current&&current->lease&&current->lease->budget==budget&&
            current->slot_count>=selected+DeliveryReserve&&
            current->limits.max_planes==l.max_planes&&current->limits.max_elements==l.max_elements&&
            current->limits.max_payload_bytes==l.max_payload_bytes&&current->limits.max_metadata_bytes==l.max_metadata_bytes&&
            current->limits.max_string_bytes==l.max_string_bytes&&current->limits.max_coordinate_bytes==l.max_coordinate_bytes;
    }
};
inline bool snapshot_shape(const frames::NumericContract& contract) noexcept {
    return contract.shape.rank==frames::Rank::Matrix || (contract.shape.rank==frames::Rank::Vector && contract.semantic==frames::Semantic::History);
}
struct Binding {
    std::shared_ptr<const NumericDeliveryContext> context;
    domain::OwnedProcessingContract wire_owner;
    std::string stream;
    std::uint32_t id=0;
    bool acknowledged=false;
    bool ring=false; // Learned from explicit ring events/snapshots, never from a descriptive tag.
    bool sent=false;
    std::uint64_t sent_at=0;
    nd::Binding view() const {
        nd::Binding b;b.reference={id,1};const auto& e=context->endpoint;
        b.endpoint={e.graph_id,e.node,e.direction==pipeline::PortDirection::Input?nd::Direction::Input:nd::Direction::Output,e.port};
        b.stream=stream;b.contract=frames::describe(wire_owner);
        if(const auto* n=std::get_if<frames::NumericContract>(&b.contract);n&&snapshot_shape(*n)) {
            b.history_contract=*n;
        }
        return b;
    }
};
inline Status make_binding(const EndpointIdentity& endpoint,const domain::OwnedProcessingContract& contract,
    std::uint32_t id,const std::shared_ptr<Arena>& arena,Binding& out) {
    if(!contract||!id||endpoint.graph_id.empty()||endpoint.node<0)return Status::invalid_argument;
    auto context=std::make_shared<NumericDeliveryContext>();context->endpoint=endpoint;
    context->contract=pipeline::own_session_contract(contract);context->retention_owner=arena;
    Binding next;next.context=std::move(context);next.id=id;
    next.stream="port."+std::to_string(endpoint.node)+"."+(endpoint.direction==pipeline::PortDirection::Input?"in.":"out.")+std::to_string(endpoint.port);
    auto status=frames::own_contract(wire_contract(frames::describe(contract)),arena->limits,
        arena->limits.max_metadata_bytes,next.wire_owner);
    if(status!=frames::Status::ok)return Status(status);
    out=std::move(next);return Status::ok;
}
inline nd::Message handshake(const Binding& b,std::uint64_t nonce,std::uint64_t session,std::uint64_t revision,std::uint64_t epoch) {
    nd::Message m;m.kind=nd::Kind::Unavailable;m.contract=frames::describe(b.wire_owner);m.endpoint=b.view().endpoint;
    m.frame.stamp.available=false;m.frame.stamp.stream_id=b.stream;
    m.delivery={nonce,session,1,epoch,0,revision,b.id};
    return m;
}
struct CodecStorage {
    nd::Limits limits=nd::desktop_limits();
    std::vector<std::byte> wire,scratch,projection;
    std::vector<std::max_align_t> arena_storage;
    std::vector<char> text;
    std::vector<std::uint32_t> channels;
    std::vector<frames::PlaneLayout> planes;
    std::vector<std::uint8_t> assembly_storage,fragment;
    nd::FrameAssembler assembler;
    std::vector<nd::Binding> references;
    std::size_t wire_bytes=0,wire_offset=0;
    std::uint8_t wire_kind=nd::EventsId;
    explicit CodecStorage(nd::Limits l=nd::desktop_limits()):limits(l),wire(l.message_bytes),scratch(l.message_bytes),
        projection(l.frame.max_payload_bytes),arena_storage((l.message_bytes+sizeof(std::max_align_t)-1)/sizeof(std::max_align_t)),
        text(l.text_bytes),channels(2*l.frame.max_planes),planes(l.frame.max_planes),assembly_storage(l.message_bytes),
        fragment(nd::StreamFragmentBytes+8),assembler(assembly_storage) {references.reserve(MaxBindings);}
    nd::ReferenceContext reference_context(const std::deque<Binding>& bindings,std::uint64_t nonce,std::uint64_t session,std::uint64_t revision) {
        references.clear();for(const auto& b:bindings)if(b.acknowledged)references.push_back(b.view());
        return {nonce,session,revision,references};
    }
    Status decode(std::span<const std::uint8_t> bytes,nd::Message& message,nd::ReferenceContext context={}) {
        nd::Arena arena{{reinterpret_cast<std::byte*>(arena_storage.data()),limits.message_bytes},text,channels,planes};
        return Status(nd::decode(std::as_bytes(bytes),message,arena,limits,context).status);
    }
    Status encode(const nd::Message& message,std::uint8_t kind,nd::ReferenceContext context={}) {
        if(wire_bytes)return Status::would_block;
        const auto result=nd::encode(message,wire,scratch,limits,context);if(!result)return Status(result.status);
        wire_bytes=result.produced;wire_offset=0;wire_kind=kind;return Status::ok;
    }
    Status flush_fragment(nc::Session& session,std::span<const std::uint8_t> raw,std::size_t chunk) {
        if(wire_kind!=nd::EventsId&&wire_kind!=nd::SnapshotId&&wire_kind!=nd::QueryId)return Status::exhausted;
        const auto fragment_result=nd::encode_fragment(raw,wire_offset,fragment,chunk);
        if(!fragment_result)return Status(fragment_result.status);
        const auto result=session.send_packet(nd::FragmentId,std::span(fragment).first(fragment_result.written_bytes));
        if(result==Status::ok)wire_offset+=std::min(chunk,wire_bytes-wire_offset);
        return result;
    }
    Status flush(nc::Session& session) {
        if(!wire_bytes)return Status::ok;
        Status result;
        const auto raw=std::span(reinterpret_cast<const std::uint8_t*>(wire.data()),wire_bytes);
        const auto capacity=session.packet_payload_capacity();
        if(capacity<=8)return Status::invalid_argument;
        const auto chunk=std::min(nd::StreamFragmentBytes,capacity-8);
        if(wire_bytes<=capacity)result=session.send_packet(wire_kind,raw);
        else result=flush_fragment(session,raw,chunk);
        if(result==Status::ok&&(wire_bytes<=capacity||wire_offset==wire_bytes))wire_bytes=wire_offset=0;
        return result;
    }
    void reset() {wire_bytes=wire_offset=0;assembler.reset();references.clear();}
    Status project(const frames::NumericView& input,frames::NumericView& output) {
        if(!input.contract||input.storage.size()>projection.size())return Status::exhausted;
        output=input;
        output.contract=std::get<frames::NumericContract>(wire_contract(*input.contract));
        if(input.contract->representation.encoding!=frames::StorageEncoding::Native)return Status::ok;
        return project_storage(input,output);
    }
    Status project_storage(const frames::NumericView& input,frames::NumericView& output) {
        if(input.storage.size()>projection.size())return Status::exhausted;
        auto storage=std::span(projection).first(input.storage.size());
        std::copy(input.storage.begin(),input.storage.end(),storage.begin());
        output.storage=storage;
        if constexpr(std::endian::native==std::endian::big)
            return Status(nd::convert_numeric_storage(input,*output.contract,storage));
        return Status::ok;
    }
    Status restore_history_contract(nd::Message& message,frames::DataContract& original) {
        if(message.kind!=nd::Kind::HistoryRow)return Status::ok;
        const auto* history=std::get_if<frames::NumericContract>(&original);
        if(!history||!frames::same_contract(wire_contract(original),message.history_contract))
            return Status::incompatible_contract;
        message.history_contract=*history;
        original=compact_contract(*history);
        return Status::ok;
    }
    Status restore_numeric_payload(nd::Message& message,frames::NumericView& payload,
                                   const frames::NumericContract& original) {
        const auto source=payload;
        payload.contract=original;
        if constexpr(std::endian::native==std::endian::big) {
            if(message.has_payload()&&original.representation.encoding==frames::StorageEncoding::Native)
                return project_storage(source,payload);
        }
        return Status::ok;
    }
    Status restore(nd::Message& message,const Binding& binding) {
        auto original=FrameLeaseAccess::contract(binding.context->contract);
        const auto status=restore_history_contract(message,original);
        if(status!=Status::ok)return status;
        if(!frames::same_contract(wire_contract(original),message.contract))return Status::incompatible_contract;
        message.contract=original;
        if(const auto* numeric=std::get_if<frames::NumericContract>(&original))
            if(auto* payload=std::get_if<frames::NumericView>(&message.frame.payload))
                return restore_numeric_payload(message,*payload,*numeric);
        return Status::ok;
    }
};
using Queued=std::variant<DeliveredNumericFrame,DeliveredNumericHistoryRow>;
enum class EnqueueResult { Appended, Replaced, Overflow };
// Transport queues preserve order. Overflow rejects the new frame and records
// the exact endpoint whose next admitted frame must carry a discontinuity.
using DeliveryLosses=std::set<EndpointIdentity>;
inline void mark_recovered_delivery(Queued& owned,DeliveryLosses& losses,const EndpointIdentity& endpoint) {
    if(!losses.erase(endpoint))return;
    auto& target=std::holds_alternative<DeliveredNumericFrame>(owned)
        ?std::get<DeliveredNumericFrame>(owned):std::get<DeliveredNumericHistoryRow>(owned).compact;
    if(target.frame)target.frame=target.frame.with_discontinuity();
}
inline EnqueueResult enqueue_delivery(std::deque<Queued>& queue,const Queued& value,DeliveryLosses& losses) {
    const bool ordinary=std::holds_alternative<DeliveredNumericFrame>(value);
    const auto& delivered=ordinary?std::get<DeliveredNumericFrame>(value):std::get<DeliveredNumericHistoryRow>(value).compact;
    if(!delivered.context)return EnqueueResult::Overflow;
    const auto& endpoint=delivered.context->endpoint;
    const auto same_kind=[&](const auto& entry){return std::holds_alternative<DeliveredNumericFrame>(entry)==ordinary;};
    if(std::count_if(queue.begin(),queue.end(),same_kind)>= (ordinary?OrdinaryQueueSize:QueueSize)) {
        losses.insert(endpoint);return EnqueueResult::Overflow;
    }
    auto owned=value;
    mark_recovered_delivery(owned,losses,endpoint);
    queue.push_back(std::move(owned));return EnqueueResult::Appended;
}
inline void snapshot_history(nd::Message& message,const DeliveredNumericFrame& frame,
                             std::uint64_t ordinal,std::uint64_t filled_count,bool explicit_history) {
    if(explicit_history)if(const auto* contract=std::get_if<frames::NumericContract>(&message.contract))
        message.history={filled_count,contract->shape.extents[0].maximum,ordinal};
    if(!frame.frame)return;
    const auto candidate=FrameLeaseAccess::lease(frame.frame).view();
    if(const auto* value=std::get_if<frames::NumericView>(&candidate.payload);value && value->ring.capacity)
        message.history={filled_count,value->ring.capacity,ordinal};
}
inline void assign_projected_snapshot(nd::Message& message,const frames::View& view,
                                      const frames::NumericView& input,
                                      const frames::NumericView& projected,
                                      const Binding& binding,std::uint64_t ordinal,std::uint64_t filled_count) {
    message.kind=input.ring.capacity?nd::Kind::Snapshot:nd::Kind::Frame;
    message.frame.stamp=view.stamp;
    if(message.frame.stamp.stream_id.empty())message.frame.stamp.stream_id=binding.stream;
    message.delivery.delivery_generation=message.frame.stamp.generation;
    message.contract=*projected.contract;
    message.frame.payload=projected;
    if(projected.ring.capacity)message.history={filled_count,projected.ring.capacity,ordinal};
    else message.history={};
}
inline Status encode_snapshot_payload(CodecStorage& codec,nd::Message& message,const DeliveredNumericFrame& frame,
                                      const Binding& binding,std::uint64_t ordinal,std::uint64_t filled_count,
                                      std::uint8_t packet_kind) {
    const auto view=FrameLeaseAccess::lease(frame.frame).view();
    const auto* input=std::get_if<frames::NumericView>(&view.payload);
    if(!input||!input->contract)return Status::incompatible_contract;
    frames::NumericView projected;
    const auto status=codec.project(*input,projected);
    if(status!=Status::ok)return status;
    assign_projected_snapshot(message,view,*input,projected,binding,ordinal,filled_count);
    return codec.encode(message,packet_kind);
}
inline Status encode_snapshot(CodecStorage& codec,const DeliveredNumericFrame& frame,const Binding& binding,
    std::uint64_t nonce,std::uint64_t session,std::uint64_t revision,std::uint64_t sequence,std::uint64_t request,
    std::uint64_t epoch,std::uint64_t ordinal,std::uint64_t filled_count,std::uint8_t packet_kind=nd::SnapshotId,bool explicit_history=true) {
    nd::Message m=handshake(binding,nonce,session,revision,epoch);m.delivery.delivery_sequence=sequence;m.delivery.request=request;
    snapshot_history(m,frame,ordinal,filled_count,explicit_history);
    if(!frame.frame||frame.status!=SessionStatus::ok)return codec.encode(m,packet_kind);
    return encode_snapshot_payload(codec,m,frame,binding,ordinal,filled_count,packet_kind);
}
inline Status retain_snapshot(nd::Message& message,const Binding& binding,CodecStorage& codec,
    const std::shared_ptr<Arena>& arena,DeliveredNumericFrame& out) {
    if(message.kind!=nd::Kind::Snapshot&&message.kind!=nd::Kind::Frame&&message.kind!=nd::Kind::Unavailable)return Status::incompatible_contract;
    auto status=codec.restore(message,binding);if(status!=Status::ok)return status;
    DeliveredNumericFrame value{binding.context,{message.delivery.revision,message.delivery.delivery_epoch},{},
        message.frame.stamp.available?SessionStatus::ok:SessionStatus::unavailable};
    status=Status(arena->pool.retain(message.frame,FrameLeaseAccess::lease(value.frame)));
    if(status==Status::ok)out=std::move(value);
    return status;
}
inline void encode_row_metadata(nd::Message& message,const DeliveredNumericHistoryRow& row,std::array<std::byte,33>& metadata) {
    auto history=std::get<frames::NumericContract>(message.contract);
    message.history_contract=history;
    message.contract=compact_contract(history);
    put(metadata,0,RowMetadataTag,2);
    put(metadata,2,27,4);
    put(metadata,6,1,1);
    put(metadata,7,(row.has_time_coordinate?1:0)|(row.mask_present?2:0)|(row.silenced?4:0),1);
    metadata[8]=row.silence_mask;
    put(metadata,9,row.logical_row,8);
    put(metadata,17,row.physical_row,8);
    std::copy(row.time_coordinate.begin(),row.time_coordinate.end(),metadata.begin()+25);
    message.extensions=metadata;
}
inline void encode_history_event(nd::Message& message,const DeliveredNumericHistoryRow& row,
                                 std::array<std::byte,33>& metadata) {
    message.history={row.filled_count,row.capacity,row.accepted_row_ordinal};
    switch(row.event) {
    case NumericHistoryEvent::Row:message.kind=nd::Kind::HistoryRow;break;
    case NumericHistoryEvent::Empty:message.kind=nd::Kind::Empty;break;
    case NumericHistoryEvent::Reset:message.kind=nd::Kind::Reset;break;
    case NumericHistoryEvent::Unavailable:message.kind=nd::Kind::Unavailable;break;
    }
    if(row.event==NumericHistoryEvent::Row)encode_row_metadata(message,row,metadata);
}
inline Status project_delivery_numeric(CodecStorage& codec,nd::Message& message,
                                       const frames::NumericView& numeric) {
    frames::NumericView payload;
    const auto status=codec.project(numeric,payload);
    if(status!=Status::ok)return status;
    message.contract=*payload.contract;
    message.frame.payload=payload;
    return Status::ok;
}
inline Status encode_delivery_payload(CodecStorage& codec,nd::Message& message,const DeliveredNumericFrame& frame) {
    if(message.kind!=nd::Kind::Frame&&message.kind!=nd::Kind::HistoryRow){
        message.frame.stamp.available=message.kind==nd::Kind::Empty||message.kind==nd::Kind::Reset;
        return codec.encode(message,nd::EventsId);
    }
    if(!frame.frame)return Status::unavailable;
    const auto view=FrameLeaseAccess::lease(frame.frame).view();
    if(const auto* numeric=std::get_if<frames::NumericView>(&view.payload)) {
        const auto status=project_delivery_numeric(codec,message,*numeric);
        if(status!=Status::ok)return status;
    } else message.frame.payload=std::get<frames::StructuredView>(view.payload);
    return codec.encode(message,nd::EventsId);
}
inline const DeliveredNumericFrame& compact_delivery_frame(const Queued& delivery) {
    return std::visit([](const auto& frame)->const DeliveredNumericFrame& {
        using T=std::decay_t<decltype(frame)>;
        if constexpr(std::is_same_v<T,DeliveredNumericFrame>)return frame;
        else return frame.compact;
    },delivery);
}
inline void prepare_delivery_message(nd::Message& message,const DeliveredNumericFrame& frame,const Binding& binding,
                                     std::uint64_t nonce,std::uint64_t session,std::uint64_t revision,
                                     std::uint64_t sequence,bool gap,std::uint64_t epoch) {
    message.endpoint=binding.view().endpoint;message.contract=frames::describe(binding.wire_owner);
    message.frame.stamp.available=false;message.frame.stamp.stream_id=binding.stream;
    if(frame.frame)message.frame.stamp=FrameLeaseAccess::lease(frame.frame).view().stamp;
    if(message.frame.stamp.stream_id.empty())message.frame.stamp.stream_id=binding.stream;
    message.frame.stamp.discontinuity=message.frame.stamp.discontinuity||gap;
    message.delivery={nonce,session,sequence,epoch?epoch:frame.delivery.epoch,message.frame.stamp.generation,revision,0};
}
inline Status encode_delivery(CodecStorage& codec,const Queued& delivery,const Binding& b,
    std::uint64_t nonce,std::uint64_t session,std::uint64_t revision,std::uint64_t sequence,bool gap,std::uint64_t epoch=0) {
    const auto& frame=compact_delivery_frame(delivery);
    nd::Message message;prepare_delivery_message(message,frame,b,nonce,session,revision,sequence,gap,epoch);
    std::array<std::byte,33> row_metadata{};
    if(const auto* row=std::get_if<DeliveredNumericHistoryRow>(&delivery))encode_history_event(message,*row,row_metadata);
    else message.kind=frame.status==SessionStatus::ok&&message.frame.stamp.available?nd::Kind::Frame:nd::Kind::Unavailable;
    return encode_delivery_payload(codec,message,frame);
}
inline bool valid_row_metadata_header(std::span<const std::byte> e) {
    if(e.size()!=33||number({reinterpret_cast<const std::uint8_t*>(e.data()),e.size()},0,2)!=RowMetadataTag||
       number({reinterpret_cast<const std::uint8_t*>(e.data()),e.size()},2,4)!=27||e[6]!=std::byte{1})return false;
    return true;
}
inline void apply_row_metadata_flags(std::span<const std::byte> bytes,unsigned flags,frames::HistoryRow& compact) {
    compact.mask_present=bool(flags&2);
    compact.silenced=bool(flags&4);
    if(flags&1)compact.time_coordinate=bytes.subspan(25,8);
    if(flags&2)compact.selected_mask=bytes.subspan(8,1);
}
inline Status decode_row_metadata(const nd::Message& message,frames::HistoryRow& compact) {
    const auto e=message.extensions;
    if(!valid_row_metadata_header(e))return Status::malformed;
    const auto flags=std::to_integer<unsigned>(e[7]);
    if(flags&~7U)return Status::malformed;
    const auto logical=number({reinterpret_cast<const std::uint8_t*>(e.data()),e.size()},9,8);
    const auto physical=number({reinterpret_cast<const std::uint8_t*>(e.data()),e.size()},17,8);
    if(logical>std::numeric_limits<std::size_t>::max()||physical>std::numeric_limits<std::size_t>::max())return Status::exhausted;
    compact.logical_row=std::size_t(logical);
    compact.physical_row=std::size_t(physical);
    apply_row_metadata_flags(e,flags,compact);
    return Status::ok;
}
inline frames::HistoryRow history_gather(const nd::Message& message,const frames::NumericContract& contract) {
    frames::HistoryRow compact;
    compact.compact=message.frame;
    compact.history=true;
    compact.filled_count=message.history.filled;
    compact.capacity=message.history.capacity;
    compact.accepted_row_ordinal=message.history.ordinal;
    // Canonical History rows refer to the full-capacity matrix; occupancy
    // travels separately and cannot substitute for its logical geometry.
    compact.projected_rows=message.history.capacity;
    compact.projected_capacity=message.history.capacity;
    compact.time_axis=contract.coordinates[0];
    return compact;
}
inline Status decode_history_event(nd::Kind kind,NumericHistoryEvent& event) {
    switch(kind) {
    case nd::Kind::HistoryRow:event=NumericHistoryEvent::Row;return Status::ok;
    case nd::Kind::Empty:event=NumericHistoryEvent::Empty;return Status::ok;
    case nd::Kind::Reset:event=NumericHistoryEvent::Reset;return Status::ok;
    case nd::Kind::Unavailable:event=NumericHistoryEvent::Unavailable;return Status::ok;
    default:return Status::incompatible_contract;
    }
}
inline Status retain_history_delivery(nd::Message& message,const Binding& binding,
                                      const std::shared_ptr<Arena>& arena,DeliveryStamp stamp,
                                      const frames::NumericContract& contract,Queued& output) {
    NumericHistoryEvent event;
    const auto kind_status=decode_history_event(message.kind,event);
    if(kind_status!=Status::ok)return kind_status;
    auto compact=history_gather(message,contract);
    if(event==NumericHistoryEvent::Row) {
        const auto status=decode_row_metadata(message,compact);
        if(status!=Status::ok)return status;
    }
    DeliveredNumericHistoryRow retained;
    const auto status=Status(retain_numeric_history_row(binding.context,stamp,event,compact,arena->pool,retained));
    if(status==Status::ok)output=std::move(retained);
    return status;
}
inline Status retain_delivery(nd::Message& message,const Binding& binding,CodecStorage& codec,
    const std::shared_ptr<Arena>& arena,Queued& output) {
    auto status=codec.restore(message,binding);if(status!=Status::ok)return status;
    DeliveryStamp stamp{message.delivery.revision,message.delivery.delivery_epoch};
    const auto expected=FrameLeaseAccess::contract(binding.context->contract);const auto* h=std::get_if<frames::NumericContract>(&expected);
    if(h && (message.kind==nd::Kind::HistoryRow || message.kind==nd::Kind::Empty || message.kind==nd::Kind::Reset || (message.kind==nd::Kind::Unavailable && message.history.capacity))) {
        return retain_history_delivery(message,binding,arena,stamp,*h,output);
    }
    if(message.kind!=nd::Kind::Frame&&message.kind!=nd::Kind::Unavailable)return Status::incompatible_contract;
    DeliveredNumericFrame retained;
    status=Status(retain_numeric_delivery(binding.context,stamp,message.frame,
        message.frame.stamp.available?frames::Status::ok:frames::Status::unavailable,arena->pool,retained));
    if(status==Status::ok)output=std::move(retained);
    return status;
}
}
