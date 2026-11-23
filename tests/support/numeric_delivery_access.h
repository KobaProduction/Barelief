#pragma once
#include <pipeline/numeric_delivery.h>
#include <signal_contracts/numeric_frame_gather.h>
#include "frame_access.h"
#include <algorithm>

namespace pipeline {
// Ring-backed full snapshots use the explicit cold retain_frame boundary.
// A compact History row must opt in; ordinary matrices remain ordinary frames.
namespace numeric_delivery_detail {
inline signal_contracts::Status project_history_contract(signal_contracts::DataContract& projected) noexcept {
    using namespace signal_contracts;
    auto* history=std::get_if<NumericContract>(&projected);
    if(!history)return Status::incompatible_contract;
    const auto rank=history->shape.rank;
    if(rank!=Rank::Matrix && rank!=Rank::Vector)return Status::incompatible_contract;
    history->semantic=history->history_element;
    history->history_element=Semantic::Numeric;
    if(rank==Rank::Matrix){
        history->shape={Rank::Vector,{history->shape.axes[1],Axis::None},{history->shape.extents[1],ExtentBounds{}}};
        history->coordinates={history->coordinates[1],AxisCoordinates{}};
    }else{
        history->shape={Rank::Scalar,{Axis::None,Axis::None},{ExtentBounds{},ExtentBounds{}}};
        history->coordinates={AxisCoordinates{},AxisCoordinates{}};
    }
    return Status::ok;
}
inline signal_contracts::Status validate_numeric_delivery_contract(const signal_contracts::DataContract& expected,
    const signal_contracts::NumericView& numeric,bool compact_history_row) noexcept {
    using namespace signal_contracts;
    if(numeric.ring.capacity)return Status::incompatible_contract;
    if(!numeric.contract)return Status::malformed;
    auto projected=expected;
    if(compact_history_row && project_history_contract(projected)!=Status::ok)return Status::incompatible_contract;
    return same_physical_contract(projected,*numeric.contract)?Status::ok:Status::incompatible_contract;
}
inline signal_contracts::Status validate_delivery_contract(const signal_contracts::DataContract& expected,
    const signal_contracts::DataFrameView& input,bool compact_history_row) noexcept {
    using namespace signal_contracts;
    if(const auto* numeric=std::get_if<NumericView>(&input.payload))
        return validate_numeric_delivery_contract(expected,*numeric,compact_history_row);
    if(const auto* packet=std::get_if<StructuredView>(&input.payload))
        if(!packet->contract || !same_contract(expected,*packet->contract))return Status::incompatible_contract;
    return Status::ok;
}
inline bool valid_history_geometry(const signal_contracts::NumericGatherOutput& input,std::uint64_t filled_count,std::uint64_t capacity) noexcept {
    const auto& row=input.row;
    return row.history && filled_count && row.filled_rows>=filled_count && row.filled_rows<=capacity && row.capacity==capacity &&
        row.logical_row>=row.filled_rows-filled_count && row.logical_row<row.filled_rows && row.physical_row<capacity;
}
inline bool valid_history_metadata(const signal_contracts::NumericGatherOutput& input) noexcept {
    const auto& row=input.row;
    return (row.time_coordinate.empty() || row.time_coordinate.size()==8) && row.selected_mask.size()<=1 &&
        (!row.mask_present || row.selected_mask.size()==1);
}
inline bool valid_history_row(const signal_contracts::NumericGatherOutput& input,std::uint64_t filled_count,std::uint64_t capacity) noexcept {
    return valid_history_geometry(input,filled_count,capacity) && valid_history_metadata(input);
}
inline void copy_history_metadata(const signal_contracts::NumericGatherOutput& input,DeliveredNumericHistoryRow& out) noexcept {
    out.logical_row=input.row.logical_row;
    out.physical_row=input.row.physical_row;
    const auto& axis=input.row.time_axis;
    out.time_axis={SessionCoordinateMode(axis.mode),axis.origin.numerator,axis.step.numerator,
        axis.origin.denominator,axis.step.denominator,{},SessionNumericUnit(axis.unit)};
    out.mask_present=input.row.mask_present;
    out.silenced=input.row.silenced;
    if(out.mask_present)out.silence_mask=input.row.selected_mask[0];
    out.has_time_coordinate=!input.row.time_coordinate.empty();
    if(out.has_time_coordinate)std::copy(input.row.time_coordinate.begin(),input.row.time_coordinate.end(),out.time_coordinate.begin());
}
inline bool valid_history_contract(const NumericDeliveryContext& context,std::uint64_t filled_count,std::uint64_t capacity) noexcept {
    const auto contract=contract_view(context.contract);
    const auto* history=std::get_if<signal_contracts::NumericContract>(&contract);
    return history && (history->shape.rank==signal_contracts::Rank::Matrix ||
        history->shape.rank==signal_contracts::Rank::Vector) &&
        capacity==history->shape.extents[0].maximum && filled_count<=capacity;
}
inline DeliveredNumericHistoryRow history_event(std::shared_ptr<const NumericDeliveryContext> context,DeliveryStamp delivery,
    NumericHistoryEvent event,std::uint64_t filled_count,std::uint64_t capacity,std::uint64_t ordinal) noexcept {
    DeliveredNumericHistoryRow candidate;
    candidate.event=event;
    candidate.filled_count=filled_count;
    candidate.capacity=capacity;
    candidate.accepted_row_ordinal=ordinal;
    candidate.compact.context=std::move(context);
    candidate.compact.delivery=delivery;
    return candidate;
}
}
inline signal_contracts::Status retain_numeric_delivery(
    std::shared_ptr<const NumericDeliveryContext> context,DeliveryStamp delivery,
    const signal_contracts::DataFrameView& input,signal_contracts::Status status,
    const signal_contracts::FrameLimits& limits,signal_contracts::BufferPool& payload,
    signal_contracts::BufferPool& metadata,DeliveredNumericFrame& out,bool compact_history_row=false) noexcept {
    using namespace signal_contracts;
    if(!context || !context->contract)return Status::invalid_argument;
    const auto contract_status=numeric_delivery_detail::validate_delivery_contract(contract_view(context->contract),input,compact_history_row);
    if(contract_status!=Status::ok)return contract_status;
    DeliveredNumericFrame candidate{std::move(context),delivery,{},session_status(status)};
    auto result=retain_frame(input,limits,payload,metadata,CoreFrameAccess::storage(candidate.frame));
    if(result!=Status::ok)return result;
    out=std::move(candidate);return Status::ok;
}
namespace numeric_delivery_detail {
inline signal_contracts::Status retain_history_row_payload(const signal_contracts::NumericGatherOutput& input,
    const signal_contracts::FrameLimits& limits,signal_contracts::BufferPool& payload,
    signal_contracts::BufferPool& metadata,DeliveredNumericHistoryRow& candidate) noexcept {
    using namespace signal_contracts;
    if(!valid_history_row(input,candidate.filled_count,candidate.capacity))return Status::malformed;
    const auto status=retain_numeric_delivery(candidate.compact.context,candidate.compact.delivery,input.frame,
        Status::ok,limits,payload,metadata,candidate.compact,true);
    if(status!=Status::ok)return status;
    copy_history_metadata(input,candidate);
    return Status::ok;
}
}
inline signal_contracts::Status retain_numeric_history_row(
    std::shared_ptr<const NumericDeliveryContext> context,DeliveryStamp delivery,NumericHistoryEvent event,
    const signal_contracts::NumericGatherOutput& input,std::uint64_t filled_count,std::uint64_t capacity,
    std::uint64_t ordinal,const signal_contracts::FrameLimits& limits,signal_contracts::BufferPool& payload,
    signal_contracts::BufferPool& metadata,DeliveredNumericHistoryRow& out) noexcept {
    using namespace signal_contracts;
    if(!context || !context->contract)return Status::invalid_argument;
    if(!numeric_delivery_detail::valid_history_contract(*context,filled_count,capacity))return Status::incompatible_contract;
    auto candidate=numeric_delivery_detail::history_event(context,delivery,event,filled_count,capacity,ordinal);
    if(event==NumericHistoryEvent::Row) {
        const auto status=numeric_delivery_detail::retain_history_row_payload(input,limits,payload,metadata,candidate);
        if(status!=Status::ok)return status;
    } else candidate.compact.status=event==NumericHistoryEvent::Unavailable?SessionStatus::unavailable:SessionStatus::ok;
    out=std::move(candidate);return Status::ok;
}

}
