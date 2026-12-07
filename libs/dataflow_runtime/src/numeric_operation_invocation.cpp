#include "numeric_operation_bridge.h"
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace dataflow_runtime::detail {
using namespace signal_contracts;
void NumericOperationBindingAccess::read_identity(NumericOperationOrigin& out,const FrameStamp& in) noexcept {
    auto& s=out.identity_;s.sequence=in.sequence;s.source_sequence=in.source_sequence;s.generation=in.generation;
    s.epoch=in.epoch;s.graph_revision=in.graph_revision;s.producer_epoch=in.producer_epoch;s.discontinuity=in.discontinuity;
}
void NumericOperationBindingAccess::read_timing(NumericOperationOrigin& out,const FrameStamp& in) noexcept {
    auto& s=out.identity_;s.timestamp=in.timestamp_ticks;s.sample_begin=in.sample_begin;s.sample_count=in.sample_count;
    s.interval=in.has_sample_interval;s.latency_samples=in.latency_samples;s.latency_numerator=in.latency_seconds.numerator;
    s.latency_denominator=in.latency_seconds.denominator;s.frequency_dependent_latency=in.frequency_dependent_latency;
}
void NumericOperationBindingAccess::write_identity(const NumericOperationOrigin& in,FrameStamp& out) noexcept {
    const auto& s=in.identity_;out.sequence=s.sequence;out.source_sequence=s.source_sequence;out.generation=s.generation;
    out.epoch=s.epoch;out.graph_revision=s.graph_revision;out.producer_epoch=s.producer_epoch;out.discontinuity=s.discontinuity;
}
void NumericOperationBindingAccess::write_timing(const NumericOperationOrigin& in,FrameStamp& out) noexcept {
    const auto& s=in.identity_;out.timestamp_ticks=s.timestamp;out.sample_begin=s.sample_begin;out.sample_count=s.sample_count;
    out.has_sample_interval=s.interval;out.latency_samples=s.latency_samples;out.latency_seconds={s.latency_numerator,s.latency_denominator};
    out.frequency_dependent_latency=s.frequency_dependent_latency;
}
NumericOperationOrigin NumericOperationBindingAccess::origin(const NumericOperationInvocation& call,std::size_t index) noexcept {
    NumericOperationOrigin result;read_identity(result,call.inputs[index].stamp);read_timing(result,call.inputs[index].stamp);
    result.clock_=call.clocks[index];result.authority_=call.authority;result.invocation_=call.generation;
    result.coordinate_group_=call.coordinate_groups[index];return result;
}
NumericOperationOrigin NumericOperationBindingAccess::trailing_extent(NumericOperationOrigin origin,std::size_t samples) noexcept {
    origin.trailing_extent_=true;origin.extent_samples_=samples;return origin;
}
bool NumericOperationBindingAccess::extent_matches(const NumericOperationOutput& output,const NumericOperationPolicy& policy) noexcept {
    const auto& origin=output.origin;
    return !origin.trailing_extent_ || (policy.trailing_extent_output==output.port && output.value.contract &&
        output.value.contract->shape.rank==Rank::Vector && origin.extent_samples_==output.value.actual[0] &&
        (origin.publication_==NumericOperationPublication::Frame || origin.publication_==NumericOperationPublication::DisabledFrame));
}
Status NumericOperationBindingAccess::apply_extent(const NumericOperationOrigin& origin,FrameStamp& stamp) noexcept {
    const auto count=origin.extent_samples_;
    if(!count || !stamp.has_sample_interval){
        stamp.has_sample_interval=false;stamp.sample_begin=0;stamp.sample_count=0;return Status::ok;
    }
    if(!std::in_range<std::int64_t>(count) || !std::in_range<std::int64_t>(stamp.sample_count) ||
       stamp.sample_begin>INT64_MAX-std::int64_t(stamp.sample_count))return Status::overflow;
    const auto stop=stamp.sample_begin+std::int64_t(stamp.sample_count);
    if(stop<INT64_MIN+std::int64_t(count))return Status::overflow;
    stamp.sample_begin=stop-std::int64_t(count);stamp.sample_count=count;return Status::ok;
}
NumericOperationOrigin NumericOperationBindingAccess::publication(NumericOperationOrigin origin,NumericOperationPublication mode) noexcept {
    origin.publication_=mode;return origin;
}
bool NumericOperationBindingAccess::same_session(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    const auto& x=a.identity_;const auto& y=b.identity_;
    return a.authority_==b.authority_ && x.producer_epoch==y.producer_epoch && x.generation==y.generation &&
        x.epoch==y.epoch && x.graph_revision==y.graph_revision;
}
bool NumericOperationBindingAccess::precedes(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    return same_session(a,b) && a.clock_ && b.clock_ && a.clock_->domain==b.clock_->domain &&
        a.clock_->tick==b.clock_->tick && a.identity_.timestamp<b.identity_.timestamp;
}
bool NumericOperationBindingAccess::consecutive(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    const auto& x=a.identity_;const auto& y=b.identity_;
    return a.authority_ && precedes(a,b) && a.clock_->sample_rate==b.clock_->sample_rate &&
        !y.discontinuity && y.sequence>x.sequence && y.sequence-x.sequence==1 && x.interval==y.interval &&
        (!x.interval || (x.sample_count && x.sample_count==y.sample_count && y.sample_begin>x.sample_begin));
}
bool NumericOperationBindingAccess::same_observation(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    const auto& x=a.identity_;const auto& y=b.identity_;
    return same_session(a,b) && x.sequence==y.sequence && x.source_sequence==y.source_sequence && x.timestamp==y.timestamp;
}
bool NumericOperationBindingAccess::same_step(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    const auto& x=a.identity_;const auto& y=b.identity_;
    return same_session(a,b) && x.sequence==y.sequence && x.source_sequence==y.source_sequence && x.timestamp==y.timestamp &&
        x.interval==y.interval && (!x.interval || (x.sample_begin==y.sample_begin && x.sample_count==y.sample_count));
}
bool NumericOperationBindingAccess::same_coordinates(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {
    return a.authority_==b.authority_ && a.invocation_==b.invocation_ && a.coordinate_group_==b.coordinate_group_;
}
NumericOperationCoordinateWriter NumericOperationBindingAccess::writer(const NumericOperationInvocation& call,std::size_t index) noexcept {
    NumericOperationCoordinateWriter result;result.lease_=call.lease;result.generation_=call.generation;result.output_=index;
    for(std::size_t axis=0;axis<2;++axis)if(call.outputs[index].contract->coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE)result.axes_|=1u<<axis;
    return result;
}
bool NumericOperationBindingAccess::valid_writer(const NumericOperationCoordinateWriter& writer,const NumericOperationInvocation& call,std::size_t output) noexcept {
    return writer.lease_ && writer.lease_==call.lease && writer.lease_->active==&call && writer.generation_==call.generation && writer.output_==output;
}
Status NumericOperationBindingAccess::write(NumericOperationOutput& output,std::size_t axis,std::size_t index,double value) noexcept {
    const auto& writer=output.coordinates;const auto* call=writer.lease_?writer.lease_->active:nullptr;
    if(!call || !valid_writer(writer,*call,writer.output_) || writer.output_>=call->output_buffers.size() ||
       &call->output_buffers[writer.output_]!=&output || !writer.available(axis) || !std::isfinite(value))return Status::invalid_argument;
    const auto bytes=call->coordinate_storage[writer.output_][axis];if(index>=bytes.size()/8)return Status::buffer_too_small;
    const auto bits=std::bit_cast<std::uint64_t>(value);
    for(std::size_t byte=0;byte<8;++byte)bytes[index*8+byte]=std::byte((bits>>(byte*8))&255);
    return Status::ok;
}
Status NumericOperationBindingAccess::axis(NumericOperationOutput& output,std::size_t axis,std::size_t count) noexcept {
    const auto& writer=output.coordinates;auto* call=writer.lease_?writer.lease_->active:nullptr;
    if(!call || !valid_writer(writer,*call,writer.output_) || writer.output_>=call->output_buffers.size() ||
       &call->output_buffers[writer.output_]!=&output || !writer.available(axis))return Status::invalid_argument;
    if(count!=output.value.actual[axis] || count>call->coordinate_storage[writer.output_][axis].size()/8)return Status::buffer_too_small;
    call->coordinate_counts[writer.output_][axis]=count;return Status::ok;
}
namespace {
bool clock_matches(const NumericOperationClock& a,const ClockContract& b) noexcept {
    return a.domain==b.domain && a.tick==b.tick_seconds && a.sample_rate==b.sample_rate;
}
}
namespace {
double first_explicit_second(const NumericView& view) noexcept {
    const auto bytes=view.coordinates.axes[0];
    const auto axis=view.contract->coordinates[0];
    if(axis.mode!=CoordinateMode::ExplicitFloat64LE || axis.unit!=NumericUnit::Seconds || bytes.size()<8)
        return std::numeric_limits<double>::quiet_NaN();
    std::uint64_t bits=0;
    for(unsigned byte=0;byte<8;++byte)bits|=std::uint64_t(std::to_integer<unsigned>(bytes[byte]))<<(byte*8);
    return std::bit_cast<double>(bits);
}
double snapshot_clock_seconds(const DataFrameView& frame,const ClockContract& clock) noexcept {
    if(clock.tick_seconds.denominator && clock.tick_seconds.numerator)
        return double(frame.stamp.timestamp_ticks)*double(clock.tick_seconds.numerator)/double(clock.tick_seconds.denominator);
    if(frame.stamp.has_sample_interval && clock.sample_rate)
        return double(frame.stamp.sample_begin)/clock.sample_rate;
    return std::numeric_limits<double>::quiet_NaN();
}
Status write_snapshot_start(NumericOperationOutput& out,const NumericOperationInput& in,
    const DataFrameView& frame,double rate) noexcept {
    const auto* view=std::get_if<NumericView>(&frame.payload);
    if(!view)return Status::incompatible_contract;
    const auto explicit_start=first_explicit_second(*view);
    const auto newest=snapshot_clock_seconds(frame,view->contract->clock);
    const auto frames=in.value.actual[0];
    const auto value=std::isfinite(explicit_start)?explicit_start:newest-double(frames?frames-1:0)/rate;
    if(!std::isfinite(value))return Status::incompatible_contract;
    out.value.actual={1,1};
    return store_element(out.value,{0,0,0},value);
}
}
Status NumericOperationBindingAccess::snapshot_start(NumericOperationOutput& out,const NumericOperationInput& in,double rate) noexcept {
    const auto& writer=out.coordinates;
    const auto* call=writer.lease_?writer.lease_->active:nullptr;
    if(!call || !call->policy || call->policy->snapshot_start_output!=out.port ||
       writer.output_>=call->outputs.size() || writer.output_>=call->output_buffers.size() ||
       !valid_writer(writer,*call,writer.output_) || &out!=&call->output_buffers[writer.output_] ||
       !out.value.contract || out.value.contract->shape.rank!=Rank::Scalar || out.value.contract->dtype!=DType::Float64 ||
       call->outputs[writer.output_].contract->unit!=NumericUnit::Seconds || !std::isfinite(rate) || rate<=0)return Status::invalid_argument;
    for(std::size_t i=0;i<call->input_buffers.size();++i){
        if(&in!=&call->input_buffers[i] || in.port!=0 || i>=call->inputs.size() || in.status!=Status::ok)continue;
        return write_snapshot_start(out,in,call->inputs[i],rate);
    }
    return Status::incompatible_contract;
}
Status NumericOperationBindingAccess::stamp(const NumericOperationOrigin& origin,const ClockContract& output,
    const std::shared_ptr<const NumericOperationAuthority>& owner,FrameStamp& stamp) noexcept {
    if(!origin.authority_ || origin.authority_!=owner || !origin.clock_ ||
       unsigned(origin.publication_)>unsigned(NumericOperationPublication::DisabledFrame))return Status::incompatible_contract;
    stamp={};write_identity(origin,stamp);
    if(clock_matches(*origin.clock_,output)){
        if(origin.publication_==NumericOperationPublication::Frame || origin.publication_==NumericOperationPublication::Point)write_timing(origin,stamp);
        if(origin.publication_==NumericOperationPublication::DisabledFrame)stamp.timestamp_ticks=origin.identity_.timestamp;
    }
    if(origin.publication_==NumericOperationPublication::Point){stamp.has_sample_interval=false;stamp.sample_begin=0;stamp.sample_count=0;}
    return origin.trailing_extent_?apply_extent(origin,stamp):Status::ok;
}
} // namespace dataflow_runtime::detail
namespace dataflow_runtime {
NumericOperationOrigin numeric_operation_origin(NumericOperationOrigin origin,NumericOperationPublication mode) noexcept {return detail::NumericOperationBindingAccess::publication(std::move(origin),mode);}
NumericOperationOrigin numeric_operation_trailing_extent(NumericOperationOrigin origin,std::size_t samples) noexcept {
    return detail::NumericOperationBindingAccess::trailing_extent(std::move(origin),samples);
}
signal_contracts::Status numeric_operation_write_snapshot_start(NumericOperationOutput& out,const NumericOperationInput& in,double rate) noexcept {
    return detail::NumericOperationBindingAccess::snapshot_start(out,in,rate);
}
bool numeric_operation_same_session(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::same_session(a,b);}
bool numeric_operation_precedes(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::precedes(a,b);}
bool numeric_operation_consecutive(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::consecutive(a,b);}
bool numeric_operation_same_observation(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::same_observation(a,b);}
bool numeric_operation_same_step(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::same_step(a,b);}
bool numeric_operation_same_coordinates(const NumericOperationOrigin& a,const NumericOperationOrigin& b) noexcept {return detail::NumericOperationBindingAccess::same_coordinates(a,b);}
signal_contracts::Status numeric_operation_coordinate(NumericOperationOutput& output,std::size_t axis,std::size_t index,double value) noexcept {return detail::NumericOperationBindingAccess::write(output,axis,index,value);}
signal_contracts::Status numeric_operation_axis(NumericOperationOutput& output,std::size_t axis,std::size_t count) noexcept {return detail::NumericOperationBindingAccess::axis(output,axis,count);}
}
