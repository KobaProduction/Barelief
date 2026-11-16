// SPDX-License-Identifier: AGPL-3.0-or-later
#include "event_operations.h"
#include "frame_operation_io.h"
#include "parameter_values.h"
#include <algorithm>
#include <limits>

namespace rhythm_graph_adapters::detail {
using namespace rhythm_reference_ports;
using namespace signal_contracts;
namespace {
bool extent_setting(const dataflow_runtime::NumericOperationNodeView& node,bool& value) noexcept {
    const auto* setting=parameter(node,"preserve_source_extent");if(!setting)return true;
    const auto* flag=std::get_if<bool>(setting);if(!flag)return false;
    value=*flag;return true;
}
bool picker_plan(const dataflow_runtime::NumericOperationNodeView& node,EventPlan& plan) noexcept {
    std::size_t statistic=0;plan.kind=EventOperationKind::Picker;
    if(!integer_parameter(node,"pre",1,plan.picker.pre) || !integer_parameter(node,"post",5,plan.picker.post) ||
       !scalar_parameter(node,"threshold",.1f,plan.picker.threshold) || !integer_parameter(node,"statistic",0,statistic) || statistic>1)return false;
    plan.picker.statistic=ThresholdStatistic(statistic);
    if(!PreparedAdaptivePeakPicker::storage_bytes(plan.picker,plan.kernel_bytes))return false;
    plan.maximum=plan.picker.pre+plan.picker.post+1;return true;
}
bool decision_plan(const dataflow_runtime::NumericOperationNodeView& node,EventPlan& plan) noexcept {
    std::size_t hop=512,delay=2201,minimum=2205;plan.kind=EventOperationKind::Decision;
    if(!integer_parameter(node,"hop_samples",512,hop) || !hop || hop>std::numeric_limits<std::uint32_t>::max() ||
       !integer_parameter(node,"delay_samples",2201,delay) || !integer_parameter(node,"minimum_interval_samples",2205,minimum))return false;
    plan.decision={std::uint32_t(hop),std::uint64_t(minimum),std::uint64_t(delay)};return true;
}
bool scalar_input(const NumericBufferContract& contract,DType dtype) noexcept {
    return contract.dtype==dtype && contract.shape.rank==Rank::Scalar && contract.plane_count==1 &&
        contract.representation.normalization==Normalization::None;
}
bool supported_input(const dataflow_runtime::NumericOperationNodeView& node,const EventPlan& plan,domain::PortId port) noexcept {
    NumericBufferContract input,magnitude;if(!numeric_port(node,true,port,input) || !numeric_port(node,true,0,magnitude))return false;
    if(port==event_control_port)return scalar_input(input,DType::UInt8);
    if(port==1)return plan.kind==EventOperationKind::Decision && scalar_input(input,DType::UInt8);
    if(port!=0)return false;
    if(plan.kind==EventOperationKind::Decision)return scalar_input(input,DType::Float32);
    if(plan.kind==EventOperationKind::Picker)return input.dtype==DType::Float32 && input.shape.rank==Rank::Vector && input.plane_count==1 &&
        input.representation.encoding==StorageEncoding::Native && input.shape.extents[0]==ExtentBounds{plan.maximum,plan.maximum};
    return input.dtype==DType::Float32 && input.shape.rank==Rank::Vector && input.plane_count==1 &&
        input.representation.encoding==StorageEncoding::Native && input.shape.extents[0].minimum>=1;
}
bool supported_inputs(const dataflow_runtime::NumericOperationNodeView& node,const EventPlan& plan) noexcept {
    if(node.inputs.size()>(plan.kind==EventOperationKind::Decision?3:2))return false;
    NumericBufferContract required;if(!numeric_port(node,true,0,required) ||
        (plan.kind==EventOperationKind::Decision && !numeric_port(node,true,1,required)))return false;
    for(std::size_t i=0;i<node.inputs.size();++i){
        if(!supported_input(node,plan,node.inputs[i].id))return false;
        if(!operation_port_unique(node.inputs,i))return false;
    }
    return true;
}
}
bool event_operation_kind(std::string_view kind) noexcept {
    return kind=="AdaptivePeakPicker" || kind=="OnsetDecision" || kind=="PcmSilence";
}
bool plan_event_operation(const dataflow_runtime::NumericOperationNodeView& node,EventPlan& plan) noexcept {
    plan={};bool ready=false;if(!extent_setting(node,plan.preserve_source_extent))return false;
    if(node.kind=="AdaptivePeakPicker")ready=picker_plan(node,plan);
    else if(node.kind=="OnsetDecision")ready=decision_plan(node,plan);
    else if(node.kind=="PcmSilence"){
        plan.kind=EventOperationKind::Silence;ready=scalar_parameter(node,"threshold_db",-70,plan.silence_db) &&
            vector_capacity(node,domain::PortDirection::Input,0,plan.maximum) && plan.maximum;
    }
    return ready && supported_inputs(node,plan);
}
std::size_t event_output_count(const EventPlan& plan) noexcept {
    return plan.kind==EventOperationKind::Picker?5:plan.kind==EventOperationKind::Decision?3:1;
}
DType event_output_dtype(const EventPlan& plan,domain::PortId port) noexcept {
    if(plan.kind==EventOperationKind::Silence || (plan.kind==EventOperationKind::Picker && port==1) ||
        (plan.kind==EventOperationKind::Decision && port==2))return DType::UInt8;
    return plan.kind==EventOperationKind::Decision && port==1?DType::UInt64:DType::Float32;
}
}
