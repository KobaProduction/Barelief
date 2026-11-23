#include <graph_core/detail/frame_bridge.h>
#include <graph_core/byte_rows.h>
#include <graph_core/frame_contract.h>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace graph_core::frames {
namespace sc=signal_contracts;
namespace {
template<class To,class From> To ratio(const From& in) noexcept {return {in.numerator,in.denominator};}
template<class To,class From> To bounds(const From& in) noexcept {return {in.minimum,in.maximum};}
template<class To,class From> To coordinate(const From& in) noexcept {
    using RatioType=decltype(To::origin);
    return {decltype(To::mode)(in.mode),decltype(To::unit)(in.unit),
        ratio<RatioType>(in.origin),ratio<RatioType>(in.step)};
}
template<class To,class From> To clock(const From& in) noexcept {
    return {in.domain,ratio<decltype(To::tick_seconds)>(in.tick_seconds),in.sample_rate};
}
template<class To,class From> To representation(const From& in) noexcept {
    return {decltype(To::encoding)(in.encoding),in.valid_bits,decltype(To::placement)(in.placement),
        decltype(To::layout)(in.layout),decltype(To::normalization)(in.normalization),in.alignment};
}
template<class To,class From> To shape(const From& in) noexcept {
    using AxisType=typename decltype(To::axes)::value_type;
    using BoundsType=typename decltype(To::extents)::value_type;
    return {decltype(To::rank)(in.rank),{AxisType(in.axes[0]),AxisType(in.axes[1])},
        {bounds<BoundsType>(in.extents[0]),bounds<BoundsType>(in.extents[1])}};
}
template<class To,class From> To numeric(const From& in) noexcept {
    using CoordinateType=typename decltype(To::coordinates)::value_type;
    return {decltype(To::dtype)(in.dtype),shape<decltype(To::shape)>(in.shape),
        decltype(To::semantic)(in.semantic),decltype(To::history_element)(in.history_element),
        decltype(To::quantity)(in.quantity),decltype(To::unit)(in.unit),in.channel_order,
        representation<decltype(To::representation)>(in.representation),
        {coordinate<CoordinateType>(in.coordinates[0]),coordinate<CoordinateType>(in.coordinates[1])},
        clock<decltype(To::clock)>(in.clock)};
}
template<class To,class From> To structured(const From& in) noexcept {
    return {in.schema,in.version,in.encoding,bounds<decltype(To::payload_bytes)>(in.payload_bytes)};
}
template<class To,class From> To stamp(const From& in) noexcept {
    return {in.sequence,in.generation,in.epoch,in.graph_revision,in.source_sequence,in.producer_epoch,
        in.timestamp_ticks,in.stream_id,in.available,in.discontinuity,in.sample_begin,in.sample_count,
        in.latency_samples,in.has_sample_interval,ratio<decltype(To::latency_seconds)>(in.latency_seconds),
        in.frequency_dependent_latency};
}
template<class To,class From> To limits(const From& from) noexcept {
    return {from.max_planes,from.max_elements,from.max_payload_bytes,from.max_metadata_bytes,
        from.max_string_bytes,from.max_coordinate_bytes};
}
PlaneLayout own_plane(const void* entries,std::size_t index) noexcept {
    const auto& plane=static_cast<const sc::PlaneLayout*>(entries)[index];
    return {plane.offset,plane.stride_bytes};
}
}
PlaneLayouts::PlaneLayouts(std::span<const PlaneLayout> entries) noexcept
    :PlaneLayouts(entries.data(),entries.size(),[](const void* table,std::size_t index) noexcept {
        return static_cast<const PlaneLayout*>(table)[index];
    }){}

