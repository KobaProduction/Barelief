#include "processing_admission.h"
#include <utility>
namespace domain {
using namespace signal_contracts;
namespace {
bool same_clock(const ClockContract& a,const ClockContract& b) noexcept {
    return a.sample_rate==b.sample_rate && a.domain==b.domain && a.tick_seconds==b.tick_seconds;
}
std::optional<ClockContract> referenced_clock(const ConfiguredProcessingNode& source) noexcept {
    if(const auto* clock=std::get_if<SampleClockProcessingParameters>(&source.parameters))return ClockContract{clock->domain,{1,clock->sample_rate},clock->sample_rate};
    if(source.outputs.empty() || !source.outputs.front().contract)return {};
    const auto output=source.outputs.front().contract.view();const auto* numeric=std::get_if<NumericContract>(&output);
    return numeric?std::optional<ClockContract>{numeric->clock}:std::nullopt;
}
std::optional<ClockContract> execution_clock(const NumericProcessingGraph& graph,const ConfiguredProcessingNode& source) noexcept {
    if(source.kind=="SampleClock" && std::holds_alternative<SampleClockProcessingParameters>(source.parameters))return referenced_clock(source);
    if(source.kind=="SignalGenerator" && !has_configuration_binding(graph,source.id,ConfigurationRole::SampleClock))return signal_generator_clock(source);
    return {};
}
bool clock_consumer(std::string_view kind) noexcept {
    return kind=="SignalGenerator" || kind=="Mixer" || kind=="PcmResampler";
}
ProcessingDiagnostic validate_execution_clock(const NumericProcessingGraph& graph,const ConfiguredProcessingNode& source,const ConfiguredProcessingNode& target) noexcept {
    const auto expected=execution_clock(graph,source);
    if(!expected)return {source.kind=="SignalGenerator"?ProcessingError::InvalidContract:ProcessingError::InvalidParameters,target.id};
    for(const auto& port:target.outputs) {
        const auto contract=port.contract.view();const auto* numeric=std::get_if<NumericContract>(&contract);
        if(numeric && !same_clock(numeric->clock,*expected))return {ProcessingError::IncompatiblePorts,target.id,port.id};
    }
    return {};
}
bool duplicate_association(const NumericProcessingGraph& graph,std::size_t index) noexcept {
    const auto& binding=graph.configuration_bindings[index];
    for(std::size_t previous=0;previous<index;++previous)
        if(graph.configuration_bindings[previous].to==binding.to && graph.configuration_bindings[previous].input==binding.input)return true;
    return false;
}
ProcessingDiagnostic validate_association_clock(const NumericProcessingGraph& graph,
    const ConfiguredProcessingNode& source,const ConfiguredProcessingNode& target) noexcept {
    if(clock_consumer(target.kind))return validate_execution_clock(graph,source,target);
    return {};
}
ProcessingDiagnostic validate_association(const NumericProcessingGraph& graph,std::size_t index) noexcept {
    const auto& binding=graph.configuration_bindings[index];
    const auto from=detail::admission_node(graph,binding.from),to=detail::admission_node(graph,binding.to);
    if(from==graph.nodes.size() || to==graph.nodes.size())return {ProcessingError::MissingEndpoint,binding.to};
    const auto& source=graph.nodes[from];const auto& target=graph.nodes[to];
    if(binding.output!=binding.input || !configuration_output_supported(source,binding.output) || !configuration_input_supported(target,binding.input) || binding.from==binding.to)return {ProcessingError::InvalidPort,binding.to};
    if(duplicate_association(graph,index))return {ProcessingError::MultipleInputs,binding.to};
    return validate_association_clock(graph,source,target);
}
}
bool configuration_output_supported(const ConfiguredProcessingNode& node,ConfigurationRole role) noexcept {
    if(role==ConfigurationRole::SampleClock) {
        if(node.kind=="SampleClock")return true;
        const auto clock=referenced_clock(node);return clock && clock->sample_rate && !clock->domain.empty();
    }
    constexpr std::string_view producers[]{"RFFT","SpectrumProjection","AmplitudePhase","FrequencyNormalizer","BroadbandFeatures","Mel","Spectrogram","BarkWeighting","MatrixFFT","MatrixRow"};
    return role==ConfigurationRole::FrequencyGrid && std::find(std::begin(producers),std::end(producers),node.kind)!=std::end(producers);
}
bool configuration_input_supported(const ConfiguredProcessingNode& node,ConfigurationRole role) noexcept {
    const auto kind=node_kind(node.kind);const bool view=kind && is_view(*kind);
    if(role==ConfigurationRole::SampleClock)return clock_consumer(node.kind) || view;
    // Existing view associations retain their IDs, but do not configure execution.
    return role==ConfigurationRole::FrequencyGrid && view;
}
bool has_configuration_binding(const NumericProcessingGraph& graph,NodeId node,ConfigurationRole role) noexcept {
    return std::any_of(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),[&](const auto& binding){return binding.to==node && binding.input==role;});
}
namespace detail {
ProcessingDiagnostic validate_graph_bindings(const NumericProcessingGraph& graph,const ProcessingAdmissionLimits& limits) noexcept {
    if(graph.edges.size()>limits.max_edges || executable_configuration_count(graph)>limits.max_edges-graph.edges.size())return {ProcessingError::Limit};
    for(std::size_t index=0;index<graph.configuration_bindings.size();++index) {
        if(presentation_configuration_binding(graph,graph.configuration_bindings[index]))continue;
        const auto valid=validate_association(graph,index);if(!valid)return valid;
    }
    return {};
}
}
bool presentation_configuration_binding(std::string_view target_kind,ConfigurationRole role) noexcept {
    if(role!=ConfigurationRole::SampleClock && role!=ConfigurationRole::FrequencyGrid)return false;
    const auto kind=node_kind(target_kind);
    return kind && is_view(*kind);
}
bool presentation_configuration_binding(const NumericProcessingGraph& graph,const ConfigurationBinding& binding) noexcept {
    const auto target=detail::admission_node(graph,binding.to);
    const auto kind=target==graph.nodes.size()?std::string_view{}:std::string_view(graph.nodes[target].kind);
    return presentation_configuration_binding(kind,binding.input);
}
std::size_t executable_configuration_count(const NumericProcessingGraph& graph) noexcept {
    return std::count_if(graph.configuration_bindings.begin(),graph.configuration_bindings.end(),
        [&](const auto& binding){return !presentation_configuration_binding(graph,binding);});
}
NumericProcessingGraph copy_executable_processing_graph(const NumericProcessingGraph& source) {
    NumericProcessingGraph result{source.graph_id,source.versions,source.nodes,source.edges,source.execution_interval,{}};
    result.configuration_bindings.reserve(executable_configuration_count(source));
    for(const auto& binding:source.configuration_bindings)
        if(!presentation_configuration_binding(source,binding))result.configuration_bindings.push_back(binding);
    return result;
}
ProcessingDiagnostic resolve_configuration_bindings(const NumericProcessingGraph& source,const ProcessingAdmissionLimits& limits,NumericProcessingGraph& out) {
    const auto valid=detail::validate_graph_bindings(source,limits);if(!valid)return valid;
    auto candidate=copy_executable_processing_graph(source);
    for(auto& node:candidate.nodes)node.clock_node=-1;
    for(const auto& binding:candidate.configuration_bindings)if(binding.input==ConfigurationRole::SampleClock) {
        auto& target=candidate.nodes[detail::admission_node(candidate,binding.to)];
        if(clock_consumer(target.kind))target.clock_node=binding.from;
    }
    out=std::move(candidate);return {};
}
}
