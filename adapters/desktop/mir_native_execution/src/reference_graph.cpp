// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_native_execution/reference_graph.h>
#include <mir_classical_graph/factory.h>
#include <mir_graph_adapters/placement.h>
#include <mir_native_binding_support/typed_io.h>
#include <mir_silvet_ports/native_stages.h>

#include <algorithm>
#include <array>
#include <new>
#include <stdexcept>

namespace mir_native_execution {
namespace {
namespace b=mir_native_binding_support;
using namespace dataflow_runtime;
using namespace signal_contracts;
using mir_silvet_ports::SourceCompressor;
constexpr std::string_view compressor_kind="mir.silvet.compressor";
constexpr std::size_t stack_bytes=4096;

struct CompressorPlan {
    std::size_t samples=0,history_bytes=0;
    int sample_rate=44100;
};

bool compressor_ports(const NumericOperationNodeView& node,CompressorPlan& plan) noexcept {
    NumericBufferContract input,audio,gain;
    if(node.inputs.size()!=1 || node.outputs.size()!=2 || node.outputs[0].id!=0 || node.outputs[1].id!=1 ||
       !b::numeric_port(node,true,0,input) || !b::numeric_port(node,false,0,audio) ||
       !b::numeric_port(node,false,1,gain))return false;
    const auto count=input.shape.extents[0].maximum;
    if(!count || count>INT32_MAX || !b::fixed_mono_shape(input,DType::Float32,Rank::Vector,std::size_t(count)) ||
       !same_physical_contract(input,audio) || !b::fixed_mono_shape(gain,DType::Float32,Rank::Scalar,1))return false;
    plan.samples=std::size_t(count);
    return true;
}

bool plan_compressor(const NumericOperationNodeView& node,CompressorPlan& plan) noexcept {
    std::int64_t rate=44100;
    if(node.kind!=compressor_kind || !compressor_ports(node,plan) ||
       !b::signed_integer_parameter(node,"sampleRate",rate,rate) || rate<1 || rate>INT32_MAX)return false;
    plan.sample_rate=int(rate);
    return SourceCompressor::storage_bytes(plan.sample_rate,plan.history_bytes);
}

void compressor_axes(NumericOperationPolicy& policy) {
    NumericOperationAxisRule input_axis;
    input_axis.kind=NumericOperationAxisKind::Declaration;
    input_axis.mode=CoordinateMode::None;
    auto audio_axis=input_axis;
    audio_axis.direction=domain::PortDirection::Output;
    policy.axes={input_axis,audio_axis};
    input_axis.axis=1;audio_axis.axis=1;
    policy.axes.push_back(input_axis);
    policy.axes.push_back(audio_axis);
    audio_axis.port=1;
    policy.axes.push_back(audio_axis);
    audio_axis.axis=0;
    policy.axes.push_back(audio_axis);
}

NumericOperationPolicy compressor_policy() {
    NumericOperationPolicy policy;
    policy.execution=execution_capability(domain::ProcessingOperation::Transform);
    policy.execution.max_emissions=2;policy.execution.max_pending_inputs=1;
    policy.mode=NumericOperationMode::ContinuingStream;
    policy.match=NumericInputMatch::SessionSequence;
    policy.session=NumericInputSession::SharedProvenance;
    policy.arithmetic_failure=NumericOperationFailure::PreserveState;
    policy.inputs={{0,NumericInputUse::Frame,true,ValueDomain::AnyIeee}};
    policy.output_values={ValueDomain::AnyIeee,ValueDomain::AnyIeee};
    policy.clocks={{domain::PortDirection::Output,0,0,NumericOperationClockKind::MatchInput,0,false},
                   {domain::PortDirection::Output,1,0,NumericOperationClockKind::MatchInput,0,false}};
    compressor_axes(policy);
    NumericOperationMeaningRule audio_meaning;
    audio_meaning.direction=domain::PortDirection::Output;
    audio_meaning.same_contract_as_input=0;
    policy.meanings.push_back(std::move(audio_meaning));
    return policy;
}

class CompressorFactory;
class CompressorOperation final:public PreparedNumericOperation {
public:
    CompressorOperation(std::shared_ptr<const NumericOperationDescriptor> descriptor,
        std::shared_ptr<const NumericOperationFactory> factory,
        const domain::ProcessingAdmissionLimits& limits,CompressorPlan plan)
        :descriptor_(std::move(descriptor)),factory_(std::move(factory)),limits_(limits),
         stage_(plan.sample_rate),samples_(plan.samples) {}

