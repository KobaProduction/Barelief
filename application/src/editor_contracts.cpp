#include <application/editor_contracts.h>
#include <domain/music/contracts.h>
#include <pipeline/session_frame_access.h>
#include <pipeline/graph_value_access.h>
#include <graph_core/graph_lifecycle.h>
#include <graph_core/frame_contract.h>
#include <graph_core/processing_values.h>
#include <algorithm>
#include <iterator>
#include <map>
#include <type_traits>
#include <utility>

namespace eg = application::editor_graph;
namespace en = application::editor_numeric;
namespace frames = graph_core::frames;
namespace values = graph_core::processing_values;

namespace {
template<class To,class From,class Convert>
std::vector<To> map_vector(const std::vector<From>& source,Convert convert) {
    std::vector<To> result;
    result.reserve(source.size());
    std::transform(source.begin(),source.end(),std::back_inserter(result),convert);
    return result;
}

frames::Ratio core(en::Ratio value) {return {value.numerator,value.denominator};}
en::Ratio edit(frames::Ratio value) {return {value.numerator,value.denominator};}
frames::ExtentBounds core(en::ExtentBounds value) {return {value.minimum,value.maximum};}
en::ExtentBounds edit(frames::ExtentBounds value) {return {value.minimum,value.maximum};}
frames::ShapeContract core(const en::ShapeContract& value) {
    return {frames::Rank(value.rank),{frames::Axis(value.axes[0]),frames::Axis(value.axes[1])},
        {core(value.extents[0]),core(value.extents[1])}};
}
en::ShapeContract edit(const frames::ShapeContract& value) {
    return {en::Rank(value.rank),{en::Axis(value.axes[0]),en::Axis(value.axes[1])},
        {edit(value.extents[0]),edit(value.extents[1])}};
}
frames::RepresentationContract core(const en::RepresentationContract& value) {
    return {frames::StorageEncoding(value.encoding),value.valid_bits,frames::BitPlacement(value.placement),
        frames::ChannelLayout(value.layout),frames::Normalization(value.normalization),value.alignment};
}
en::RepresentationContract edit(const frames::RepresentationContract& value) {
    return {en::StorageEncoding(value.encoding),value.valid_bits,en::BitPlacement(value.placement),
        en::ChannelLayout(value.layout),en::Normalization(value.normalization),value.alignment};
}
frames::AxisCoordinates core(const en::AxisCoordinates& value) {
    return {frames::CoordinateMode(value.mode),frames::NumericUnit(value.unit),core(value.origin),core(value.step)};
}
en::AxisCoordinates edit(const frames::AxisCoordinates& value) {
    return {en::CoordinateMode(value.mode),en::NumericUnit(value.unit),edit(value.origin),edit(value.step)};
}
frames::ClockContract core(const en::ClockContract& value) {
    return {value.domain,core(value.tick_seconds),value.sample_rate};
}
en::ClockContract edit(const frames::ClockContract& value) {
    return {value.domain,edit(value.tick_seconds),value.sample_rate};
}
frames::NumericContract core(const en::NumericContract& value) {
    return {frames::DType(value.dtype),core(value.shape),frames::Semantic(value.semantic),frames::Semantic(value.history_element),
        frames::Quantity(value.quantity),frames::NumericUnit(value.unit),value.channel_order,core(value.representation),
        {core(value.coordinates[0]),core(value.coordinates[1])},core(value.clock)};
}
en::NumericContract edit(const frames::NumericContract& value) {
    return {en::DType(value.dtype),edit(value.shape),en::Semantic(value.semantic),en::Semantic(value.history_element),
        en::Quantity(value.quantity),en::NumericUnit(value.unit),value.channel_order,edit(value.representation),
        {edit(value.coordinates[0]),edit(value.coordinates[1])},edit(value.clock)};
}
frames::StructuredContract core(const en::StructuredContract& value) {
    return {value.schema,value.version,value.encoding,core(value.payload_bytes)};
}
en::StructuredContract edit(const frames::StructuredContract& value) {
    return {value.schema,value.version,value.encoding,edit(value.payload_bytes)};
}
frames::DataContract core(const en::DataContract& value) {
    return std::visit([](const auto& item)->frames::DataContract {return core(item);},value);
}
en::DataContract edit(const frames::DataContract& value) {
    return std::visit([](const auto& item)->en::DataContract {return edit(item);},value);
}
frames::Limits core(const en::FrameLimits& value) {
    return {value.max_planes,value.max_elements,value.max_payload_bytes,value.max_metadata_bytes,
        value.max_string_bytes,value.max_coordinate_bytes};
}
domain::ProcessingAdmissionLimits core(const eg::ProcessingAdmissionLimits& value) {
    domain::ProcessingAdmissionLimits result{value.max_nodes,value.max_edges,value.max_ports_per_node,
        value.max_parameters_per_node,value.max_text_bytes,value.max_owned_metadata_bytes,{}};
    values::set_frame_limits(result,core(value.frame));
    return result;
}
values::Dyadic core(const en::Dyadic& value) {return {value.numerator,value.exponent2};}
en::Dyadic edit(const values::Dyadic& value) {return {value.numerator,value.exponent2};}
values::Scaling core(const en::Scaling& value) {
    return {values::ScaleMode(value.mode),core(value.gain),core(value.offset)};
}
en::Scaling edit(const values::Scaling& value) {
    return {en::ScaleMode(value.mode),edit(value.gain),edit(value.offset)};
}
values::ConversionPolicy core(const en::ConversionPolicy& value) {
    return {values::Rounding(value.rounding),values::Overflow(value.overflow),values::PrecisionLoss(value.precision_loss),
        values::NonFinite(value.nonfinite),core(value.scaling),value.nan_replacement,value.negative_inf_replacement,
        value.positive_inf_replacement};
}
en::ConversionPolicy edit(const values::ConversionPolicy& value) {
    return {en::Rounding(value.rounding),en::Overflow(value.overflow),en::PrecisionLoss(value.precision_loss),
        en::NonFinite(value.nonfinite),edit(value.scaling),value.nan_replacement,value.negative_inf_replacement,
        value.positive_inf_replacement};
}
values::OscillatorParameters core(const en::OscillatorParameters& value) {
    return {value.id,value.enabled,value.frequency_hz,value.amplitude,value.phase_radians,value.attack_seconds,
        value.release_seconds};
}
en::OscillatorParameters edit(const values::OscillatorParameters& value) {
    return {value.id,value.enabled,value.frequency_hz,value.amplitude,value.phase_radians,value.attack_seconds,
        value.release_seconds};
}
eg::ProcessingDiagnostic edit(const domain::ProcessingDiagnostic& value) {
    return {eg::ProcessingError(value.error),value.node,value.port,value.edge,
        eg::ProcessingReason(value.reason),value.parameter};
}
}