namespace detail {
Stamp own_stamp(const sc::FrameStamp& in) noexcept {return stamp<Stamp>(in);}
sc::FrameStamp wire_stamp(const Stamp& in) noexcept {return stamp<sc::FrameStamp>(in);}
NumericContract own_contract(const sc::NumericContract& in) noexcept {return numeric<NumericContract>(in);}
sc::NumericContract wire_contract(const NumericContract& in) noexcept {return numeric<sc::NumericContract>(in);}
DataContract own_contract(const sc::DataContract& in) noexcept {
    if(const auto* value=std::get_if<sc::NumericContract>(&in))return own_contract(*value);
    return structured<StructuredContract>(std::get<sc::StructuredContract>(in));
}
sc::DataContract wire_contract(const DataContract& in) noexcept {
    if(const auto* value=std::get_if<NumericContract>(&in))return wire_contract(*value);
    return structured<sc::StructuredContract>(std::get<StructuredContract>(in));
}
sc::FrameLimits wire_limits(const Limits& from) noexcept {return limits<sc::FrameLimits>(from);}
Limits own_limits(const sc::FrameLimits& from) noexcept {return limits<Limits>(from);}
AxisCoordinates own_axis(const sc::AxisCoordinates& from) noexcept {return coordinate<AxisCoordinates>(from);}
View own_view(const sc::DataFrameView& from) noexcept {
    const auto metadata=own_stamp(from.stamp);
    if(const auto* value=std::get_if<sc::NumericView>(&from.payload)) {
        const auto contract=value->contract?std::optional(own_contract(*value->contract)):std::nullopt;
        return {metadata,NumericView{contract,value->storage,
            PlaneLayouts(value->planes.data(),value->planes.size(),own_plane),value->actual,
            {value->ring.capacity,value->ring.oldest,value->ring.silence_mask},{value->coordinates.axes},
            value->semantic_silence}};
    }
    const auto& value=std::get<sc::StructuredView>(from.payload);
    const auto contract=value.contract?std::optional(structured<StructuredContract>(*value.contract)):std::nullopt;
    return {metadata,StructuredView{contract,value.bytes}};
}
namespace {
void wire_planes(PlaneLayouts source,std::span<sc::PlaneLayout> destination) noexcept {
    for(std::size_t index=0;index<destination.size();++index){
        const auto plane=source[index];
        destination[index]={plane.offset,plane.stride_bytes};
    }
}
}
sc::Status WireView::assign(const View& source,std::span<sc::PlaneLayout> planes) noexcept {
    frame.stamp=wire_stamp(source.stamp);
    if(const auto* value=std::get_if<NumericView>(&source.payload)) {
        if(!value->contract || value->planes.size()>planes.size())return sc::Status::invalid_argument;
        auto layout=planes.first(value->planes.size());
        wire_planes(value->planes,layout);
        contract=wire_contract(*value->contract);
        frame.payload=sc::NumericView{&std::get<sc::NumericContract>(contract),value->storage,layout,value->actual,
            {value->ring.capacity,value->ring.oldest,value->ring.silence_mask},{value->coordinates.axes},value->semantic_silence};
        return sc::Status::ok;
    }
    const auto& value=std::get<StructuredView>(source.payload);
    if(!value.contract)return sc::Status::invalid_argument;
    contract=structured<sc::StructuredContract>(*value.contract);
    frame.payload=sc::StructuredView{&std::get<sc::StructuredContract>(contract),value.bytes};
    return sc::Status::ok;
}
}

