#include "operation_kernel_state.h"
#include "node_state.h"
#include "preparation_support.h"
#include "frame_access.h"
#include "signal_time.h"
#include <dsp_kernels/array_math.h>
#include <signal_contracts/native_float_rows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
namespace dataflow_runtime::detail {
using namespace domain;using namespace signal_contracts;
namespace {
dsp_kernels::ArrayMath sdk_array_operation(ArrayMathOperation operation) noexcept {
    switch(operation){
    case ArrayMathOperation::Add:return dsp_kernels::ArrayMath::Add;
    case ArrayMathOperation::Divide:return dsp_kernels::ArrayMath::Divide;
    case ArrayMathOperation::Subtract:return dsp_kernels::ArrayMath::Subtract;
    case ArrayMathOperation::Multiply:return dsp_kernels::ArrayMath::Multiply;
    }
    return dsp_kernels::ArrayMath::Multiply;
}
dsp_kernels::ArrayMathOptions arithmetic_options(const OperationKernelState& kernel) noexcept {
    dsp_kernels::ArrayMathOptions options{sdk_array_operation(kernel.array_operation),kernel.input.size(),
        kernel.factor_ready.size(),kernel.binary_left_input,kernel.frame_input,{}};
    if(kernel.array_operation==ArrayMathOperation::Add && kernel.clamp_floor)options.floor=kernel.minimum;
    return options;
}
Status arithmetic_value(const OperationKernelState& kernel,const dsp_kernels::ArrayMathOptions& options,
                        std::size_t sample,double& value) noexcept {
    return kernel.factors64.empty()?dsp_kernels::array_math_at(options,kernel.factors,sample,value):
        dsp_kernels::array_math_at(options,kernel.factors64,sample,value);
}
Status store_product_value(MutableNumericView& output,std::size_t sample,double value) noexcept {
    const ElementIndex index{0,sample/output.actual[1],sample%output.actual[1]};
    if(output.contract->dtype==DType::Float64)return store_element(output,index,value);
    return std::abs(value)>std::numeric_limits<float>::max()?Status::overflow:store_element(output,index,float(value));
}
Status render_product_elements(const OperationKernelState& kernel,const dsp_kernels::ArrayMathOptions& options,
    MutableNumericView& output) noexcept {
    for(std::size_t sample=0;sample<output.actual[0]*output.actual[1];++sample){
        double value=0;auto status=arithmetic_value(kernel,options,sample,value);
        if(status==Status::ok)status=store_product_value(output,sample,value);
        if(status!=Status::ok)return status;
    }
    return Status::ok;
}
Status render_packed_product(OperationKernelState& kernel,const dsp_kernels::ArrayMathOptions& options,
    std::span<std::byte> destination) noexcept {
    const auto samples=std::span(kernel.output).first(destination.size()/sizeof(float));
    const auto status=dsp_kernels::array_math_float32(options,kernel.factors,samples);
    if(status==Status::ok)std::memcpy(destination.data(),samples.data(),destination.size());
    return status;
}
Status render_product(OperationKernelState& kernel,const PlanNode& node,State& state) noexcept {
    auto output=mutable_output(node,state,0);output.actual=kernel.product_actual;
    const auto options=arithmetic_options(kernel);
    const auto packed=packed_native_float32_vector_bytes(output);
    const auto status=packed.empty()?render_product_elements(kernel,options,output):render_packed_product(kernel,options,packed);
    if(status!=Status::ok)kernel.product_pending=kernel.product_triggered=false;
    return status;
}
Status retain_product_coordinates(State& state,const NumericView& source) noexcept {
    for(std::size_t axis=0;axis<2;++axis)if(source.contract->coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE){
        auto& coordinates=state.numeric_outputs[0].coordinates[axis];const auto bytes=source.coordinates.axes[axis];
        if(bytes.size()!=source.actual[axis]*sizeof(double) || bytes.size()>coordinates.size())return Status::incompatible_contract;
        std::copy(bytes.begin(),bytes.end(),coordinates.begin());
    }
    return Status::ok;
}
Status retain_product_frame(OperationKernelState& kernel,State& state,const DataFrameView& frame,const NumericView& source) noexcept {
    const auto status=retain_product_coordinates(state,source);if(status!=Status::ok)return status;
    if(frame.stamp.stream_id.size()>kernel.data_stream.size())return Status::exhausted;
    std::copy(frame.stamp.stream_id.begin(),frame.stamp.stream_id.end(),kernel.data_stream.begin());
    kernel.stream_size=frame.stamp.stream_id.size();kernel.product_stamp=frame.stamp;kernel.product_stamp.stream_id={};kernel.product_pending=true;kernel.product_actual=source.actual;
    return Status::ok;
}
Status load_product_value(OperationKernelState& kernel,std::size_t destination,const NumericView& source,std::size_t index) noexcept {
    if(kernel.factors64.empty())return load_element(source,{0,index/source.actual[1],index%source.actual[1]},kernel.factors[destination]);
    if(source.contract->dtype==DType::Float64)return load_element(source,{0,index/source.actual[1],index%source.actual[1]},kernel.factors64[destination]);
    float value=0;const auto status=load_element(source,{0,index/source.actual[1],index%source.actual[1]},value);
    kernel.factors64[destination]=value;return status;
}
Status copy_product_lane(OperationKernelState& kernel,const PlanNode& node,std::size_t lane,const NumericView& source) noexcept {
    const auto count=kernel.input.size(),actual=source.actual[0]*source.actual[1];
    const bool scalar=source.contract->shape.rank==Rank::Scalar;
    const bool row=source.contract->shape.rank==Rank::Vector && std::get<NumericContract>(node.numeric_input).shape.rank==Rank::Matrix;
    if(row && source.actual[0]!=std::get<NumericContract>(node.numeric_input).shape.extents[1].maximum)return Status::incompatible_contract;
    const auto loaded=actual && (scalar || row)?count:actual;
    for(std::size_t sample=0;sample<loaded;++sample){
        const auto index=scalar?0:row?sample%actual:sample;
        const auto status=load_product_value(kernel,lane*count+sample,source,index);if(status!=Status::ok)return status;
    }
    return Status::ok;
}
bool copy_packed_product_lane(OperationKernelState& kernel,const PlanNode& node,std::size_t lane,const NumericView& source) noexcept {
    if(kernel.factors.empty() || source.contract->shape.rank!=Rank::Vector ||
        std::get<NumericContract>(node.numeric_input).shape.rank==Rank::Matrix)return false;
    const auto target=std::span(kernel.factors).subspan(lane*kernel.input.size(),source.actual[0]);
    return try_read_native_float32_row(source,0,target);
}
Status retain_product_lane(OperationKernelState& kernel,const PlanNode& node,std::size_t lane,const NumericView& source) noexcept {
    const auto status=copy_packed_product_lane(kernel,node,lane,source)?Status::ok:copy_product_lane(kernel,node,lane,source);
    if(status!=Status::ok)return status;
    kernel.factor_actual[lane]=source.actual;kernel.factor_ready[lane]=true;
    return Status::ok;
}
Status validate_product_lane(OperationKernelState& kernel,std::size_t lane,const DataFrameView& frame,const FrameLimits& limits) noexcept {
    if(lane>=kernel.factor_ready.size())return Status::invalid_argument;
    Status status=Status::unavailable;
    if(frame.stamp.available){
        const auto* source=std::get_if<NumericView>(&frame.payload);
        status=!source || !source->actual[1] || source->actual[0]>kernel.input.size()/source->actual[1]?Status::incompatible_contract:validate_values(*source,ValueDomain::FiniteOnly,limits);
    }
    if(status!=Status::ok){kernel.factor_ready[lane]=false;kernel.product_pending=kernel.product_triggered=false;}
    return status;
}
MutableNumericView product_output(const OperationKernelState& kernel,const PlanNode& node,State& state) noexcept {
    auto output=mutable_output(node,state,0);output.actual=kernel.product_actual;
    for(std::size_t axis=0;axis<2;++axis)if(output.contract->coordinates[axis].mode==CoordinateMode::ExplicitFloat64LE)
        output.coordinates.axes[axis]={state.numeric_outputs[0].coordinates[axis].data(),output.actual[axis]*sizeof(double)};
    return output;
}
bool product_lane_shape_matches(const OperationKernelState& kernel,const PlanNode& node,Rank rank,std::size_t lane) noexcept {
    if(kernel.factor_initial_ready[lane])return true;
    const auto shape=std::get<NumericContract>(node.endpoint_plan->inputs[lane].contract).shape.rank;
    if(shape==Rank::Scalar)return true;
    const auto actual=kernel.factor_actual[lane];
    return rank==Rank::Matrix && shape==Rank::Vector?actual[0]==kernel.product_actual[1]:actual==kernel.product_actual;
}
bool product_shapes_match(const OperationKernelState& kernel,const PlanNode& node) noexcept {
    const auto rank=std::get<NumericContract>(node.numeric_input).shape.rank;
    for(std::size_t lane=0;lane<kernel.factor_actual.size();++lane)
        if(!product_lane_shape_matches(kernel,node,rank,lane))return false;
    return true;
}
Status publish_product(OperationKernelState& kernel,const PlanNode& node,State& state) noexcept {
    if(!kernel.product_pending || std::find(kernel.factor_ready.begin(),kernel.factor_ready.end(),0)!=kernel.factor_ready.end())return Status::would_block;
    if(!product_shapes_match(kernel,node)){kernel.product_pending=kernel.product_triggered=false;return Status::incompatible_contract;}
    const auto status=render_product(kernel,node,state);if(status!=Status::ok)return status;
    auto stamp=kernel.product_stamp;
    stamp.stream_id={kernel.data_stream.data(),kernel.stream_size};kernel.product_pending=kernel.product_triggered=false;
    state.numeric_frames[0]={stamp,product_output(kernel,node,state).view()};return Status::ok;
}
Status accept_enabled_product(OperationKernelState& kernel,const PlanNode& node,State& state,std::size_t lane,const DataFrameView& frame) noexcept {
    const auto& source=std::get<NumericView>(frame.payload);
    kernel.factor_ready[lane]=false;
    const auto loaded=retain_product_lane(kernel,node,lane,source);
    if(loaded!=Status::ok){kernel.product_pending=kernel.product_triggered=false;return loaded;}
    if(lane==kernel.trigger_input)kernel.product_triggered=true;
    if(lane==kernel.frame_input){
        const auto retained=retain_product_frame(kernel,state,frame,source);
        if(retained!=Status::ok){kernel.product_pending=kernel.product_triggered=false;return retained;}
    }
    return kernel.trigger_input==automatic_array_trigger || kernel.product_triggered?publish_product(kernel,node,state):Status::would_block;
}
Status disabled_product(OperationKernelState& kernel,const PlanNode& node,State& state,std::size_t lane,const DataFrameView& frame,const FrameLimits& limits) noexcept {
    if(lane!=kernel.frame_input)return Status::would_block;
    const auto retained=retain_product_frame(kernel,state,frame,std::get<NumericView>(frame.payload));
    kernel.product_pending=kernel.product_triggered=false;if(retained!=Status::ok)return retained;
    auto output=product_output(kernel,node,state);const auto status=fill_silence(output,limits);
    if(status==Status::ok)state.numeric_frames[0]={frame.stamp,output.view()};
    return status;
}
}
Status accept_array_product(OperationKernelState& kernel,const PlanNode& node,State& state,std::size_t lane,const DataFrameView& frame,const FrameLimits& limits) noexcept {
    const auto valid=validate_product_lane(kernel,lane,frame,limits);if(valid!=Status::ok)return valid;
    if(!node.node.enabled)return disabled_product(kernel,node,state,lane,frame,limits);
    return accept_enabled_product(kernel,node,state,lane,frame);
}
}
