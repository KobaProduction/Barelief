// SPDX-License-Identifier: AGPL-3.0-or-later
#include "internal.h"
#include <algorithm>
namespace mir_classical_graph::detail {
namespace {
bool same_ports(const Plan& a,const Plan& b) noexcept {
    if(a.input_count!=b.input_count || a.output_count!=b.output_count)return false;
    for(std::size_t i=0;i<a.input_count;++i)if(!same_physical_contract(a.inputs[i],b.inputs[i]))return false;
    for(std::size_t i=0;i<a.output_count;++i)if(!same_physical_contract(a.outputs[i],b.outputs[i]))return false;return true;
}
}
Operation::Operation(std::shared_ptr<const NumericOperationDescriptor> descriptor,std::shared_ptr<const NumericOperationFactory> factory,const NumericOperationProfile& profile,Plan p):
    descriptor_(std::move(descriptor)),factory_(std::move(factory)),limits_(profile.admission),plan_(p),kernel_(prepare_kernel(p)) {
    for(std::size_t i=0;i<p.input_count;++i)buffers_[i].resize(p.input_rows[i]);
    if(p.kind==Kind::Tss)for(std::size_t i=2;i<6;++i)buffers_[i].resize(p.bins);
    if(p.kind==Kind::Whitening)buffers_[2].resize(p.bins);
}
std::unique_ptr<PreparedNumericOperation> Operation::clone() const {return std::make_unique<Operation>(*this);}
Status Operation::copy_state_from(const PreparedNumericOperation& other) noexcept {
    auto* source=dynamic_cast<const Operation*>(&other);
    if(!source || descriptor_->node.kind!=source->descriptor_->node.kind || !domain::same_processing_parameters(descriptor_->node.parameters,source->descriptor_->node.parameters) ||
       !same_ports(plan_,source->plan_))return Status::incompatible_contract;
    return copy_kernel(kernel_,source->kernel_)?Status::ok:Status::incompatible_contract;
}
void Operation::reset() noexcept {reset_kernel(kernel_);}
bool Operation::owned_resources(domain::ProcessingResources& out) const noexcept {
    domain::ProcessingResources r;
    if(!numeric_operation_descriptor_owned_bytes(*descriptor_,limits_,r.plan_bytes) || !numeric_operation_add_bytes(r.plan_bytes,sizeof(Operation)) ||
       !numeric_operation_add_bytes(r.plan_bytes,factory_bytes()))return false;
    r.scratch_bytes=kernel_bytes(kernel_);
    for(const auto& x:buffers_)if(!numeric_operation_add_bytes(r.scratch_bytes,x.capacity()*sizeof(float)))return false;
    r.stack_bytes=4096;out=r;return true;
}
Status Operation::read(std::span<const NumericOperationInput> inputs) noexcept {
    if(inputs.size()!=plan_.input_count)return Status::invalid_argument;
    for(std::size_t i=0;i<plan_.input_count;++i){auto* x=b::input_at(inputs,domain::PortId(i));if(!x)return Status::invalid_argument;
        auto status=b::read_values<float>(*x,plan_.inputs[i],buffers_[i],limits_.frame,ValueDomain::AnyIeee);if(status!=Status::ok)return status;}
    if(plan_.input_count==2 && !b::equal_frame_identity(*b::input_at(inputs,0),*b::input_at(inputs,1)))return Status::incompatible_contract;
    return Status::ok;
}
Status Operation::validate(std::span<NumericOperationOutput> outputs) noexcept {
    if(outputs.size()!=plan_.output_count)return Status::invalid_argument;
    for(std::size_t i=0;i<plan_.output_count;++i){auto* x=b::output_at(outputs,domain::PortId(i));
        if(!x || !x->value.contract || !same_physical_contract(*x->value.contract,plan_.outputs[i]))return Status::incompatible_contract;
        x->value.actual={plan_.output_rows[i],1};auto status=b::validate_output(*x,limits_.frame);if(status!=Status::ok)return status;}
    return Status::ok;
}
std::span<const float> Operation::output_data(std::size_t i,const std::array<float,6>& values) const noexcept {
    if(plan_.kind==Kind::Tss)return buffers_[i+2];
    if(plan_.kind==Kind::Whitening)return buffers_[i==0?2:1];return {&values[i],1};
}
Status Operation::write_one(std::size_t i,NumericOperationOutput& out,const NumericOperationOrigin& origin,const std::array<float,6>& values,std::uint32_t sample) noexcept {
    if(plan_.kind==Kind::Onset && i==3)return b::write_values<std::uint32_t>(out,std::span(&sample,1),1,1,origin,limits_.frame,ValueDomain::AnyIeee);
    return b::write_values<float>(out,output_data(i,values),plan_.output_rows[i],1,origin,limits_.frame,ValueDomain::AnyIeee);
}
Status Operation::write(std::span<NumericOperationOutput> outputs,const NumericOperationOrigin& origin,const std::array<float,6>& values,std::uint32_t sample) noexcept {
    for(std::size_t i=0;i<plan_.output_count;++i){const auto status=write_one(i,*b::output_at(outputs,domain::PortId(i)),origin,values,sample);if(status!=Status::ok)return status;}
    return Status::ok;
}
Status Operation::preflight(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs) noexcept {
    if(!b::disjoint_operation_buffers(inputs,outputs))return Status::invalid_argument;
    auto status=read(inputs);return status==Status::ok?validate(outputs):status;
}
Status Operation::stage(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,NumericOperationControl control) noexcept {
    const auto status=preflight(inputs,outputs);if(status!=Status::ok)return status;
    if(control.reset)reset();
    std::array<float,6> values{};std::uint32_t sample=0;
    if(control.enabled){if(!advance(kernel_,plan_,buffers_,values,sample))return Status::invalid_argument;}
    else for(auto& x:buffers_)std::fill(x.begin(),x.end(),0.f);
    return write(outputs,b::frame_origin(b::input_at(inputs,0),control.enabled),values,sample);
}
Status Operation::process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,NumericOperationControl control) noexcept {
    b::invalidate_outputs(outputs);
    if(inputs.empty()){
        if(control.reset)reset();
        if(control.reset || control.event==NumericOperationEvent::EndOfStream)return Status::ok;
    }
    return stage(inputs,outputs,control);
}
}