using FrameStorage=sc::OwnedDataFrame;
FrameStorage& InternalFrameAccess::storage(OwnedFrame& frame) noexcept {
    static_assert(sizeof(FrameStorage)<=sizeof(frame.storage_) && alignof(FrameStorage)<=alignof(OwnedFrame));
    return *std::launder(reinterpret_cast<FrameStorage*>(frame.storage_.data()));
}
const FrameStorage& InternalFrameAccess::storage(const OwnedFrame& frame) noexcept {
    return *std::launder(reinterpret_cast<const FrameStorage*>(frame.storage_.data()));
}
OwnedFrame InternalFrameAccess::own(FrameStorage frame) noexcept {
    OwnedFrame result;
    storage(result)=std::move(frame);
    return result;
}
OwnedFrame::OwnedFrame() noexcept {::new(storage_.data()) FrameStorage();}
OwnedFrame::OwnedFrame(const OwnedFrame& frame) noexcept {
    ::new(storage_.data()) FrameStorage(InternalFrameAccess::storage(frame));
}
OwnedFrame::OwnedFrame(OwnedFrame&& frame) noexcept {
    ::new(storage_.data()) FrameStorage(std::move(InternalFrameAccess::storage(frame)));
}
OwnedFrame& OwnedFrame::operator=(const OwnedFrame& frame) noexcept {
    InternalFrameAccess::storage(*this)=InternalFrameAccess::storage(frame);
    return *this;
}
OwnedFrame& OwnedFrame::operator=(OwnedFrame&& frame) noexcept {
    InternalFrameAccess::storage(*this)=std::move(InternalFrameAccess::storage(frame));
    return *this;
}
OwnedFrame::~OwnedFrame() {InternalFrameAccess::storage(*this).~FrameStorage();}
OwnedFrame::operator bool() const noexcept {return bool(InternalFrameAccess::storage(*this));}
View OwnedFrame::view() const noexcept {
    auto source=InternalFrameAccess::storage(*this).view();
    return detail::own_view(source);
}
OwnedFrame OwnedFrame::with_discontinuity() const noexcept {
    return InternalFrameAccess::own(InternalFrameAccess::storage(*this).with_discontinuity());
}
namespace {
template<class T> sc::Status read(const sc::NumericView& view,sc::ElementIndex index,Number& out) noexcept {
    T value{};
    const auto status=sc::load_element(view,index,value);
    if(status!=sc::Status::ok)return status;
    if constexpr(std::is_integral_v<T> && std::is_signed_v<T>)out=std::int64_t(value);
    else if constexpr(std::is_integral_v<T>)out=std::uint64_t(value);
    else out=value;
    return sc::Status::ok;
}
sc::Status read_numeric(const sc::NumericView& view,sc::ElementIndex index,Number& out) noexcept {
    using enum sc::DType;
    switch(view.contract->dtype){
    case Int8:return read<std::int8_t>(view,index,out);
    case UInt8:return read<std::uint8_t>(view,index,out);
    case Int16:return read<std::int16_t>(view,index,out);
    case UInt16:return read<std::uint16_t>(view,index,out);
    case Int32:return read<std::int32_t>(view,index,out);
    case UInt32:return read<std::uint32_t>(view,index,out);
    case Int64:return read<std::int64_t>(view,index,out);
    case UInt64:return read<std::uint64_t>(view,index,out);
    case Float32:return read<float>(view,index,out);
    case Float64:return read<double>(view,index,out);
    }
    return sc::Status::malformed;
}
constexpr std::size_t maximum_plane_layouts=128;
std::size_t block_size(std::size_t bytes) noexcept {
    constexpr auto alignment=alignof(std::max_align_t);
    if(bytes>SIZE_MAX-alignment)return 0;
    return (bytes+alignment-1)/alignment*alignment;
}
std::size_t pool_size(std::size_t block,std::size_t slots) noexcept {
    return slots && block<=SIZE_MAX/slots?block*slots:0;
}
}
std::optional<Number> OwnedFrame::number(std::size_t plane,std::size_t row,std::size_t column) const noexcept {
    if(!*this)return {};
    const auto source=InternalFrameAccess::storage(*this).view();
    const auto* value=std::get_if<sc::NumericView>(&source.payload);
    Number result;
    if(!source.stamp.available || !value || !value->contract || read_numeric(*value,{plane,row,column},result)!=sc::Status::ok)return {};
    return result;
}
Status OwnedFrame::read_number(std::size_t plane,std::size_t row,std::size_t column,Number& result) const noexcept {
    if(!*this)return Status::unavailable;
    const auto source=InternalFrameAccess::storage(*this).view();
    const auto* value=std::get_if<sc::NumericView>(&source.payload);
    if(!value || !value->contract)return Status::malformed;
    return Status(read_numeric(*value,{plane,row,column},result));
}
struct Pool::Impl {
    sc::FrameLimits limits;
    const std::size_t payload_block,metadata_block;
    std::vector<std::byte> payload,metadata;
    std::vector<sc::BufferSlot> payload_slots,metadata_slots;
    sc::BufferPool payload_pool,metadata_pool;
    Impl(std::size_t slots,Limits value,std::size_t payload_capacity,std::size_t metadata_capacity)
        :limits(detail::wire_limits(value)),payload_block(block_size(payload_capacity)),
         metadata_block(block_size(metadata_capacity)),payload(pool_size(payload_block,slots)),
         metadata(pool_size(metadata_block,slots)),payload_slots(slots),metadata_slots(slots),
         payload_pool(payload,payload_slots,payload_block),metadata_pool(metadata,metadata_slots,metadata_block){}
};
Pool::Pool(std::size_t slots,Limits limits)
    :Pool(slots,limits,limits.max_payload_bytes,limits.max_metadata_bytes){}
