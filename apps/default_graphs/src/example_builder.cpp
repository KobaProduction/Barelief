#include "example_builder.h"
#include <desktop/numeric_frame_budget.h>
#include <desktop/numeric_graph_budget.h>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace examples {
using graph_core::preset_graph::literal;
namespace {
void require(domain::ProcessingDiagnostic result,std::string_view operation={}) {
    if(!result)throw std::runtime_error("Example contract: node="+std::to_string(result.node)+
        " port="+std::to_string(result.port)+" edge="+(result.edge?std::to_string(*result.edge):"none")+" error="+std::to_string(unsigned(result.error))+" operation="+std::string(operation));
}
std::vector<domain::ProcessingParameter>* parameter_fields(domain::ProcessingParameters& parameters) {
    if(auto* fields=std::get_if<domain::EndpointProcessingParameters>(&parameters))return &fields->values;
    if(auto* fields=std::get_if<domain::TransformProcessingParameters>(&parameters))return &fields->values;
    return nullptr;
}
void apply_parameters(domain::ConfiguredProcessingNode& node,domain::ProcessingParameters parameters) {
    auto* destination=parameter_fields(node.parameters);
    auto* source=parameter_fields(parameters);
    if(!destination || !source){node.parameters=std::move(parameters);return;}
    for(auto& field:*source) {
        auto existing=std::find_if(destination->begin(),destination->end(),[&](const auto& p){return p.key==field.key;});
        if(existing==destination->end())destination->push_back(std::move(field));
        else existing->value=std::move(field.value);
    }
}
}
Builder::Builder(domain::NodeFactorySettings settings,std::optional<domain::ProcessingAdmissionLimits> resources)
    : limits(resources.value_or(domain::ProcessingAdmissionLimits{desktop::NumericGraphBudget::nodes,desktop::NumericGraphBudget::edges,64,128,1048576,16777216,{16,desktop::NumericFrameBudget::elements,desktop::NumericFrameBudget::payload_bytes,desktop::NumericFrameBudget::metadata_bytes,4096,desktop::NumericFrameBudget::coordinate_bytes}})),settings_(settings) {
    graph.graph_id="main";
    graph.execution_interval={1,120};
}
domain::ConfiguredProcessingNode& Builder::node(NodeId id) {
    auto found=std::find_if(graph.nodes.begin(),graph.nodes.end(),[=](const auto& n){return n.id==id;});
    if(found==graph.nodes.end())throw std::runtime_error("Missing example node "+std::to_string(id));
    return *found;
}
const domain::OwnedProcessingContract& Builder::output(NodeId id,PortId port) {
    const auto& ports=node(id).outputs;
    auto found=std::find_if(ports.begin(),ports.end(),[=](const auto& p){return p.id==port;});
    if(found==ports.end())throw std::runtime_error("Missing example output");
    return found->contract;
}
void Builder::add(NodeId id,std::string_view kind,std::optional<domain::ProcessingParameters> parameters) {
    domain::ConfiguredProcessingNode value;
    require(domain::make_processing_node(kind,id,limits,value,settings_),"create "+std::string(kind));
    if(parameters)apply_parameters(value,std::move(*parameters));
    graph.nodes.push_back(std::move(value));
}
void Builder::chain(NodeId id,std::string_view kind,NodeId from,
    std::optional<domain::ProcessingParameters> parameters,PortId port) {
    add(id,kind,std::move(parameters));
    const auto input=output(from,port);
    require(graph_core::preset_graph::configure_input(node(id),input,limits),"configure "+std::string(kind));
    connect(from,id,port);
}
void Builder::connect(NodeId from,NodeId to,PortId out,PortId in) {
    const auto contract=output(from,out);
    auto& inputs=node(to).inputs;
    auto found=std::find_if(inputs.begin(),inputs.end(),[=](const auto& p){return p.id==in;});
    if(found==inputs.end())inputs.push_back({in,domain::PortDirection::Input,contract});
    else found->contract=contract;
    graph.edges.push_back({from,to,out,in});
}
void Builder::derive(NodeId id) {
    auto& value=node(id);
    require(domain::derive_processing_node_contracts(value,limits),"derive "+graph.graph_id+"/"+value.kind);
}
void Builder::number(NodeId id,double value,graph_core::frames::NumericUnit unit) {
    add(id,"Number",domain::EndpointProcessingParameters{{{"value",literal(value)}}});
    auto data=graph_core::frames::describe(output(id));
    auto& scalar=std::get<graph_core::frames::NumericContract>(data);
    scalar.dtype=graph_core::frames::DType::Float64;
    scalar.representation.alignment=alignof(double);
    scalar.unit=unit;
    domain::OwnedProcessingContract contract;
    if(graph_core::preset_graph::own_contract(scalar,limits,contract)!=graph_core::frames::Status::ok)
        throw std::runtime_error("Example Float64 constant contract");
    node(id).outputs[0].contract=std::move(contract);
}
void Builder::configuration(NodeId from,NodeId to) {
    graph.configuration_bindings.push_back({from,to});
}
domain::NumericProcessingGraph Builder::finish() {
    for(auto& value:graph.nodes)require(graph_core::preset_graph::install_parameter_ports(value,limits)?
        domain::ProcessingDiagnostic{}:domain::ProcessingDiagnostic{domain::ProcessingError::InvalidPort,value.id});
    domain::NumericProcessingGraph evaluated,executable;
    require(domain::resolve_numeric_parameter_bindings(graph,limits,evaluated,executable),"resolve "+graph.graph_id);
    return evaluated;
}
domain::TransformProcessingParameters transform(std::initializer_list<domain::ProcessingParameter> fields) {
    return {std::vector<domain::ProcessingParameter>(fields)};
}
void add_window(Builder& b,NodeId source,NodeId buffer,NodeId coefficients,NodeId length,NodeId product,std::uint64_t size,PortId source_port) {
    
    b.chain(buffer,"Window",source,transform({{"size",literal(size)}}),source_port);
    b.chain(length,"ArrayLength",buffer);
    b.chain(coefficients,"WindowFunction",length,transform({{"size",literal(size)},{"function",std::string{"hann"}}}));
    b.add(product,"ArrayMultiply");
    b.connect(buffer,product);
    b.connect(coefficients,product,0,1);
    b.derive(product);
}
void add_frequency_step(Builder& b,NodeId source,NodeId length,NodeId step) {
    b.chain(step,"FrequencyStep",source,{},domain::sample_rate_output);
    b.connect(length,step,0,domain::window_size_input);
}
}