namespace application::editor_graph {
struct OwnedProcessingContract::Storage {
    domain::OwnedProcessingContract contract;
    pipeline::SessionContract session;
};

struct ContractAccess {
    static OwnedProcessingContract own(domain::OwnedProcessingContract contract) {
        OwnedProcessingContract result;
        if (contract) {
            auto session=pipeline::own_session_contract(contract);
            result.storage_=std::make_shared<const OwnedProcessingContract::Storage>(
                OwnedProcessingContract::Storage{std::move(contract),std::move(session)});
        }
        return result;
    }
    static domain::OwnedProcessingContract core(const OwnedProcessingContract& value) {
        return value.storage_?value.storage_->contract:domain::OwnedProcessingContract{};
    }
};

en::DataContract OwnedProcessingContract::view() const noexcept {
    return storage_?edit(frames::describe(storage_->contract)):en::DataContract{};
}

std::size_t OwnedProcessingContract::owned_bytes() const noexcept {
    return storage_?storage_->contract.owned_bytes():0;
}

const pipeline::SessionContract& OwnedProcessingContract::session_contract() const noexcept {
    static const pipeline::SessionContract empty;
    return storage_?storage_->session:empty;
}

en::Status own_processing_contract(const en::DataContract& value,const en::FrameLimits& limits,
    std::size_t max_bytes,OwnedProcessingContract& out) {
    auto candidate=ContractAccess::core(out);
    const auto status=frames::own_contract(core(value),core(limits),max_bytes,candidate);
    if (status==frames::Status::ok) out=ContractAccess::own(std::move(candidate));
    return en::Status(status);
}
}

