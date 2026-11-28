// SPDX-License-Identifier: AGPL-3.0-or-later
#include "internal.h"
#include <mir_graph_adapters/placement.h>
#include <stdexcept>
namespace mir_classical_graph::detail {
domain::ProcessingSupport assess(const NumericOperationNodeView& n,const NumericOperationProfile& profile) noexcept {
    Plan p;domain::ProcessingSupport out;
    if(!plan(n,profile,p) || !numeric_operation_descriptor_required_bytes(n,profile.admission,out.resources.plan_bytes) ||
       !numeric_operation_add_bytes(out.resources.plan_bytes,sizeof(Operation)) || !numeric_operation_add_bytes(out.resources.plan_bytes,factory_bytes()))return out;
    out.resources.scratch_bytes=p.kernel_bytes;
    if(!numeric_operation_add_bytes(out.resources.scratch_bytes,p.buffer_bytes))return {};
    out.resources.stack_bytes=4096;out.supported=true;return out;
}
namespace {
void require_port(NumericOperationPolicy& policy,domain::PortDirection direction,domain::PortId port) {
    if(direction==domain::PortDirection::Output || port!=0)
        policy.clocks.push_back({direction,port,0,NumericOperationClockKind::MatchInput,0,false});
    NumericOperationAxisRule axis;
    axis.direction=direction;axis.port=port;
    axis.kind=NumericOperationAxisKind::Declaration;axis.mode=CoordinateMode::None;
    policy.axes.push_back(axis);
    axis.axis=1;
    policy.axes.push_back(axis);
}
void require_pitch_metadata(NumericOperationPolicy& policy,const Plan& p) {
    policy.clocks.push_back({domain::PortDirection::Input,0,0,NumericOperationClockKind::SampleRate,double(p.rate),true});
    if(p.pitch_unit==a::PitchOutputUnit::Hertz)return;
    NumericOperationMeaningRule pitch_output;
    pitch_output.direction=domain::PortDirection::Output;
    pitch_output.excluded_unit=NumericUnit::Hertz;
    policy.meanings.push_back(std::move(pitch_output));
}
void require_ports(NumericOperationPolicy& out,const Plan& p) {
    for(std::size_t i=0;i<p.input_count;++i)out.inputs.push_back({domain::PortId(i),NumericInputUse::Frame,true,ValueDomain::AnyIeee});
    out.output_values.assign(p.output_count,ValueDomain::AnyIeee);
    for(std::size_t i=0;i<p.input_count;++i)require_port(out,domain::PortDirection::Input,domain::PortId(i));
    for(std::size_t i=0;i<p.output_count;++i)require_port(out,domain::PortDirection::Output,domain::PortId(i));
}
}
NumericOperationPolicy policy(const Plan& p) {
    NumericOperationPolicy out;out.mode=NumericOperationMode::ContinuingStream;out.match=NumericInputMatch::SessionSequence;
    out.execution=execution_capability(domain::ProcessingOperation::Transform);
    out.execution.max_emissions=p.output_count;out.execution.max_pending_inputs=p.input_count;
    out.session=NumericInputSession::SharedProvenance;out.arithmetic_failure=NumericOperationFailure::PreserveState;
    require_ports(out,p);
    if(p.kind==Kind::Pitch)require_pitch_metadata(out,p);
    return out;
}
class Factory final:public NumericOperationFactory,public std::enable_shared_from_this<Factory> {
public:
    Status describe(const NumericOperationNodeView& n,std::shared_ptr<const NumericOperationDescriptor>& out) const override {
        Plan p;if(!identify(n.kind,p))return Status::unavailable;
        // Describe does not invent a runtime budget. Geometry/ports are checked
        // by assess/prepare against the caller's unchanged explicit profile.
        if(!geometry(n,p) || !controls(n,p))return Status::invalid_argument;
        p.input_count=input_count(p.kind);
        p.output_count=output_count(p.kind);
        return own_numeric_operation_descriptor(n,policy(p),out,this);
    }
    domain::ProcessingSupport assess(const NumericOperationNodeView& n,const NumericOperationProfile& profile) const noexcept override {return detail::assess(n,profile);}
    Status prepare(std::shared_ptr<const NumericOperationDescriptor> d,const NumericOperationProfile& profile,std::unique_ptr<PreparedNumericOperation>& out) const override {
        if(!d || d->factory_identity!=this)return Status::invalid_argument;auto n=NumericOperationNodeView(d->node);Plan p;
        if(!plan(n,profile,p))return Status::invalid_argument;
        try {auto next=std::make_unique<Operation>(std::move(d),shared_from_this(),profile,p);domain::ProcessingResources actual;
            const auto bound=detail::assess(n,profile).resources;
            if(!next->owned_resources(actual) || actual.plan_bytes>bound.plan_bytes || actual.scratch_bytes>bound.scratch_bytes || actual.stack_bytes>bound.stack_bytes)return Status::overflow;
            out=std::move(next);return Status::ok;
        }catch(const std::bad_alloc&){return Status::overflow;}catch(const std::invalid_argument&){return Status::invalid_argument;}
    }
};
std::size_t factory_bytes() noexcept {return sizeof(Factory);}
}
namespace mir_classical_graph {
namespace {
constexpr domain::ParameterDescriptor pitch_controls_for_editor[]={{
    "silence",domain::ParameterClassification::Processing,domain::ParameterValueKind::Number,
    mir_classical_ports::aubio::pitch_min_silence,mir_classical_ports::aubio::pitch_max_silence,
    mir_classical_ports::aubio::pitch_default_silence,{}}};

bool pitch_placement(std::string_view kind,const mir_graph_adapters::OperationPlacement& placement,
    domain::ConfiguredProcessingNode& output) {
    using signal_contracts::NumericLiteral;
    using signal_contracts::NumericUnit;
    auto placement_number=[](std::uint32_t value){return NumericLiteral(std::uint64_t(value));};
    domain::ConfiguredProcessingNode node;
    node.id=0;
    node.kind=kind;
    node.inputs={placement.pcm_input};
    node.outputs.resize(2);
    const auto& settings=placement.settings;
    node.parameters=domain::TransformProcessingParameters{{
        {"frame_size",placement_number(settings.fft_size)},{"hop_size",placement_number(settings.packet_samples)},
        {"sample_rate",placement_number(settings.sample_rate)},
        {"silence",NumericLiteral(mir_classical_ports::aubio::pitch_default_silence)}}};
    if(!placement_scalar_output(placement,0,NumericUnit::Hertz,node.outputs[0]) ||
       !placement_scalar_output(placement,1,NumericUnit::Unspecified,node.outputs[1]))return false;
    output=std::move(node);
    return true;
}

void append_named(std::vector<mir_graph_adapters::OperationRegistration>& out,const std::shared_ptr<const dataflow_runtime::NumericOperationFactory>& f){
    auto add=[&](std::string kind){out.push_back({mir_reference_ports::SourceLibrary::Aubio,std::move(kind),f});};
    for(auto name:{"schmitt","fcomb","mcomb","yin","yinfast","yinfft","specacf","default"}){
        out.push_back({mir_reference_ports::SourceLibrary::Aubio,"mir.aubio.pitch."+std::string(name),f,
            "Aubio pitch (%1)",pitch_placement,true,pitch_controls_for_editor});
    }
    for(auto name:{"energy","hfc","complex","phase","wphase","kl","mkl","specdiff","specflux","default","old_default","complexdomain"}){
        add("mir.aubio.onset."+std::string(name));add("mir.aubio.specdesc."+std::string(name));}
}
}
std::vector<mir_graph_adapters::OperationRegistration> aubio_registrations() {
    auto f=std::make_shared<detail::Factory>();std::vector<mir_graph_adapters::OperationRegistration> out;append_named(out,f);
    auto add=[&](std::string kind){out.push_back({mir_reference_ports::SourceLibrary::Aubio,std::move(kind),f});};
    for(auto name:{"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"}){add("mir.aubio.onset."+std::string(name));add("mir.aubio.statistics."+std::string(name));}
    for(auto name:{"tss","spectral_whitening","peakpicker"})add("mir.aubio."+std::string(name));return out;
}
}
