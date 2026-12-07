#include "task_frame.h"
#include "frame_access.h"
#include "preparation_support.h"
#include <algorithm>
#include <cstring>

namespace dataflow_runtime::detail {
namespace {
bool packed_layout(const NumericView& view,std::size_t width,std::size_t row_bytes) noexcept {
    const auto& stride=view.planes.front().stride_bytes;
    switch(view.contract->shape.rank) {
    case Rank::Scalar:return true;
    case Rank::Vector:return stride[0]==width;
    case Rank::Matrix:return stride[0]==row_bytes && stride[1]==width;
    }
    return false;
}
std::size_t packed_width(const NumericContract& contract) noexcept {
    if(contract.representation.encoding!=StorageEncoding::Native)return 0;
    if(contract.dtype==DType::Float32)return sizeof(float);
    if(contract.dtype==DType::Int16 &&
       (!contract.representation.valid_bits || contract.representation.valid_bits==16))return sizeof(std::int16_t);
    return contract.dtype==DType::UInt8 && !contract.representation.valid_bits?1:0;
}
std::span<const std::byte> dense_values(const NumericView& view) noexcept {
    const auto& representation=view.contract->representation;
    const auto width=packed_width(*view.contract);
    if(!width || !representation.alignment || width%representation.alignment || view.planes.size()!=1 ||
       view.ring.capacity || view.semantic_silence)return {};
    std::size_t row=0,bytes=0;
    if(!numeric_mul(view.actual[1],width,row) || !numeric_mul(view.actual[0],row,bytes) ||
       !bytes || !packed_layout(view,width,row))return {};
    const auto start=view.planes.front().offset;
    if(start>view.storage.size() || bytes>view.storage.size()-start)return {};
    std::uint64_t first=0;
    if(load_bits(view,{},view.contract->dtype,first)!=Status::ok)return {};
    return view.storage.subspan(start,bytes);
}
bool copy_dense_values(const NumericView& source,MutableNumericView& target) noexcept {
    if(source.contract->dtype!=target.contract->dtype || source.contract->representation!=target.contract->representation ||
       source.contract->shape!=target.contract->shape)return false;
    const auto input=dense_values(source),output=dense_values(target.view());
    if(input.empty() || input.size()!=output.size())return false;
    std::memmove(target.storage.data()+target.planes.front().offset,input.data(),input.size());
    return true;
}
bool add_coordinate_bytes(const DataContract& contract,const NumericBuffer& prepared,std::size_t& bytes) noexcept {
    if(const auto* value=std::get_if<NumericContract>(&contract))for(std::size_t axis=0;axis<2;++axis) {
        if(value->coordinates[axis].mode!=CoordinateMode::ExplicitFloat64LE)continue;
        std::size_t coordinates=0;
        if(!numeric_mul(std::size_t(value->shape.extents[axis].maximum),sizeof(double),coordinates) ||
           !numeric_add(bytes,std::max(coordinates,prepared.coordinates[axis].capacity())))return false;
    }
    return true;
}
void prepare_frame_coordinates(const DataContract& contract,NumericBuffer& storage) {
    if(const auto* numeric=std::get_if<NumericContract>(&contract))
        for(std::size_t axis=0;axis<2;++axis)
            if(numeric->coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE)
                storage.coordinates[axis].resize(numeric->shape.extents[axis].maximum*sizeof(double));
}
Status copy_element_bits(const NumericView& source,MutableNumericView& target,ElementIndex index) noexcept {
    const auto dtype=source.contract->dtype;
    std::uint64_t bits=0;
    const auto status=load_bits(source,index,dtype,bits);
    return status==Status::ok?store_bits(target,index,dtype,bits):status;
}
}
bool TaskFrame::estimate(const DataContract& contract,const NumericBuffer& prepared,const FrameLimits& limits,
                          std::size_t& bytes,bool ring_only) noexcept {
    if(ring_only){bytes=limits.max_string_bytes;return numeric_add(bytes,prepared.planes.size()*sizeof(PlaneLayout)+512);}
    bytes=std::max(prepared.bytes.capacity(),prepared.silence_bytes);
    std::size_t floats=0,planes=0;
    if(!numeric_mul(prepared.floats.capacity(),sizeof(float),floats) ||
       !numeric_mul(prepared.planes.capacity(),sizeof(PlaneLayout),planes))return false;
    if(!numeric_add(bytes,floats) || !numeric_add(bytes,planes) || !numeric_add(bytes,limits.max_string_bytes))return false;
    return add_coordinate_bytes(contract,prepared,bytes) && numeric_add(bytes,512);
}
TaskFrame::TaskFrame(const DataContract& contract,const NumericBuffer& prepared,const FrameLimits& limits,bool ring_only)
    :contract_(contract),storage_(ring_only?NumericBuffer{}:prepared),stream_(limits.max_string_bytes),ring_only_(ring_only) {
    if(ring_only_){storage_.planes=prepared.planes;return;}
    const auto silent=storage_.silence_bytes;
    storage_.silence.reset();
    if(storage_.floats.empty() && storage_.bytes.size()<silent)storage_.bytes.resize(silent);
    prepare_frame_coordinates(contract_,storage_);
}

std::size_t TaskFrame::owned_bytes() const noexcept {
    return storage_.bytes.capacity()+storage_.floats.capacity()*sizeof(float)+
        storage_.planes.capacity()*sizeof(PlaneLayout)+stream_.capacity()+
        storage_.coordinates[0].capacity()+storage_.coordinates[1].capacity();
}

Status TaskFrame::coordinates(const NumericView& source,MutableNumericView& target) noexcept {
    for(std::size_t axis=0;axis<2;++axis) {
        const auto input=source.coordinates.axes[axis];auto& output=storage_.coordinates[axis];
        if(input.size()>output.size())return Status::exhausted;
        std::copy(input.begin(),input.end(),output.begin());
        target.coordinates.axes[axis]=std::span<const std::byte>(output).first(input.size());
    }
    return Status::ok;
}

Status TaskFrame::values(const NumericView& source,MutableNumericView& target) noexcept {
    if(copy_dense_values(source,target))return Status::ok;
    for(std::size_t plane=0;plane<source.planes.size();++plane)
        for(std::size_t row=0;row<source.actual[0];++row)
            for(std::size_t column=0;column<source.actual[1];++column) {
                const auto status=copy_element_bits(source,target,{plane,row,column});
                if(status!=Status::ok)return status;
            }
    return Status::ok;
}

Status TaskFrame::ring(const NumericView& source,const NumericContract& contract) noexcept {
    if(source.planes.size()>storage_.planes.size())return Status::exhausted;
    std::copy(source.planes.begin(),source.planes.end(),storage_.planes.begin());
    pinned_history_=true;auto captured=source;
    captured.contract=&contract;
    captured.planes=std::span<const PlaneLayout>(storage_.planes).first(source.planes.size());
    frame_.payload=captured;return Status::ok;
}

Status TaskFrame::rebind(const NumericView& source,const NumericContract& contract) noexcept {
    auto captured=source;captured.contract=&contract;
    frame_.payload=captured;return Status::ok;
}

Status TaskFrame::numeric(const NumericView& source,bool retain_input_view) noexcept {
    const auto* contract=std::get_if<NumericContract>(&contract_);
    if(!contract || !source.contract)return Status::incompatible_contract;
    if(!frame_.stamp.available)return rebind(without_numeric_payload(source),*contract);
    if(source.ring.capacity)return ring(source,*contract);
    if(ring_only_)return Status::incompatible_contract;
    if(retain_input_view)return rebind(source,*contract);
    return copy_numeric(source,*contract);
}
Status TaskFrame::copy_numeric(const NumericView& source,const NumericContract& contract) noexcept {
    if(source.planes.size()!=storage_.planes.size())return Status::incompatible_contract;
    MutableNumericView target{&contract,storage_.storage(),storage_.planes,source.actual,{},{}};
    {const auto status=coordinates(source,target);if(status!=Status::ok)return status;}
    {const auto status=values(source,target);if(status!=Status::ok)return status;}
    auto captured=target.view();captured.semantic_silence=source.semantic_silence;
    frame_.payload=captured;return Status::ok;
}

Status TaskFrame::capture(const DataFrameView& source,bool retain_input_view) noexcept {
    if(source.stamp.stream_id.size()>stream_.size())return Status::exhausted;
    frame_.stamp=source.stamp;pinned_history_=false;
    std::copy(source.stamp.stream_id.begin(),source.stamp.stream_id.end(),stream_.begin());
    frame_.stamp.stream_id={stream_.data(),source.stamp.stream_id.size()};
    if(const auto* value=std::get_if<NumericView>(&source.payload))return numeric(*value,retain_input_view);
    return structured(std::get<StructuredView>(source.payload).bytes);
}
Status TaskFrame::structured(std::span<const std::byte> bytes) noexcept {
    const auto* contract=std::get_if<StructuredContract>(&contract_);
    if(!contract)return Status::incompatible_contract;
    auto storage=storage_.storage();if(bytes.size()>storage.size())return Status::exhausted;
    std::copy(bytes.begin(),bytes.end(),storage.begin());
    frame_.payload=StructuredView{contract,std::span<const std::byte>(storage).first(bytes.size())};
    return Status::ok;
}
namespace {
std::size_t native_capture_width(DType dtype) noexcept {
    if(dtype==DType::Float32)return 4;
    return dtype==DType::Float64 || dtype==DType::UInt64?8:0;
}
std::array<std::size_t,2> maximum_capture_shape(const NumericContract& contract) noexcept {
    if(contract.shape.rank==Rank::Scalar)return {1,1};
    return {std::size_t(contract.shape.extents[0].maximum),
        contract.shape.rank==Rank::Matrix?std::size_t(contract.shape.extents[1].maximum):1};
}
Status capture_coordinates(const NumericView& input,const NumericBuffer& storage,TaskFrameCapturePlan& plan) noexcept {
    for(unsigned axis=0;axis<2;++axis){
        if(input.coordinates.axes[axis].size()>storage.coordinates[axis].size())return Status::exhausted;
        plan.coordinate_bytes[axis]=input.coordinates.axes[axis].size();
    }
    return Status::ok;
}
void copy_native_capture(const NumericView& source,const MutableNumericView& target,std::size_t width) noexcept {
    for(std::size_t row=0;row<source.actual[0];++row)for(std::size_t column=0;column<source.actual[1];++column){
        const auto input=source.planes[0].offset+row*source.planes[0].stride_bytes[0]+column*source.planes[0].stride_bytes[1];
        const auto output=target.planes[0].offset+row*target.planes[0].stride_bytes[0]+column*target.planes[0].stride_bytes[1];
        std::memmove(target.storage.data()+output,source.storage.data()+input,width);
    }
}
}
Status TaskFrame::preflight_dense_capture(const DataFrameView& source,const FrameLimits& limits,TaskFrameCapturePlan& plan) noexcept {
    plan={};const auto* input=std::get_if<NumericView>(&source.payload);const auto* contract=std::get_if<NumericContract>(&contract_);
    if(!input || !input->contract || !contract || ring_only_ || pinned_history_)return Status::incompatible_contract;
    if(!same_contract(*input->contract,*contract) || input->ring.capacity || input->semantic_silence || input->planes.size()!=1 || storage_.planes.size()!=1)
        return Status::incompatible_contract;
    if(contract->representation.encoding!=StorageEncoding::Native || contract->representation.valid_bits)return Status::incompatible_contract;
    const auto width=native_capture_width(contract->dtype);if(!width)return Status::incompatible_contract;
    if(source.stamp.stream_id.size()>stream_.size())return Status::exhausted;
    return preflight_dense_payload(source,*input,*contract,limits,plan,width);
}
namespace {
Status validate_capture_frames(const DataFrameView& source,const NumericView& input,const NumericContract& contract,
    const FrameLimits& limits,NumericView& capacity) noexcept {
    auto actual=source;actual.stamp.available=true;
    const auto readable=validate_view(actual,limits);if(readable!=Status::ok)return readable;
    auto frame=source;capacity=input;capacity.actual=maximum_capture_shape(contract);frame.payload=capacity;frame.stamp.available=true;
    return validate_view(frame,limits);
}
}
Status TaskFrame::preflight_dense_payload(const DataFrameView& source,const NumericView& input,const NumericContract& contract,
    const FrameLimits& limits,TaskFrameCapturePlan& plan,std::size_t width) noexcept {
    NumericView capacity;
    const auto valid=validate_capture_frames(source,input,contract,limits,capacity);if(valid!=Status::ok)return valid;
    MutableNumericView target{&contract,storage_.storage(),storage_.planes,capacity.actual,{},{}};
    return preflight_capture_target(source,input,target,limits,plan,width);
}
Status TaskFrame::preflight_capture_target(const DataFrameView& source,const NumericView& input,MutableNumericView target,
    const FrameLimits& limits,TaskFrameCapturePlan& plan,std::size_t width) noexcept {
    for(unsigned axis=0;axis<2;++axis)target.coordinates.axes[axis]=storage_.coordinates[axis];
    const auto writable=validate_mutable(target,limits);if(writable!=Status::ok)return writable;
    const auto coordinates_valid=capture_coordinates(input,storage_,plan);if(coordinates_valid!=Status::ok)return coordinates_valid;
    target.actual=input.actual;plan.source=source;plan.target=target;plan.width=width;plan.ready=true;return Status::ok;
}
void TaskFrame::apply_dense_capture(const TaskFrameCapturePlan& plan) noexcept {
    frame_.stamp=plan.source.stamp;pinned_history_=false;
    std::copy(plan.source.stamp.stream_id.begin(),plan.source.stamp.stream_id.end(),stream_.begin());
    frame_.stamp.stream_id={stream_.data(),plan.source.stamp.stream_id.size()};
    auto target=plan.target;const auto& source=std::get<NumericView>(plan.source.payload);
    if(frame_.stamp.available){
        for(unsigned axis=0;axis<2;++axis){
            std::copy_n(source.coordinates.axes[axis].begin(),plan.coordinate_bytes[axis],storage_.coordinates[axis].begin());
            target.coordinates.axes[axis]=std::span<const std::byte>(storage_.coordinates[axis]).first(plan.coordinate_bytes[axis]);
        }
        copy_native_capture(source,target,plan.width);frame_.payload=target.view();
    }else frame_.payload=without_numeric_payload(target.view());
}
} // namespace dataflow_runtime::detail