namespace {
domain::ProcessingPort core(const eg::ProcessingPort& value) {
    return {value.id,domain::PortDirection(value.direction),eg::ContractAccess::core(value.contract)};
}
eg::ProcessingPort edit(const domain::ProcessingPort& value) {
    return {value.id,eg::PortDirection(value.direction),eg::ContractAccess::own(value.contract)};
}
domain::ProcessingParameterValue core(const eg::ProcessingParameterValue& value) {
    return std::visit([](const auto& item)->domain::ProcessingParameterValue {
        if constexpr (std::is_same_v<std::decay_t<decltype(item)>,eg::NumericArray>)
            return domain::NumericArray{item.values};
        else return item;
    },value);
}
eg::ProcessingParameterValue edit(const domain::ProcessingParameterValue& value) {
    return std::visit([](const auto& item)->eg::ProcessingParameterValue {
        if constexpr (std::is_same_v<std::decay_t<decltype(item)>,domain::NumericArray>)
            return eg::NumericArray{item.values};
        else return item;
    },value);
}
domain::ProcessingParameter core(const eg::ProcessingParameter& value) {return {value.key,core(value.value)};}
eg::ProcessingParameter edit(const domain::ProcessingParameter& value) {return {value.key,edit(value.value)};}
domain::EndpointProcessingParameters core(const eg::EndpointProcessingParameters& value) {
    return {map_vector<domain::ProcessingParameter>(value.values,[](const auto& item){return core(item);})};
}
eg::EndpointProcessingParameters edit(const domain::EndpointProcessingParameters& value) {
    return {map_vector<eg::ProcessingParameter>(value.values,[](const auto& item){return edit(item);})};
}
domain::TransformProcessingParameters core(const eg::TransformProcessingParameters& value) {
    return {map_vector<domain::ProcessingParameter>(value.values,[](const auto& item){return core(item);})};
}
eg::TransformProcessingParameters edit(const domain::TransformProcessingParameters& value) {
    return {map_vector<eg::ProcessingParameter>(value.values,[](const auto& item){return edit(item);})};
}
domain::ConverterProcessingParameters core(const eg::ConverterProcessingParameters& value) {
    domain::ConverterProcessingParameters result;
    values::set_converter_policy(result,core(value.policy));
    return result;
}
eg::ConverterProcessingParameters edit(const domain::ConverterProcessingParameters& value) {
    return {edit(values::converter_policy(value))};
}
domain::RouteProcessingParameters core(const eg::RouteProcessingParameters& value) {
    return {value.outputs,value.selected,value.open,value.channels_per_stream};
}
eg::RouteProcessingParameters edit(const domain::RouteProcessingParameters& value) {
    return {value.outputs,value.selected,value.open,value.channels_per_stream};
}
domain::ReduceProcessingParameters core(const eg::ReduceProcessingParameters& value) {
    domain::ReduceProcessingParameters result{domain::NumericReduction(value.operation),domain::ReductionChannels(value.channels),
        domain::ReductionRows(value.rows),value.selected_channels};
    values::set_reduction_policy(result,{values::PrecisionLoss(value.precision_loss),values::Rounding(value.rounding)});
    return result;
}
eg::ReduceProcessingParameters edit(const domain::ReduceProcessingParameters& value) {
    const auto policy=values::reduction_policy(value);
    return {eg::NumericReduction(value.operation),eg::ReductionChannels(value.channels),
        eg::ReductionRows(value.rows),value.selected_channels,en::PrecisionLoss(policy.precision_loss),en::Rounding(policy.rounding)};
}
domain::HistoryProcessingParameters core(const eg::HistoryProcessingParameters& value) {return {value.capacity,value.filled_only};}
eg::HistoryProcessingParameters edit(const domain::HistoryProcessingParameters& value) {return {value.capacity,value.filled_only};}
domain::SignalGeneratorProcessingParameters core(const eg::SignalGeneratorProcessingParameters& value) {
    domain::SignalGeneratorProcessingParameters result;
    values::set_oscillators(result,map_vector<values::OscillatorParameters>(value.oscillators,[](const auto& item){return core(item);}));
    return result;
}
eg::SignalGeneratorProcessingParameters edit(const domain::SignalGeneratorProcessingParameters& value) {
    return {map_vector<en::OscillatorParameters>(values::oscillators(value),[](const auto& item){return edit(item);})};
}
domain::SampleClockProcessingParameters core(const eg::SampleClockProcessingParameters& value) {return {value.sample_rate,value.domain};}
eg::SampleClockProcessingParameters edit(const domain::SampleClockProcessingParameters& value) {return {value.sample_rate,value.domain};}
domain::MixerProcessingParameters core(const eg::MixerProcessingParameters& value) {
    return {domain::MixerMode(value.mode),map_vector<domain::MixerInputWeight>(value.weights,[](const auto& item){
        return domain::MixerInputWeight{item.port,item.weight};}),value.fifo_milliseconds,domain::MixerConsumption(value.consumption)};
}
eg::MixerProcessingParameters edit(const domain::MixerProcessingParameters& value) {
    return {eg::MixerMode(value.mode),map_vector<eg::MixerInputWeight>(value.weights,[](const auto& item){
        return eg::MixerInputWeight{item.port,item.weight};}),value.fifo_milliseconds,eg::MixerConsumption(value.consumption)};
}
domain::ProcessingParameters core(const eg::ProcessingParameters& value) {
    return std::visit([](const auto& item)->domain::ProcessingParameters {return core(item);},value);
}
eg::ProcessingParameters edit(const domain::ProcessingParameters& value) {
    return std::visit([](const auto& item)->eg::ProcessingParameters {return edit(item);},value);
}
domain::Edge core(const eg::Edge& value) {return {value.from,value.to,value.output_port,value.input_port,value.conversion};}
eg::Edge edit(const domain::Edge& value) {return {value.from,value.to,value.output_port,value.input_port,value.conversion};}
domain::ConfigurationBinding core(const eg::ConfigurationBinding& value) {
    return {value.from,value.to,domain::ConfigurationRole(value.output),domain::ConfigurationRole(value.input)};
}
eg::ConfigurationBinding edit(const domain::ConfigurationBinding& value) {
    return {value.from,value.to,eg::ConfigurationRole(value.output),eg::ConfigurationRole(value.input)};
}
}
namespace pipeline {
domain::ConfiguredProcessingNode core_editor_node(const eg::ConfiguredProcessingNode& value) {
    return {value.id,value.kind,core(value.parameters),
        map_vector<domain::ProcessingPort>(value.inputs,[](const auto& item){return core(item);}),
        map_vector<domain::ProcessingPort>(value.outputs,[](const auto& item){return core(item);}),
        value.enabled,value.clock_node};
}
eg::ConfiguredProcessingNode editor_node(const domain::ConfiguredProcessingNode& value) {
    return {value.id,value.kind,edit(value.parameters),
        map_vector<eg::ProcessingPort>(value.inputs,[](const auto& item){return edit(item);}),
        map_vector<eg::ProcessingPort>(value.outputs,[](const auto& item){return edit(item);}),
        value.enabled,value.clock_node};
}
namespace {
domain::NumericProcessingGraph core_graph(const eg::NumericProcessingGraph& value,
    std::vector<domain::ConfigurationBinding> bindings) {
    domain::NumericProcessingGraph result{value.graph_id,{value.versions.graph,value.versions.processing},
        map_vector<domain::ConfiguredProcessingNode>(value.nodes,core_editor_node),
        map_vector<domain::Edge>(value.edges,[](const auto& item){return core(item);}),{},
        std::move(bindings)};
    values::set_execution_interval(result,core(value.execution_interval));
    return result;
}
std::size_t execution_binding_count(const eg::NumericProcessingGraph& graph) noexcept {
    return std::count_if(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),
        [&](const auto& binding){return !eg::presentation_configuration_binding(graph,binding);});
}
domain::NumericProcessingGraph execution_graph(const eg::NumericProcessingGraph& graph,std::size_t count) {
    std::vector<domain::ConfigurationBinding> bindings;
    bindings.reserve(count);
    for(const auto& binding:graph.configuration_bindings)
        if(!eg::presentation_configuration_binding(graph,binding))bindings.push_back(core(binding));
    return core_graph(graph,std::move(bindings));
}
}
domain::NumericProcessingGraph core_editor_graph(const eg::NumericProcessingGraph& value) {
    return core_graph(value,map_vector<domain::ConfigurationBinding>(value.configuration_bindings,
        [](const auto& item){return core(item);}));
}
domain::NumericProcessingGraph core_execution_graph(const eg::NumericProcessingGraph& value) {
    return execution_graph(value,execution_binding_count(value));
}
bool core_admitted_execution_graph(const eg::NumericProcessingGraph& value,
    const domain::ProcessingAdmissionLimits& limits,domain::NumericProcessingGraph& out) {
    if(value.nodes.size()>limits.max_nodes || value.edges.size()>limits.max_edges)return false;
    const auto count=execution_binding_count(value);
    if(count>limits.max_edges-value.edges.size() || count>limits.max_owned_metadata_bytes/sizeof(domain::ConfigurationBinding))return false;
    auto candidate=execution_graph(value,count);
    std::size_t owned=0;
    if(values::owned_graph_bytes(candidate,limits,owned)!=frames::Status::ok)return false;
    out=std::move(candidate);return true;
}
eg::NumericProcessingGraph editor_graph(const domain::NumericProcessingGraph& value) {
    return {value.graph_id,{value.versions.graph,value.versions.processing},
        map_vector<eg::ConfiguredProcessingNode>(value.nodes,editor_node),
        map_vector<eg::Edge>(value.edges,[](const auto& item){return edit(item);}),edit(values::execution_interval(value)),
        map_vector<eg::ConfigurationBinding>(value.configuration_bindings,[](const auto& item){return edit(item);})};
}
domain::ProcessingAdmissionLimits core_editor_limits(const eg::ProcessingAdmissionLimits& limits) {return core(limits);}
eg::ProcessingAdmissionLimits editor_limits(const domain::ProcessingAdmissionLimits& value) {
    const auto f=frames::frame_limits(value);
    return {value.max_nodes,value.max_edges,value.max_ports_per_node,value.max_parameters_per_node,
        value.max_text_bytes,value.max_owned_metadata_bytes,
        {f.max_planes,f.max_elements,f.max_payload_bytes,f.max_metadata_bytes,f.max_string_bytes,f.max_coordinate_bytes}};
}
eg::OwnedProcessingContract editor_owned_contract(domain::OwnedProcessingContract value) {
    return eg::ContractAccess::own(std::move(value));
}
domain::OwnedProcessingContract core_editor_owned_contract(const eg::OwnedProcessingContract& value) {
    return eg::ContractAccess::core(value);
}
}
 