    std::unique_ptr<PreparedNumericOperation> clone() const override {
        return std::make_unique<CompressorOperation>(*this);
    }
    Status copy_state_from(const PreparedNumericOperation& other) noexcept override;
    void reset() noexcept override {stage_.reset();}
    bool owned_resources(domain::ProcessingResources&) const noexcept override;
    Status process(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>,NumericOperationControl) noexcept override;

private:
    Status check_output(NumericOperationOutput*,std::size_t port,std::size_t count) const noexcept;
    Status read_input(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>) noexcept;
    Status process_input(std::span<const NumericOperationInput>,std::span<NumericOperationOutput>,NumericOperationControl) noexcept;
    Status publish(std::span<NumericOperationOutput>,const NumericOperationOrigin&,float gain) noexcept;

    std::shared_ptr<const NumericOperationDescriptor> descriptor_;
    std::shared_ptr<const NumericOperationFactory> factory_;
    domain::ProcessingAdmissionLimits limits_;
    SourceCompressor stage_;
    std::vector<float> samples_;
};

Status CompressorOperation::copy_state_from(const PreparedNumericOperation& other) noexcept {
    const auto* source=dynamic_cast<const CompressorOperation*>(&other);
    if(!source || source->samples_.size()!=samples_.size())return Status::incompatible_contract;
    const auto& a=descriptor_->node;
    const auto& c=source->descriptor_->node;
    if(!domain::same_processing_parameters(a.parameters,c.parameters) ||
       !same_physical_contract(a.inputs[0].contract.view(),c.inputs[0].contract.view()) ||
       !same_physical_contract(a.outputs[1].contract.view(),c.outputs[1].contract.view()))return Status::incompatible_contract;
    return stage_.copy_state_from(source->stage_)?Status::ok:Status::incompatible_contract;
}

Status CompressorOperation::check_output(NumericOperationOutput* output,std::size_t port,std::size_t count) const noexcept {
    const auto expected=descriptor_->node.outputs[port].contract.view();
    if(!output || !output->value.contract || !same_physical_contract(expected,*output->value.contract))
        return Status::incompatible_contract;
    output->value.actual={count,1};
    return b::validate_output(*output,limits_.frame);
}

Status CompressorOperation::read_input(std::span<const NumericOperationInput> inputs,
                                       std::span<NumericOperationOutput> outputs) noexcept {
    const auto* input=b::input_at(inputs,0);
    if(inputs.size()!=1 || !input || outputs.size()!=2 || !b::disjoint_operation_buffers(inputs,outputs))
        return Status::invalid_argument;
    const auto expected=descriptor_->node.inputs[0].contract;
    const auto status=b::read_values<float>(*input,expected,samples_,limits_.frame,ValueDomain::AnyIeee);
    if(status!=Status::ok)return status;
    const auto audio=check_output(b::output_at(outputs,0),0,samples_.size());
    return audio==Status::ok?check_output(b::output_at(outputs,1),1,1):audio;
}

Status CompressorOperation::publish(std::span<NumericOperationOutput> outputs,const NumericOperationOrigin& origin,float gain) noexcept {
    const auto status=b::write_values<float>(*b::output_at(outputs,0),samples_,samples_.size(),1,
        origin,limits_.frame,ValueDomain::AnyIeee);
    if(status!=Status::ok)return status;
    return b::write_values<float>(*b::output_at(outputs,1),std::span<const float>(&gain,1),1,1,
        origin,limits_.frame,ValueDomain::AnyIeee);
}

Status CompressorOperation::process(std::span<const NumericOperationInput> inputs,
    std::span<NumericOperationOutput> outputs,NumericOperationControl control) noexcept {
    b::invalidate_outputs(outputs);
    if(inputs.empty()){
        if(control.reset)reset();
        if(control.reset || control.event==NumericOperationEvent::EndOfStream)return Status::ok;
    }
    return process_input(inputs,outputs,control);
}
Status CompressorOperation::process_input(std::span<const NumericOperationInput> inputs,
    std::span<NumericOperationOutput> outputs,NumericOperationControl control) noexcept {
    const auto status=read_input(inputs,outputs);
    if(status!=Status::ok)return status;
    if(control.reset)reset();
    float gain=0;
    if(control.enabled){
        if(!stage_.process_into(samples_,samples_,gain))return Status::invalid_argument;
    }else std::fill(samples_.begin(),samples_.end(),0.f);
    return publish(outputs,b::frame_origin(b::input_at(inputs,0),control.enabled),gain);
}

class CompressorFactory final:public NumericOperationFactory,public std::enable_shared_from_this<CompressorFactory> {
public:
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& out) const override {
        if(node.kind!=compressor_kind)return Status::unavailable;
        CompressorPlan plan;
        if(!plan_compressor(node,plan))return Status::invalid_argument;
        return own_numeric_operation_descriptor(node,compressor_policy(),out,this);
    }
    domain::ProcessingSupport assess(const NumericOperationNodeView&,const NumericOperationProfile&) const noexcept override;
    Status prepare(std::shared_ptr<const NumericOperationDescriptor>,const NumericOperationProfile&,
                   std::unique_ptr<PreparedNumericOperation>&) const override;
private:
    Status allocate(std::shared_ptr<const NumericOperationDescriptor>,const domain::ProcessingAdmissionLimits&,
                    CompressorPlan,const domain::ProcessingResources&,std::unique_ptr<PreparedNumericOperation>&) const;
};

bool compressor_resources(std::size_t owned,std::size_t history,std::size_t samples,
                          domain::ProcessingResources& out) noexcept {
    std::size_t scratch=0,plan=owned;
    if(!numeric_operation_add_bytes(plan,sizeof(CompressorOperation)+sizeof(CompressorFactory)) ||
       !numeric_operation_mul_bytes(samples,sizeof(float),scratch) ||
       !numeric_operation_add_bytes(scratch,history))return false;
    out.plan_bytes=plan;
    out.scratch_bytes=scratch;
    out.stack_bytes=stack_bytes;
    return true;
}

bool CompressorOperation::owned_resources(domain::ProcessingResources& out) const noexcept {
    std::size_t owned=0;
    return numeric_operation_descriptor_owned_bytes(*descriptor_,limits_,owned) &&
        compressor_resources(owned,stage_.owned_bytes(),samples_.capacity(),out);
}

domain::ProcessingSupport CompressorFactory::assess(const NumericOperationNodeView& node,
                                                      const NumericOperationProfile& profile) const noexcept {
    CompressorPlan plan;
    std::size_t descriptor_bytes=0;
    domain::ProcessingSupport result;
    result.supported=plan_compressor(node,plan) &&
        numeric_operation_descriptor_required_bytes(node,profile.admission,descriptor_bytes) &&
        compressor_resources(descriptor_bytes,plan.history_bytes,plan.samples,result.resources);
    return result;
}

bool fits(const domain::ProcessingResources& actual,const domain::ProcessingResources& bound) noexcept {
    return actual.plan_bytes<=bound.plan_bytes && actual.scratch_bytes<=bound.scratch_bytes &&
        actual.stack_bytes<=bound.stack_bytes;
}

Status CompressorFactory::prepare(std::shared_ptr<const NumericOperationDescriptor> descriptor,
    const NumericOperationProfile& profile,std::unique_ptr<PreparedNumericOperation>& output) const {
    if(!descriptor || descriptor->factory_identity!=this)return Status::invalid_argument;
    const auto node=NumericOperationNodeView(descriptor->node);
    const auto support=assess(node,profile);
    CompressorPlan plan;
    if(!support.supported || !plan_compressor(node,plan))return Status::incompatible_contract;
    if(!fits(support.resources,profile.resources.maximum))return Status::exhausted;
    return allocate(std::move(descriptor),profile.admission,plan,support.resources,output);
}
Status CompressorFactory::allocate(std::shared_ptr<const NumericOperationDescriptor> descriptor,
    const domain::ProcessingAdmissionLimits& limits,CompressorPlan plan,const domain::ProcessingResources& bound,
    std::unique_ptr<PreparedNumericOperation>& output) const {
    try {
        auto next=std::make_unique<CompressorOperation>(std::move(descriptor),shared_from_this(),limits,plan);
        domain::ProcessingResources actual;
        if(!next->owned_resources(actual) || !fits(actual,bound))return Status::exhausted;
        output=std::move(next);
        return Status::ok;
    }catch(const std::bad_alloc&){return Status::exhausted;}
     catch(const std::invalid_argument&){return Status::invalid_argument;}
}
bool compressor_placement(std::string_view kind,const mir_graph_adapters::OperationPlacement& placement,
    domain::ConfiguredProcessingNode& output) {
    domain::ConfiguredProcessingNode node;
    node.id=0;
    node.kind=kind;
    node.inputs={placement.pcm_input};
    node.outputs={placement.pcm_input,{}};
    node.outputs[0].direction=domain::PortDirection::Output;
    node.parameters=domain::TransformProcessingParameters{{
        {"sampleRate",NumericLiteral(std::uint64_t(placement.settings.sample_rate))}}};
    if(!placement_scalar_output(placement,1,NumericUnit::Unspecified,node.outputs[1]))return false;
    output=std::move(node);
    return true;
}

std::vector<mir_graph_adapters::OperationRegistration> prepared_registrations() {
    auto registrations=mir_classical_graph::aubio_registrations();
    registrations.push_back({mir_reference_ports::SourceLibrary::Silvet,std::string(compressor_kind),
        std::make_shared<CompressorFactory>(),"Silvet compressor",compressor_placement});
    return registrations;
}
}

const std::vector<mir_graph_adapters::OperationRegistration>& reference_prepared_registrations() {
    static const auto registrations=prepared_registrations();
    return registrations;
}

signal_contracts::Status install_reference_graph_operations(dataflow_runtime::NumericRuntimeProfile& profile) {
    try {return mir_graph_adapters::install_mir_operations(profile,reference_prepared_registrations());}
    catch(const std::bad_alloc&){return signal_contracts::Status::exhausted;}
}
}
