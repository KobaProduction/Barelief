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
    out.inputs.reserve(p.inputs);
    for(const auto& in:n.inputs)out.inputs.push_back({in.id,NumericInputUse::Frame,true,ValueDomain::FiniteOnly});
    const auto direction=domain::PortDirection::Input;
    if(p.kind==EssentiaKind::SharedRate && p.inputs==2)out.snapshot_start_output=3;
    if(p.kind==EssentiaKind::SharedPulse)out.snapshot_start_output=2;
    if(p.kind==EssentiaKind::SharedLegacy)out.snapshot_start_output=4;
    if(p.kind==EssentiaKind::SharedTrajectory)out.snapshot_start_output=1;
    if(p.kind==EssentiaKind::SharedFeatures){
        out.trailing_extent_output=13;
        out.clocks.push_back({direction,0,0,NumericOperationClockKind::SampleRate,p.adapted.sample_rate,true});
        out.clocks.push_back({direction,1,0,NumericOperationClockKind::MatchInput,0,false});
        out.clocks.push_back({direction,2,0,NumericOperationClockKind::MatchInput,0,false});
        out.axis_matches.push_back({direction,1,0,0,0,true,true});
        NumericOperationAxisRule axis;axis.kind=NumericOperationAxisKind::Uniform;axis.unit=NumericUnit::Hertz;
        axis.step=double(p.adapted.sample_rate)/double(p.adapted.fft_size);axis.allow_index=true;axis.allow_absent=true;
        out.axes.push_back(axis);
    }
    if(p.kind==EssentiaKind::SharedRate && p.inputs==3)
        out.meanings.push_back({direction,2,{}, {NumericUnit::Seconds},std::nullopt});
    out.output_values.assign(p.outputs,ValueDomain::FiniteOnly);return out;
}
}
