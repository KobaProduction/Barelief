// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_operations.h"
#include <dsp_kernels/kernel_support.h>
namespace rhythm_graph_adapters::detail {
using namespace signal_contracts;using namespace dataflow_runtime;
namespace {
bool valid_output(const dataflow_runtime::NumericOperationPort& port,const BatchShape& shape,const FrameLimits& limits) noexcept {
    const auto& c=port.contract;
    return validate_contract(c,limits)==Status::ok &&
        c.dtype==shape.type && c.shape.rank==shape.rank && c.plane_count==1 &&
        c.representation.encoding==StorageEncoding::Native && c.representation.layout==ChannelLayout::Planar &&
        c.representation.normalization==Normalization::None && !c.representation.valid_bits &&
        c.shape.extents[0]==ExtentBounds{shape.variable?0:shape.rows,shape.rows} &&
        c.shape.extents[1]==ExtentBounds{shape.columns,shape.columns};
}
bool valid_ports(const dataflow_runtime::NumericOperationNodeView& n,const EssentiaPlan& p,const FrameLimits& limits) noexcept {
    for(const auto& input:n.inputs)if(validate_contract(input.contract.view(),limits)!=Status::ok)return false;
    for(std::size_t i=0;i<p.outputs;++i)
        if(n.outputs[i].id!=i || !valid_output(n.outputs[i],p.shapes[i],limits))return false;
    return true;
}

void set_essentia_inputs(NumericOperationPolicy& policy,NumericOperationPorts inputs,std::size_t count) {
    policy.inputs.reserve(count);
    for(const auto& input:inputs)
        policy.inputs.push_back({input.id,NumericInputUse::Frame,true,ValueDomain::FiniteOnly});
}

void set_shared_features_geometry(NumericOperationPolicy& policy,const EssentiaPlan& plan) {
    const auto direction=domain::PortDirection::Input;
    policy.trailing_extent_output=13;
    policy.clocks.push_back({direction,0,0,NumericOperationClockKind::SampleRate,plan.adapted.sample_rate,true});
    policy.clocks.push_back({direction,1,0,NumericOperationClockKind::MatchInput,0,false});
    policy.clocks.push_back({direction,2,0,NumericOperationClockKind::MatchInput,0,false});
    policy.axis_matches.push_back({direction,1,0,0,0,true,true});
    NumericOperationAxisRule axis;
    axis.kind=NumericOperationAxisKind::Uniform;
    axis.unit=NumericUnit::Hertz;
    axis.step=double(plan.adapted.sample_rate)/double(plan.adapted.fft_size);
    axis.allow_index=true;
    axis.allow_absent=true;
    policy.axes.push_back(axis);
}

void set_kind_policy(NumericOperationPolicy& policy,const EssentiaPlan& plan) {
    if(plan.kind==EssentiaKind::SharedRate && plan.inputs==2)policy.snapshot_start_output=3;
    if(plan.kind==EssentiaKind::SharedPulse)policy.snapshot_start_output=2;
    if(plan.kind==EssentiaKind::SharedLegacy)policy.snapshot_start_output=4;
    if(plan.kind==EssentiaKind::SharedTrajectory)policy.snapshot_start_output=1;
    if(plan.kind==EssentiaKind::SharedFeatures)set_shared_features_geometry(policy,plan);
    if(plan.kind==EssentiaKind::SharedRate && plan.inputs==3)
        policy.meanings.push_back({domain::PortDirection::Input,2,{}, {NumericUnit::Seconds},std::nullopt});
}
}
domain::ProcessingSupport assess_essentia_operation(const dataflow_runtime::NumericOperationNodeView& n,
    const NumericOperationProfile& profile) noexcept {
    EssentiaPlan p;domain::ProcessingSupport out;
    if(!essentia_operation_plan(n,p) || n.outputs.size()!=p.outputs || !valid_ports(n,p,profile.admission.frame))return {};
    if(!numeric_operation_descriptor_required_bytes(n,profile.admission,out.resources.plan_bytes) ||
       !numeric_operation_add_bytes(out.resources.plan_bytes,essentia_operation_object_bytes(p.kind)) ||
       !essentia_operation_storage(p,out.resources.scratch_bytes))return {};
    out.resources.stack_bytes=dsp_kernels::numeric_reference_stack_bytes;
    if(!numeric_operation_add_bytes(out.resources.stack_bytes,essentia_operation_object_bytes(p.kind)))return {};
    out.supported=true;return out;
}
NumericOperationPolicy essentia_operation_policy(const dataflow_runtime::NumericOperationNodeView& n) {
    EssentiaPlan p;if(!essentia_operation_plan(n,p))return {};
    NumericOperationPolicy out;out.mode=NumericOperationMode::IndependentBatch;
    if(p.kind==EssentiaKind::SharedFeatures)out.mode=NumericOperationMode::ContinuingStream;
    out.match=NumericInputMatch::SessionSequence;out.session=NumericInputSession::SharedProvenance;
    out.arithmetic_failure=NumericOperationFailure::ResetState;
    set_essentia_inputs(out,n.inputs,p.inputs);
    set_kind_policy(out,p);
    out.output_values.assign(p.outputs,ValueDomain::FiniteOnly);return out;
}
}