namespace application::editor_numeric {
std::span<const DTypeDescriptor> dtype_descriptors() noexcept {
    static const auto entries=[]{
        std::array<DTypeDescriptor,10> result{};
        const auto source=frames::dtype_descriptors();
        std::transform(source.begin(),source.end(),result.begin(),[](const auto& value) {
            return DTypeDescriptor{DType(value.type),value.bytes,value.alignment,value.signed_value,value.ieee};
        });
        return result;
    }();
    return entries;
}
const DTypeDescriptor* dtype_descriptor(DType value) noexcept {
    const auto values=dtype_descriptors();
    const auto found=std::find_if(values.begin(),values.end(),[value](const auto& item){return value==item.type;});
    return found==values.end()?nullptr:&*found;
}
std::span<const ResamplerPolicy> resampler_policies() noexcept {
    static const auto entries=[]{
        std::array<ResamplerPolicy,values::resampler_policy_count> result{};
        const auto source=values::resampler_policies();
        std::transform(source.begin(),source.end(),result.begin(),[](const auto& value) {
            return ResamplerPolicy{ResamplerMode(value.mode),value.id};
        });
        return result;
    }();
    return entries;
}
Status validate_contract(const DataContract& value,const FrameLimits& limits) noexcept {
    return Status(frames::validate_contract(core(value),core(limits)));
}
Status storage_width(const NumericContract& value,std::size_t& out) noexcept {
    return Status(frames::storage_width(core(value),out));
}
bool same_contract(const DataContract& first,const DataContract& second) noexcept {
    return frames::same_contract(core(first),core(second));
}
bool same_physical_contract(const DataContract& first,const DataContract& second) noexcept {
    return frames::same_physical_contract(core(first),core(second));
}
bool same_numeric_storage(const NumericContract& first,const NumericContract& second) noexcept {
    return frames::same_numeric_storage(core(first),core(second));
}
}
namespace application::editor_graph {
NodeRole node_role(NodeKind value) noexcept {return NodeRole(domain::node_role(domain::NodeKind(value)));}
bool is_view(NodeKind value) noexcept {return domain::is_view(domain::NodeKind(value));}
bool is_scalar_view(NodeKind value) noexcept {return domain::is_scalar_view(domain::NodeKind(value));}
std::string_view kind_id(NodeKind kind) noexcept {return domain::kind_id(domain::NodeKind(kind));}
std::optional<NodeKind> node_kind(std::string_view id) noexcept {
    const auto kind=domain::node_kind(id);
    return kind?std::optional{NodeKind(*kind)}:std::nullopt;
}
std::span<const NodeDescriptor> node_descriptors() {
    static const auto entries=[]{
        std::vector<NodeDescriptor> result;
        for (const auto& value:domain::node_descriptors())
            result.push_back({NodeKind(value.kind),value.id,NodeRole(value.role),value.view});
        return result;
    }();
    return entries;
}
static ParameterDescriptor edit_parameter(const domain::ParameterDescriptor& value) {
    return {value.key,ParameterClassification(value.classification),ParameterValueKind(value.value_kind),
        value.minimum,value.maximum,value.default_number,value.default_text,value.default_array};
}
std::span<const ParameterDescriptor> parameter_descriptors(NodeKind kind) {
    static const auto entries=[]{
        std::map<NodeKind,std::vector<ParameterDescriptor>> result;
        for (const auto& node:domain::node_descriptors()) {
            const auto source=domain::parameter_descriptors(node.kind);
            auto& entry=result[NodeKind(node.kind)];
            entry.reserve(source.size());
            std::transform(source.begin(),source.end(),std::back_inserter(entry),edit_parameter);
        }
        return result;
    }();
    const auto found=entries.find(kind);
    return found==entries.end()?std::span<const ParameterDescriptor>{}:std::span<const ParameterDescriptor>(found->second);
}
const ParameterDescriptor* parameter_descriptor(NodeKind kind,std::string_view key) {
    const auto values=parameter_descriptors(kind);
    const auto found=std::find_if(values.begin(),values.end(),[key](const auto& item){return key==item.key;});
    return found==values.end()?nullptr:&*found;
}
bool has_sample_rate_output(std::string_view kind) noexcept {return domain::has_sample_rate_output(kind);}
static_assert(rhythm_pcm_energy_input==domain::rhythm_pcm_energy_input);
std::string_view numeric_parameter_key(std::string_view kind,PortId port) noexcept {return domain::numeric_parameter_key(kind,port);}
bool auxiliary_observer_input(std::string_view kind,PortId port) noexcept {return domain::auxiliary_observer_input(kind,port);}
std::span<const ProcessingPort> data_inputs(const ConfiguredProcessingNode& node) noexcept {
    const auto ports=std::span<const ProcessingPort>(node.inputs);
    if (ports.empty()) return ports;
    const auto first=std::find_if(ports.begin(),ports.end(),[&](const auto& port){
        return !numeric_parameter_key(node.kind,port.id).empty();
    });
    return ports.first(std::size_t(first-ports.begin()));
}
std::span<const ProcessingPort> data_outputs(const ConfiguredProcessingNode& node) noexcept {
    auto ports=std::span<const ProcessingPort>(node.outputs);
    while (!ports.empty() && ((has_sample_rate_output(node.kind) && ports.back().id==sample_rate_output)
        || (domain::has_window_gain_output(node.kind) && (ports.back().id==coherent_gain_output || ports.back().id==power_gain_output))))
        ports=ports.first(ports.size()-1);
    return ports;
}
bool valid_execution_interval(en::Ratio value) noexcept {return values::valid_execution_interval(core(value));}
en::Status processing_versions_supported(const ProcessingVersions& value) noexcept {
    return en::Status(domain::processing_versions_supported({value.graph,value.processing}));
}
std::optional<MatrixCenterMethod> matrix_center_method(double value) noexcept {
    const auto method=domain::matrix_center_method(value);
    return method?std::optional{MatrixCenterMethod(*method)}:std::nullopt;
}
std::optional<ArrayMathOperation> array_math_operation(std::string_view value) noexcept {
    const auto operation=domain::array_math_operation(value);
    return operation?std::optional{ArrayMathOperation(*operation)}:std::nullopt;
}
ProcessingDiagnostic make_processing_node(std::string_view kind,NodeId id,const ProcessingAdmissionLimits& limits,
    ConfiguredProcessingNode& out,NodeFactorySettings settings) {
    domain::ConfiguredProcessingNode candidate;
    const auto result=domain::make_processing_node(kind,id,core(limits),candidate,
        {settings.sample_rate,settings.fft_size,settings.packet_samples,settings.history_capacity});
    if (result) out=pipeline::editor_node(candidate);
    return edit(result);
}
ProcessingDiagnostic make_processing_node(NodeKind kind,NodeId id,const ProcessingAdmissionLimits& limits,
    ConfiguredProcessingNode& out,NodeFactorySettings settings) {
    return make_processing_node(kind_id(kind),id,limits,out,settings);
}
ProcessingDiagnostic derive_processing_node_contracts(ConfiguredProcessingNode& node,const ProcessingAdmissionLimits& limits) {
    auto candidate=pipeline::core_editor_node(node);
    const auto result=domain::derive_processing_node_contracts(candidate,core(limits));
    if (result) node=pipeline::editor_node(candidate);
    return edit(result);
}
ProcessingDiagnostic configure_processing_input(ConfiguredProcessingNode& node,const en::DataContract& input,
    const ProcessingAdmissionLimits& limits) {
    auto candidate=pipeline::core_editor_node(node);
    const auto result=values::configure_input(candidate,core(input),core(limits));
    if (result) node=pipeline::editor_node(candidate);
    return edit(result);
}
en::Status attach_numeric_parameter_ports(ConfiguredProcessingNode& node,const ProcessingAdmissionLimits& limits) {
    auto candidate=pipeline::core_editor_node(node);
    const auto result=values::attach_parameter_ports(candidate,core(limits));
    if (result==frames::Status::ok) node=pipeline::editor_node(candidate);
    return en::Status(result);
}
bool same_processing_parameters(const ProcessingParameters& first,const ProcessingParameters& second) {
    return domain::same_processing_parameters(core(first),core(second));
}
bool same_numeric_processing_graph(const NumericProcessingGraph& first,const NumericProcessingGraph& second) {
    return graph_core::same_numeric_processing_graph(pipeline::core_execution_graph(first),pipeline::core_execution_graph(second));
}
bool processing_ports_compatible(const ProcessingPort& output,const ProcessingPort& input) {
    return domain::processing_ports_compatible(core(output),core(input));
}
bool processing_ports_dtype_convertible(const ProcessingPort& output,const ProcessingPort& input) {
    return domain::processing_ports_dtype_convertible(core(output),core(input));
}
bool dtype_conversion_is_exact(en::DType from,en::DType to) noexcept {
    return values::dtype_conversion_is_exact(frames::DType(from),frames::DType(to));
}
en::ConversionPolicy edge_conversion_policy(std::uint8_t mode) noexcept {return edit(values::edge_conversion_policy(mode));}
std::optional<NumericParameterBounds> processing_parameter_numeric_bounds(const ConfiguredProcessingNode& node,std::string_view key) {
    const auto value=domain::processing_parameter_numeric_bounds(pipeline::core_editor_node(node),key);
    return value?std::optional{NumericParameterBounds{value->minimum,value->maximum}}:std::nullopt;
}
ProcessingDiagnostic resolve_processing_node(const ConfiguredProcessingNode& node,const ProcessingAdmissionLimits& limits,
    ResolvedProcessingNode& out) {
    const auto candidate=pipeline::core_editor_node(node);
    domain::ResolvedProcessingNode view;
    const auto result=domain::resolve_processing_node(candidate,core(limits),view);
    if (result) out={node.id,node.kind,NodeRole(view.role),ProcessingOperation(view.operation),
        std::span<const ProcessingPort>(node.inputs).first(view.inputs.size()),
        std::span<const ProcessingPort>(node.outputs).first(view.outputs.size()),&node.parameters,node.enabled};
    return edit(result);
}
bool presentation_configuration_binding(const NumericProcessingGraph& graph,const ConfigurationBinding& binding) noexcept {
    const auto target=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& node){return node.id==binding.to;});
    const auto kind=target==graph.nodes.end()?std::string_view{}:std::string_view(target->kind);
    return domain::presentation_configuration_binding(kind,domain::ConfigurationRole(binding.input));
}
void remove_presentation_configuration(NumericProcessingGraph& graph) {
    std::erase_if(graph.configuration_bindings,[&](const auto& binding){return presentation_configuration_binding(graph,binding);});
}
ProcessingDiagnostic resolve_configuration_bindings(const NumericProcessingGraph& graph,const ProcessingAdmissionLimits& limits,
    NumericProcessingGraph& out) {
    const auto admission=core(limits);
    domain::NumericProcessingGraph source,resolved;
    if(!pipeline::core_admitted_execution_graph(graph,admission,source))return {ProcessingError::Limit};
    const auto result=domain::resolve_configuration_bindings(source,admission,resolved);
    if (result) {auto candidate=pipeline::editor_graph(resolved);candidate.configuration_bindings=graph.configuration_bindings;out=std::move(candidate);}
    return edit(result);
}
ProcessingDiagnostic derive_numeric_draft_contracts(const NumericProcessingGraph& graph,const ProcessingAdmissionLimits& limits,
    NumericProcessingGraph& out,NodeId changed) {
    domain::NumericProcessingGraph evaluated;
    const auto result=domain::derive_numeric_draft_contracts(pipeline::core_editor_graph(graph),core(limits),evaluated,changed);
    if (result) out=pipeline::editor_graph(evaluated);
    return edit(result);
}
ProcessingDiagnostic resolve_numeric_parameter_bindings(const NumericProcessingGraph& graph,const ProcessingAdmissionLimits& limits,
    NumericProcessingGraph& evaluated,NumericProcessingGraph& executable,NodeId changed) {
    const auto admission=core(limits);
    domain::NumericProcessingGraph source,evaluated_core,executable_core;
    if(!pipeline::core_admitted_execution_graph(graph,admission,source))return {ProcessingError::Limit};
    const auto result=domain::resolve_numeric_parameter_bindings(source,admission,
        evaluated_core,executable_core,changed);
    if (result) {
        auto candidate=pipeline::editor_graph(evaluated_core);candidate.configuration_bindings=graph.configuration_bindings;
        evaluated=std::move(candidate);
        executable=pipeline::editor_graph(executable_core);
    }
    return edit(result);
}
static const std::vector<ProcessingParameter>* parameter_values(const ProcessingParameters& value) {
    if (const auto* fields=std::get_if<EndpointProcessingParameters>(&value)) return &fields->values;
    if (const auto* fields=std::get_if<TransformProcessingParameters>(&value)) return &fields->values;
    return nullptr;
}
static ProcessingParameterView parameter_view(const ProcessingParameterValue& value) {
    return std::visit([](const auto& item)->ProcessingParameterView {
        using Value=std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<Value,std::string>) return std::string_view(item);
        else if constexpr (std::is_same_v<Value,NumericArray>) return std::span<const float>(item.values);
        else return item;
    },value);
}
en::Status resolve_processing_parameter(const ResolvedProcessingNode& node,std::string_view key,ProcessingParameterView& out) {
    const auto kind=node_kind(node.kind);
    const auto* descriptor=kind?parameter_descriptor(*kind,key):nullptr;
    const auto* fields=node.parameters?parameter_values(*node.parameters):nullptr;
    if (!descriptor || !fields || descriptor->classification!=ParameterClassification::Processing
        || key=="enabled" || descriptor->value_kind==ParameterValueKind::FrameType) return en::Status::invalid_argument;
    const auto field=std::find_if(fields->begin(),fields->end(),[key](const auto& item){return item.key==key;});
    if (field!=fields->end()) {
        out=parameter_view(field->value);
        return en::Status::ok;
    }
    const domain::ProcessingParameters empty=domain::TransformProcessingParameters{};
    const domain::ResolvedProcessingNode defaults{node.id,node.kind,domain::NodeRole(node.role),
        domain::ProcessingOperation(node.operation),{},{},&empty,node.enabled};
    return en::Status(values::resolve_parameter(defaults,key,out));
}
en::Status array_generator_values(const ConfiguredProcessingNode& node,std::span<float> values,std::size_t& count) {
    return en::Status(graph_core::processing_values::array_values(pipeline::core_editor_node(node),values,count));
}
en::Status musical_spectrogram_output_contracts(const ConfiguredProcessingNode& node,const en::NumericContract& input,
    std::array<OwnedProcessingContract,4>& out,std::array<std::size_t,4>* sections) {
    std::array<domain::OwnedProcessingContract,4> candidate;
    const auto result=values::musical_spectrogram_outputs(pipeline::core_editor_node(node),core(input),candidate,sections);
    if (result==frames::Status::ok)
        std::transform(candidate.begin(),candidate.end(),out.begin(),ContractAccess::own);
    return en::Status(result);
}
bool configuration_input_supported(const ConfiguredProcessingNode& node,ConfigurationRole role) {
    return domain::configuration_input_supported(pipeline::core_editor_node(node),domain::ConfigurationRole(role));
}
bool configuration_output_supported(const ConfiguredProcessingNode& node,ConfigurationRole role) {
    return domain::configuration_output_supported(pipeline::core_editor_node(node),domain::ConfigurationRole(role));
}
bool has_configuration_binding(const NumericProcessingGraph& graph,NodeId id,ConfigurationRole role) {
    return std::any_of(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),[&](const auto& binding){
        return binding.to==id && binding.input==role;
    });
}
}

