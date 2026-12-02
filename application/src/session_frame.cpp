#include <pipeline/session_frame_access.h>
#include <graph_core/frame_contract.h>
#include <graph_core/byte_rows.h>
#include <algorithm>
#include <new>
#include <utility>

namespace pipeline {
namespace {
namespace frames=graph_core::frames;
SessionFrameShape shape_of(frames::Rank rank) noexcept {
    switch(rank){
    case frames::Rank::Scalar:return SessionFrameShape::Scalar;
    case frames::Rank::Vector:return SessionFrameShape::Vector;
    case frames::Rank::Matrix:return SessionFrameShape::Matrix;
    }
    return SessionFrameShape::Structured;
}
SessionAxis axis_of(const frames::AxisCoordinates& axis,std::span<const std::byte> coordinates) noexcept {
    return {SessionCoordinateMode(axis.mode),axis.origin.numerator,axis.step.numerator,
        axis.origin.denominator,axis.step.denominator,coordinates,SessionNumericUnit(axis.unit)};
}
}
std::optional<SessionNumericContract> SessionContract::numeric() const noexcept {
    if(!*this)return {};
    const auto contract=FrameLeaseAccess::contract(*this);
    const auto* value=std::get_if<frames::NumericContract>(&contract);
    if(!value)return {};
    const auto& bounds=value->shape.extents;
    return SessionNumericContract{shape_of(value->shape.rank),
        {SessionExtent{bounds[0].minimum,bounds[0].maximum},SessionExtent{bounds[1].minimum,bounds[1].maximum}},
        {axis_of(value->coordinates[0],{}),axis_of(value->coordinates[1],{})},value->channel_order.size(),
        frames::unsigned_silence(*value),value->semantic==frames::Semantic::History};
}
bool SessionContract::matches(const SessionContract& other) const noexcept {
    return *this && other && frames::same_contract(FrameLeaseAccess::contract(*this),FrameLeaseAccess::contract(other));
}
bool SessionContract::matches_history_layout(const SessionContract& other) const noexcept {
    if(!*this || !other)return false;
    auto after=FrameLeaseAccess::contract(other);
    const auto before=FrameLeaseAccess::contract(*this);
    const auto* old=std::get_if<frames::NumericContract>(&before);
    auto* next=std::get_if<frames::NumericContract>(&after);
    if(!old || !next)return false;
    next->shape.extents[0]=old->shape.extents[0];
    return frames::same_contract(*old,*next);
}
frames::OwnedFrame& FrameLeaseAccess::lease(SessionFrame& frame) noexcept {
    return *std::launder(reinterpret_cast<frames::OwnedFrame*>(frame.storage_.data()));
}
const frames::OwnedFrame& FrameLeaseAccess::lease(const SessionFrame& frame) noexcept {
    return *std::launder(reinterpret_cast<const frames::OwnedFrame*>(frame.storage_.data()));
}
SessionFrame::SessionFrame() noexcept {
    static_assert(sizeof(frames::OwnedFrame)<=sizeof(storage_));
    static_assert(alignof(frames::OwnedFrame)<=alignof(SessionFrame));
    std::construct_at(reinterpret_cast<frames::OwnedFrame*>(storage_.data()));
}
SessionFrame::SessionFrame(const SessionFrame& frame) noexcept {
    std::construct_at(reinterpret_cast<frames::OwnedFrame*>(storage_.data()),FrameLeaseAccess::lease(frame));
}
SessionFrame::SessionFrame(SessionFrame&& frame) noexcept {
    std::construct_at(reinterpret_cast<frames::OwnedFrame*>(storage_.data()),std::move(FrameLeaseAccess::lease(frame)));
}
SessionFrame& SessionFrame::operator=(const SessionFrame& frame) noexcept {
    FrameLeaseAccess::lease(*this)=FrameLeaseAccess::lease(frame);return *this;
}
SessionFrame& SessionFrame::operator=(SessionFrame&& frame) noexcept {
    FrameLeaseAccess::lease(*this)=std::move(FrameLeaseAccess::lease(frame));return *this;
}
SessionFrame::~SessionFrame(){std::destroy_at(&FrameLeaseAccess::lease(*this));}
SessionFrame::operator bool() const noexcept {return bool(FrameLeaseAccess::lease(*this));}
frames::DataContract FrameLeaseAccess::contract(const SessionContract& contract) noexcept {
    const auto* owner=static_cast<const domain::OwnedProcessingContract*>(contract.owner_.get());
    return owner?frames::describe(*owner):frames::DataContract{};
}
SessionFrame SessionFrame::with_discontinuity() const noexcept {
    SessionFrame result;FrameLeaseAccess::lease(result)=FrameLeaseAccess::lease(*this).with_discontinuity();return result;
}
SessionFrameStamp SessionFrame::stamp() const noexcept {
    if(!*this)return {};
    const auto stamp=FrameLeaseAccess::lease(*this).view().stamp;
    return {stamp.sequence,stamp.source_sequence,stamp.producer_epoch,stamp.generation,stamp.epoch,stamp.graph_revision,
        stamp.timestamp_ticks,stamp.sample_begin,stamp.stream_id,stamp.sample_count,stamp.latency_samples,
        stamp.latency_seconds.numerator,stamp.latency_seconds.denominator,
        stamp.available,stamp.discontinuity,stamp.has_sample_interval,stamp.frequency_dependent_latency};
}
std::optional<SessionFrameDescription> SessionFrame::description() const noexcept {
    if(!*this)return {};
    const auto frame=FrameLeaseAccess::lease(*this).view();
    if(const auto* view=std::get_if<frames::NumericView>(&frame.payload);view&&view->contract){
        const auto& axes=view->contract->coordinates;
        const auto& clock=view->contract->clock;
        return SessionFrameDescription{shape_of(view->contract->shape.rank),view->actual,view->planes.size(),
            SessionDType(view->contract->dtype),{axis_of(axes[0],view->coordinates.axes[0]),axis_of(axes[1],view->coordinates.axes[1])},
            clock.domain,clock.tick_seconds.numerator,clock.tick_seconds.denominator,
            view->contract->semantic==frames::Semantic::History,!view->storage.empty(),view->ring.capacity>0};
    }
    SessionFrameDescription result;
    if(const auto* structured=std::get_if<frames::StructuredView>(&frame.payload)){
        result.structured_bytes=structured->bytes.size();
        result.has_storage=!structured->bytes.empty();
    }
    return result;
}
std::optional<SessionNumericValue> SessionFrame::number(std::size_t plane,std::size_t row,std::size_t column) const noexcept {
    return FrameLeaseAccess::lease(*this).number(plane,row,column);
}
SessionStatus SessionFrame::read_number(std::size_t plane,std::size_t row,std::size_t column,SessionNumericValue& value) const noexcept {
    return SessionStatus(FrameLeaseAccess::lease(*this).read_number(plane,row,column,value));
}
bool SessionFrame::matches(const SessionContract& expected) const noexcept {
    return matches_contract(expected,false,false);
}
bool SessionFrame::matches_physical(const SessionContract& expected) const noexcept {
    return matches_contract(expected,false,true);
}
bool SessionFrame::matches_history_row(const SessionContract& expected) const noexcept {
    return matches_contract(expected,true,false);
}
bool SessionFrame::matches_physical_history_row(const SessionContract& expected) const noexcept {
    return matches_contract(expected,true,true);
}
namespace numeric_delivery_detail {
frames::Status project_core_history(frames::DataContract&) noexcept;
}
bool SessionFrame::matches_contract(const SessionContract& expected,bool compact_history,bool physical) const noexcept {
    if(!*this || !expected)return false;
    auto contract=FrameLeaseAccess::contract(expected);
    if(compact_history && numeric_delivery_detail::project_core_history(contract)!=frames::Status::ok)return false;
    const auto frame=FrameLeaseAccess::lease(*this).view();
    return std::visit([&](const auto& payload){
        return payload.contract && (physical?frames::same_physical_contract(contract,*payload.contract):frames::same_contract(contract,*payload.contract));
    },frame.payload);
}

struct SessionByteRowsAccess {
    static frames::ByteRows& rows(SessionByteRows& value) noexcept {
        return *std::launder(reinterpret_cast<frames::ByteRows*>(value.storage_.data()));
    }
    static const frames::ByteRows& rows(const SessionByteRows& value) noexcept {
        return *std::launder(reinterpret_cast<const frames::ByteRows*>(value.storage_.data()));
    }
};
SessionByteRows::SessionByteRows() {
    static_assert(sizeof(frames::ByteRows)<=sizeof(storage_));
    static_assert(alignof(frames::ByteRows)<=alignof(SessionByteRows));
    std::construct_at(reinterpret_cast<frames::ByteRows*>(storage_.data()));
}
SessionByteRows::SessionByteRows(SessionByteRows&& other) noexcept {
    std::construct_at(reinterpret_cast<frames::ByteRows*>(storage_.data()),std::move(SessionByteRowsAccess::rows(other)));
}
SessionByteRows& SessionByteRows::operator=(SessionByteRows&& other) noexcept {
    SessionByteRowsAccess::rows(*this)=std::move(SessionByteRowsAccess::rows(other));return *this;
}
SessionByteRows::~SessionByteRows(){std::destroy_at(&SessionByteRowsAccess::rows(*this));}
SessionByteRows::operator bool() const noexcept {return bool(SessionByteRowsAccess::rows(*this));}
SessionStatus SessionByteRows::prepare(const SessionFrame& frame) {
    return SessionStatus(SessionByteRowsAccess::rows(*this).prepare(FrameLeaseAccess::lease(frame)));
}
SessionStatus SessionByteRows::read(std::size_t row,std::size_t plane,SessionByteRow& out) const noexcept {
    frames::ByteRow values;
    const auto status=SessionByteRowsAccess::rows(*this).read(row,plane,values);
    if(status==frames::Status::ok)out={values.values,values.stride,values.silence};
    return SessionStatus(status);
}

namespace numeric_delivery_detail {
frames::Status project_core_history(frames::DataContract& contract) noexcept {
    auto* numeric=std::get_if<frames::NumericContract>(&contract);
    if(!numeric)return frames::Status::incompatible_contract;
    const auto rank=numeric->shape.rank;
    if(rank!=frames::Rank::Matrix && rank!=frames::Rank::Vector)return frames::Status::incompatible_contract;
    numeric->semantic=numeric->history_element;
    numeric->history_element=frames::Semantic::Numeric;
    if(rank==frames::Rank::Matrix){
        numeric->shape={frames::Rank::Vector,{numeric->shape.axes[1],frames::Axis::None},
            {numeric->shape.extents[1],frames::ExtentBounds{}}};
        numeric->coordinates={numeric->coordinates[1],frames::AxisCoordinates{}};
    }else{
        numeric->shape={};
        numeric->coordinates={};
    }
    return frames::Status::ok;
}
frames::Status validate_delivery_contract(frames::DataContract expected,const frames::View& input,bool compact) noexcept {
    if(const auto* numeric=std::get_if<frames::NumericView>(&input.payload)){
        if(numeric->ring.capacity)return frames::Status::incompatible_contract;
        if(!numeric->contract)return frames::Status::malformed;
        if(compact && project_core_history(expected)!=frames::Status::ok)return frames::Status::incompatible_contract;
        return frames::same_physical_contract(expected,*numeric->contract)?frames::Status::ok:frames::Status::incompatible_contract;
    }
    const auto& packet=std::get<frames::StructuredView>(input.payload);
    return packet.contract && frames::same_contract(expected,*packet.contract)?frames::Status::ok:frames::Status::incompatible_contract;
}
bool valid_history_row(const frames::HistoryRow& input) noexcept {
    return input.history && input.filled_count && input.projected_rows>=input.filled_count &&
        input.projected_rows<=input.capacity && input.projected_capacity==input.capacity &&
        input.logical_row>=input.projected_rows-input.filled_count && input.logical_row<input.projected_rows &&
        input.physical_row<input.capacity && (input.time_coordinate.empty() || input.time_coordinate.size()==8) &&
        input.selected_mask.size()<=1 && (!input.mask_present || input.selected_mask.size()==1);
}
void copy_history_metadata(const frames::HistoryRow& input,DeliveredNumericHistoryRow& output) noexcept {
    output.logical_row=input.logical_row;
    output.physical_row=input.physical_row;
    output.time_axis=axis_of(input.time_axis,{});
    output.mask_present=input.mask_present;
    output.silenced=input.silenced;
    if(input.mask_present)output.silence_mask=input.selected_mask.front();
    output.has_time_coordinate=!input.time_coordinate.empty();
    if(output.has_time_coordinate)std::copy(input.time_coordinate.begin(),input.time_coordinate.end(),output.time_coordinate.begin());
}
}

frames::Status retain_numeric_delivery(std::shared_ptr<const NumericDeliveryContext> context,DeliveryStamp delivery,
    const frames::View& input,frames::Status status,frames::Pool& pool,DeliveredNumericFrame& out,bool compact) noexcept {
    using frames::Status;
    if(!context || !context->contract)return Status::invalid_argument;
    const auto validation=numeric_delivery_detail::validate_delivery_contract(FrameLeaseAccess::contract(context->contract),input,compact);
    if(validation!=Status::ok)return validation;
    DeliveredNumericFrame candidate{std::move(context),delivery,{},SessionStatus(status)};
    const auto result=pool.retain(input,FrameLeaseAccess::lease(candidate.frame));
    if(result!=Status::ok)return result;
    out=std::move(candidate);
    return Status::ok;
}

namespace {
DeliveredNumericHistoryRow history_row_context(const std::shared_ptr<const NumericDeliveryContext>& context,
    DeliveryStamp delivery,NumericHistoryEvent event,const frames::HistoryRow& input) {
    DeliveredNumericHistoryRow row;
    row.event=event;row.filled_count=input.filled_count;row.capacity=input.capacity;
    row.accepted_row_ordinal=input.accepted_row_ordinal;
    row.compact.context=context;row.compact.delivery=delivery;
    return row;
}
frames::Status retain_history_payload(const frames::HistoryRow& input,frames::Pool& pool,
    DeliveredNumericHistoryRow& row) noexcept {
    using frames::Status;
    if(!numeric_delivery_detail::valid_history_row(input))return Status::malformed;
    const auto status=retain_numeric_delivery(row.compact.context,row.compact.delivery,input.compact,Status::ok,pool,row.compact,true);
    if(status!=Status::ok)return status;
    numeric_delivery_detail::copy_history_metadata(input,row);
    if(input.storage.reset_generation)
        row.compact.history_storage_revision=HistoryStorageRevision{input.storage.owner_node,input.storage.owner_port,input.storage.reset_generation};
    return Status::ok;
}
}
frames::Status retain_numeric_history_row(std::shared_ptr<const NumericDeliveryContext> context,DeliveryStamp delivery,
    NumericHistoryEvent event,const frames::HistoryRow& input,frames::Pool& pool,DeliveredNumericHistoryRow& out) noexcept {
    using frames::Status;
    using namespace numeric_delivery_detail;
    if(!context || !context->contract)return Status::invalid_argument;
    const auto history=context->contract.numeric();
    if(!history || (history->shape!=SessionFrameShape::Matrix && history->shape!=SessionFrameShape::Vector) ||
       input.capacity!=history->extents[0].maximum || input.filled_count>input.capacity)return Status::incompatible_contract;
    auto candidate=history_row_context(context,delivery,event,input);
    if(event==NumericHistoryEvent::Row){
        const auto status=retain_history_payload(input,pool,candidate);
        if(status!=Status::ok)return status;
    }else candidate.compact.status=event==NumericHistoryEvent::Unavailable?SessionStatus::unavailable:SessionStatus::ok;
    out=std::move(candidate);
    return Status::ok;
}
}