Pool::Pool(std::size_t slots,Limits limits,std::size_t payload_capacity,std::size_t metadata_capacity)
    :impl_(new Impl(slots,limits,payload_capacity,metadata_capacity)){}
Pool::~Pool() {delete impl_;}
std::optional<std::size_t> Pool::reservation_bytes(std::size_t slots,Limits limits) noexcept {
    const auto payload=block_size(limits.max_payload_bytes);
    const auto metadata=block_size(limits.max_metadata_bytes);
    constexpr auto descriptors=2*sizeof(sc::BufferSlot);
    if((limits.max_payload_bytes && !payload) || (limits.max_metadata_bytes && !metadata) ||
       payload>SIZE_MAX-descriptors || metadata>SIZE_MAX-payload-descriptors)
        return std::nullopt;
    const auto per_slot=payload+metadata+descriptors;
    if(slots>(SIZE_MAX-sizeof(Impl))/per_slot)return std::nullopt;
    return sizeof(Impl)+slots*per_slot;
}
std::size_t Pool::reserved_bytes() const noexcept {
    return sizeof(Impl)+impl_->payload.size()+impl_->metadata.size()+
        (impl_->payload_slots.size()+impl_->metadata_slots.size())*sizeof(sc::BufferSlot);
}
bool Pool::empty() const noexcept {
    return !impl_->payload_pool.in_use() && !impl_->metadata_pool.in_use();
}
Status Pool::retain(const View& source,OwnedFrame& out) noexcept {
    std::array<sc::PlaneLayout,maximum_plane_layouts> planes;
    detail::WireView conversion;
    const auto result=conversion.assign(source,planes);
    if(result!=sc::Status::ok)return Status(result);
    return Status(sc::retain_frame(conversion.frame,impl_->limits,impl_->payload_pool,impl_->metadata_pool,
        InternalFrameAccess::storage(out)));
}
Status retention_requirements(const View& frame,const Limits& limits,RetentionRequirements& out) noexcept {
    std::array<sc::PlaneLayout,maximum_plane_layouts> planes;
    detail::WireView conversion;
    const auto mapped=conversion.assign(frame,planes);
    if(mapped!=sc::Status::ok)return Status(mapped);
    sc::RetentionRequirements requirements;
    const auto result=sc::retention_requirements(conversion.frame,detail::wire_limits(limits),requirements);
    if(result==sc::Status::ok)out={requirements.payload_bytes,requirements.metadata_bytes,requirements.metadata_alignment};
    return Status(result);
}
bool same_contract(const DataContract& lhs,const DataContract& rhs) noexcept {
    return sc::same_contract(detail::wire_contract(lhs),detail::wire_contract(rhs));
}
bool same_physical_contract(const DataContract& lhs,const DataContract& rhs) noexcept {
    return sc::same_physical_contract(detail::wire_contract(lhs),detail::wire_contract(rhs));
}
bool same_numeric_storage(const NumericContract& lhs,const NumericContract& rhs) noexcept {
    return sc::same_numeric_storage(detail::wire_contract(lhs),detail::wire_contract(rhs));
}
Status storage_width(const NumericContract& contract,std::size_t& bytes) noexcept {
    return Status(sc::storage_width(detail::wire_contract(contract),bytes));
}
std::span<const DTypeDescriptor> dtype_descriptors() noexcept {
    static const auto descriptors=[] {
        std::array<DTypeDescriptor,std::size_t(DType::Float64)+1> result{};
        for(std::size_t i=0;i<result.size();++i) {
            const auto& sdk=*sc::dtype_descriptor(sc::DType(i));
            result[i]={DType(i),sdk.bytes,sdk.alignment,sdk.signed_value,sdk.ieee};
        }
        return result;
    }();
    return descriptors;
}
Status validate_contract(const DataContract& contract,const Limits& limits) noexcept {
    return Status(sc::validate_contract(detail::wire_contract(contract),detail::wire_limits(limits)));
}
std::uint64_t unsigned_silence(const NumericContract& contract) noexcept {
    if(contract.representation.normalization!=Normalization::UnsignedUnit)return 0;
    const auto* dtype=sc::dtype_descriptor(sc::DType(contract.dtype));
    if(!dtype || dtype->signed_value || dtype->ieee)return 0;
    const auto capacity=unsigned(dtype->bytes)*8;
    const auto width=contract.representation.valid_bits?unsigned(contract.representation.valid_bits):capacity;
    if(!width || width>capacity || width>std::numeric_limits<std::uint64_t>::digits)return 0;
    return std::uint64_t{1}<<(width-1);
}