namespace pipeline {
SessionContract FrameLeaseAccess::own_contract(domain::OwnedProcessingContract contract) {
    SessionContract result;
    if(contract)result.owner_=std::make_shared<const domain::OwnedProcessingContract>(std::move(contract));
    return result;
}
SessionContract own_session_contract(domain::OwnedProcessingContract contract) {
    return FrameLeaseAccess::own_contract(std::move(contract));
}

std::vector<eg::ParameterDescriptor> editor_parameter_descriptors(std::span<const domain::ParameterDescriptor> source) {
    std::vector<eg::ParameterDescriptor> result;
    result.reserve(source.size());
    std::transform(source.begin(),source.end(),std::back_inserter(result),eg::edit_parameter);
    return result;
}
std::optional<eg::NumericProcessingGraph> read_editor_graph(const SessionGraph& snapshot) {
    const auto* graph=CoreGraphAccess::definition(snapshot);
    return graph?std::optional{editor_graph(*graph)}:std::nullopt;
}
std::optional<eg::ProcessingAdmissionLimits> editor_admission(std::optional<SessionAdmissionLimits> value) noexcept {
    if (!value) return {};
    const auto& f=value->frame;
    return eg::ProcessingAdmissionLimits{value->max_nodes,value->max_edges,value->max_ports_per_node,value->max_parameters_per_node,
        value->max_text_bytes,value->max_owned_metadata_bytes,
        {f.max_planes,f.max_elements,f.max_payload_bytes,f.max_metadata_bytes,f.max_string_bytes,f.max_coordinate_bytes}};
}
}
