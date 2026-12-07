#include "numeric_extension_state.h"
#include "preparation_support.h"
#include <signal_contracts/native_float_rows.h>
#include <algorithm>
#include <cstring>

namespace dataflow_runtime::detail {
namespace {
bool copy_native_float_vector(const NumericView& source,const MutableNumericView& destination,
                              std::span<float> storage) noexcept {
    if(destination.contract->shape.rank!=Rank::Vector || destination.planes.size()!=1 ||
       destination.actual[0]>storage.size())return false;
    const auto& plane=destination.planes.front();
    if(plane.offset || plane.stride_bytes[0]!=sizeof(float))return false;
    return try_read_native_float32_row(source,0,storage.first(destination.actual[0]));
}
bool dense_native_float_matrix(const NumericView& value) noexcept {
    const auto& contract=*value.contract;
    const auto& encoding=contract.representation;
    return contract.dtype==DType::Float32 && contract.shape.rank==Rank::Matrix &&
        encoding.encoding==StorageEncoding::Native && encoding.valid_bits==0 &&
        encoding.layout==ChannelLayout::Planar && value.planes.size()==1 &&
        !value.ring.capacity && !value.ring.oldest && value.ring.silence_mask.empty() && !value.semantic_silence;
}
bool matrix_byte_region(const NumericView& value,std::size_t stride,std::size_t bytes) noexcept {
    const auto& plane=value.planes.front();
    return plane.stride_bytes==std::array{stride,sizeof(float)} &&
        plane.offset<=value.storage.size() && bytes<=value.storage.size()-plane.offset;
}
bool copy_dense_float_matrix(const NumericView& source,MutableNumericView& destination) noexcept {
    const auto target=destination.view();
    if(!dense_native_float_matrix(source) || !dense_native_float_matrix(target) || source.actual!=target.actual)return false;
    std::size_t stride=0,bytes=0;
    if(!numeric_operation_mul_bytes(source.actual[1],sizeof(float),stride) ||
       !numeric_operation_mul_bytes(source.actual[0],stride,bytes) ||
       !matrix_byte_region(source,stride,bytes) || !matrix_byte_region(target,stride,bytes))return false;
    // Source geometry/values were validated; the latch owns its destination.
    if(bytes)std::memmove(destination.storage.data()+target.planes.front().offset,
                          source.storage.data()+source.planes.front().offset,bytes);
    return true;
}
Status copy_row(const NumericView& source,MutableNumericView& destination,std::size_t plane,std::size_t row) noexcept {
    for(std::size_t column=0;column<source.actual[1];++column){
        std::uint64_t bits=0;auto status=load_bits(source,{plane,row,column},source.contract->dtype,bits);
        if(status!=Status::ok)return status;
        status=store_bits(destination,{plane,row,column},destination.contract->dtype,bits);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
Status copy_values(const NumericView& source,MutableNumericView& destination,bool dense_copy) noexcept {
    if(dense_copy && copy_dense_float_matrix(source,destination))return Status::ok;
    for(std::size_t plane=0;plane<source.planes.size();++plane)for(std::size_t row=0;row<source.actual[0];++row){
        const auto status=copy_row(source,destination,plane,row);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
Status validate_source(const NumericInputLatch& latch,const DataFrameView& frame,const FrameLimits& limits) noexcept {
    const auto* source=std::get_if<NumericView>(&frame.payload);
    if(!source || !source->contract || source->ring.capacity || !frame.stamp.available)return Status::unavailable;
    if(!same_physical_contract(latch.contract,*source->contract) || frame.stamp.stream_id.size()>latch.stream.size())return Status::incompatible_contract;
    const auto status=validate_view(frame,limits);if(status!=Status::ok)return status;
    return validate_values(*source,latch.rule.values,limits);
}
Status copy_coordinates(const NumericView& source,NumericBuffer& destination) noexcept {
    for(std::size_t axis=0;axis<2;++axis){
        const auto bytes=source.coordinates.axes[axis];
        if(bytes.size()>destination.coordinates[axis].size())return Status::incompatible_contract;
        std::copy(bytes.begin(),bytes.end(),destination.coordinates[axis].begin());
    }
    return Status::ok;
}
bool same_snapshot_lineage(const FrameStamp& old,const FrameStamp& current) noexcept {
    return !current.discontinuity && old.producer_epoch==current.producer_epoch &&
        old.generation==current.generation && old.epoch==current.epoch && old.graph_revision==current.graph_revision &&
        current.sequence>old.sequence && current.source_sequence>=old.source_sequence &&
        current.timestamp_ticks>=old.timestamp_ticks && current.has_sample_interval==old.has_sample_interval;
}
bool same_bytes(std::span<const std::byte> first,std::span<const std::byte> second) noexcept {
    return first.size()==second.size() && (first.empty() || std::memcmp(first.data(),second.data(),first.size())==0);
}
std::span<const std::byte> dense_float_vector(const NumericView& value) noexcept {
    const auto& contract=*value.contract;
    const auto& type=contract.representation;
    if(contract.shape.rank!=Rank::Vector || contract.dtype!=DType::Float32 ||
       type.encoding!=StorageEncoding::Native || type.valid_bits || type.layout!=ChannelLayout::Planar ||
       value.planes.size()!=1 || value.semantic_silence || value.ring.capacity ||
       !value.coordinates.axes[0].empty() || !value.coordinates.axes[1].empty())return {};
    const auto& plane=value.planes.front();std::size_t bytes=0;
    if(plane.stride_bytes[0]!=sizeof(float) || plane.offset>value.storage.size() ||
       !numeric_operation_mul_bytes(value.actual[0],sizeof(float),bytes) || bytes>value.storage.size()-plane.offset)return {};
    return value.storage.subspan(plane.offset,bytes);
}
bool vector_overlap(const NumericView& old,const NumericView& current,const FrameStamp& before,const FrameStamp& after) noexcept {
    if(after.sequence-before.sequence!=1 || after.timestamp_ticks<=before.timestamp_ticks ||
       (after.has_sample_interval && (!before.sample_count || before.sample_count!=after.sample_count ||
        after.sample_begin<=before.sample_begin)))return false;
    const auto past=dense_float_vector(old),present=dense_float_vector(current);
    return past.size()>sizeof(float) && past.size()==present.size() &&
        same_bytes(past.subspan(sizeof(float)),present.first(present.size()-sizeof(float)));
}
bool overlapping_axes(const NumericView& old,const NumericView& current,std::size_t start,std::size_t prefix) noexcept {
    const auto timed=old.contract->coordinates[0];
    if(timed.mode!=CoordinateMode::ExplicitFloat64LE || timed.unit!=NumericUnit::Seconds)return false;
    const auto old_axis=old.coordinates.axes[0],new_axis=current.coordinates.axes[0];
    if(start>old_axis.size()/sizeof(double) || prefix>old_axis.size()/sizeof(double)-start ||
       prefix>new_axis.size()/sizeof(double))return false;
    return same_bytes(old_axis.subspan(start*sizeof(double),prefix*sizeof(double)),new_axis.first(prefix*sizeof(double))) &&
        same_bytes(old.coordinates.axes[1],current.coordinates.axes[1]);
}
bool overlapping_values(const NumericView& old,const NumericView& current,std::size_t start,std::size_t prefix) noexcept {
    if(!dense_native_float_matrix(old) || !dense_native_float_matrix(current) || old.actual[1]!=current.actual[1])return false;
    std::size_t stride=0,old_bytes=0,new_bytes=0;
    if(!numeric_operation_mul_bytes(old.actual[1],sizeof(float),stride) ||
       !numeric_operation_mul_bytes(old.actual[0],stride,old_bytes) ||
       !numeric_operation_mul_bytes(current.actual[0],stride,new_bytes))return false;
    if(!matrix_byte_region(old,stride,old_bytes) || !matrix_byte_region(current,stride,new_bytes))return false;
    const auto bytes=prefix*stride;
    return same_bytes(old.storage.subspan(old.planes.front().offset+start*stride,bytes),
                      current.storage.subspan(current.planes.front().offset,bytes));
}
}
MutableNumericView NumericInputLatch::mutable_view() noexcept {
    MutableNumericView result{&contract,buffer.storage(),buffer.planes,buffer.actual,{},{}};
    for(std::size_t axis=0;axis<2;++axis)if(contract.coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE)
        result.coordinates.axes[axis]={buffer.coordinates[axis].data(),buffer.actual[axis]*sizeof(double)};
    return result;
}
DataFrameView NumericInputLatch::frame() const noexcept {
    NumericView view{&contract,buffer.storage(),buffer.planes,buffer.actual,{},{}};
    for(std::size_t axis=0;axis<2;++axis)if(contract.coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE)
        view.coordinates.axes[axis]={buffer.coordinates[axis].data(),buffer.actual[axis]*sizeof(double)};
    auto time=stamp;time.stream_id={stream.data(),stream_size};time.available=ready;
    if(!ready)view.storage={};
    return {time,view};
}
NumericOperationInput NumericInputLatch::input() const noexcept {
    NumericBufferView view{&storage_contract,buffer.storage(),buffer.planes,buffer.actual,{}};
    std::span<const float> contiguous;
    if(ready && contract.dtype==DType::Float32 && contract.representation.encoding==StorageEncoding::Native &&
       buffer.floats.size()>=buffer.actual[0]*buffer.actual[1] && buffer.planes.size()==1 && !buffer.planes[0].offset &&
       buffer.planes[0].stride_bytes[0]==buffer.actual[1]*sizeof(float) &&
       (contract.shape.rank!=Rank::Matrix || buffer.planes[0].stride_bytes[1]==sizeof(float)))
        contiguous={buffer.floats.data(),buffer.actual[0]*buffer.actual[1]};
    if(!ready)view.storage={};
    return {rule.port,view,{},ready?Status::ok:Status::unavailable,contiguous,ready?overlap:NumericInputOverlap{}};
}
NumericInputOverlap NumericInputLatch::prove_overlap(const NumericView& current,const FrameStamp& incoming) noexcept {
    if(!overlap_anchor || !same_snapshot_lineage(stamp,incoming) ||
       incoming.stream_id!=std::string_view(stream.data(),stream_size))return {};
    const auto advance=incoming.sequence-stamp.sequence;
    if(advance>=current.actual[0])return {};
    const auto prefix=current.actual[0]-std::size_t(advance);
    const auto previous=buffer.actual[0];
    if(prefix<=2 || prefix>previous)return {};
    const auto old=mutable_view().view();
    if(current.contract->shape.rank==Rank::Vector)
        return vector_overlap(old,current,stamp,incoming)?NumericInputOverlap(previous,prefix):NumericInputOverlap{};
    const auto start=previous-prefix;
    return overlapping_axes(old,current,start,prefix) && overlapping_values(old,current,start,prefix)?
        NumericInputOverlap(previous,prefix):NumericInputOverlap{};
}
Status NumericInputLatch::retain(const DataFrameView& frame,const FrameLimits& limits,const NumericOperationPolicy& policy) noexcept {
    const auto status=validate_source(*this,frame,limits);if(status!=Status::ok)return status;
    const auto& source=std::get<NumericView>(frame.payload);
    const bool prove=policy.prove_snapshot_overlap && (contract.shape.rank==Rank::Matrix || rule.port==policy.trigger);
    overlap=prove?prove_overlap(source,frame.stamp):NumericInputOverlap{};
    overlap_anchor=false;
    return store_frame(frame,source,policy.dense_float_matrix_copy);
}
Status NumericInputLatch::store_frame(const DataFrameView& frame,const NumericView& source,bool dense_copy) noexcept {
    buffer.actual=source.actual;auto destination=mutable_view();
    if(!copy_native_float_vector(source,destination,buffer.floats)){
        const auto status=copy_values(source,destination,dense_copy);if(status!=Status::ok)return status;
    }
    const auto status=copy_coordinates(source,buffer);if(status!=Status::ok)return status;
    std::copy(frame.stamp.stream_id.begin(),frame.stamp.stream_id.end(),stream.begin());stream_size=frame.stamp.stream_id.size();
    stamp=frame.stamp;stamp.stream_id={};ready=true;return Status::ok;
}
bool NumericInputLatch::copy_state_from(const NumericInputLatch& other) noexcept {
    clear_overlap();
    if(!same_physical_contract(contract,other.contract) || buffer.storage().size()!=other.buffer.storage().size() || stream.size()!=other.stream.size())return false;
    std::copy(other.buffer.storage().begin(),other.buffer.storage().end(),buffer.storage().begin());
    for(std::size_t axis=0;axis<2;++axis){
        if(buffer.coordinates[axis].size()!=other.buffer.coordinates[axis].size())return false;
        std::copy(other.buffer.coordinates[axis].begin(),other.buffer.coordinates[axis].end(),buffer.coordinates[axis].begin());
    }
    std::copy(other.stream.begin(),other.stream.end(),stream.begin());stream_size=other.stream_size;
    buffer.actual=other.buffer.actual;stamp=other.stamp;stamp.stream_id={};ready=other.ready;return true;
}
} // namespace dataflow_runtime::detail