struct ByteRows::Reader {
    sc::BorrowedNumericRows rows;
    std::vector<sc::PlaneLayout> planes;
};
ByteRows::ByteRows()=default;
ByteRows::ByteRows(ByteRows&&) noexcept=default;
ByteRows& ByteRows::operator=(ByteRows&&) noexcept=default;
ByteRows::~ByteRows()=default;
Status ByteRows::prepare(const OwnedFrame& frame) {
    reader_.reset();
    const auto view=InternalFrameAccess::storage(frame).view();
    const auto* numeric=std::get_if<sc::NumericView>(&view.payload);
    if(!numeric || !numeric->contract)return Status::malformed;
    if(numeric->contract->dtype!=sc::DType::UInt8 || numeric->contract->representation.valid_bits)return Status::ok;
    auto candidate=std::make_unique<Reader>();
    const auto status=candidate->rows.prepare(*numeric);
    if(status!=sc::Status::ok)return Status(status);
    candidate->planes.resize(numeric->planes.size());
    reader_=std::move(candidate);
    return Status::ok;
}
Status ByteRows::read(std::size_t row,std::size_t plane,ByteRow& out) const noexcept {
    if(!reader_ || plane>=reader_->planes.size())return Status::invalid_argument;
    sc::NumericView values;
    sc::NumericContract contract;
    const auto status=reader_->rows.read(row,values,contract,reader_->planes);
    if(status!=sc::Status::ok)return Status(status);
    if(values.semantic_silence){
        std::uint8_t value=0;
        const auto loaded=sc::load_element(values,{plane,0,0},value);
        if(loaded==sc::Status::ok)out={{},0,value};
        return Status(loaded);
    }
    const auto& layout=values.planes[plane];
    out={values.storage.subspan(layout.offset),layout.stride_bytes[0],{}};
    return Status::ok;
}
}
