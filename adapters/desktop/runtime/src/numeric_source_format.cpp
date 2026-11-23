#include <desktop/editor_project_access.h>
#include <pipeline/graph_value_access.h>
#include <desktop/numeric_source_format.h>
#include <graph_core/processing_values.h>
#include <algorithm>
#include <cmath>
#include <utility>
namespace desktop {
namespace {
using namespace domain;
namespace frames=graph_core::frames;
bool declared_source_bound(std::string_view key,double value) noexcept {
    const auto kind=node_kind("AudioSource");
    const auto* descriptor=kind?parameter_descriptor(*kind,key):nullptr;
    return descriptor && std::isfinite(value) && value>=descriptor->minimum && value<=descriptor->maximum;
}
bool supported_source_format(std::uint32_t rate,std::uint32_t outputs) noexcept {
    return outputs && declared_source_bound("sample_rate",rate) && declared_source_bound("output_count",outputs);
}
ConfiguredProcessingNode* find_source(NumericProcessingGraph& graph,NodeId id) {
    auto found=std::find_if(graph.nodes.begin(),graph.nodes.end(),[=](const auto& value){return value.id==id;});
    return found==graph.nodes.end()?nullptr:&*found;
}
bool set_rate(ConfiguredProcessingNode& source,std::uint32_t rate) {
    auto* fields=std::get_if<EndpointProcessingParameters>(&source.parameters);
    if(!fields)return false;
    auto found=std::find_if(fields->values.begin(),fields->values.end(),[](const auto& p){return p.key=="sample_rate";});
    if(found==fields->values.end())fields->values.push_back({"sample_rate",frames::Number{std::uint64_t(rate)}});
    else found->value=frames::Number{std::uint64_t(rate)};
    return true;
}
bool rebuild_outputs(ConfiguredProcessingNode& source,std::uint32_t rate,std::uint32_t outputs,const ProcessingAdmissionLimits& limits) {
    const auto old=frames::describe(source.outputs.front().contract);
    const auto* numeric=std::get_if<frames::NumericContract>(&old);
    if(!numeric)return false;
    const std::string clock(numeric->clock.domain);
    auto value=*numeric;value.clock={clock,{1,rate},rate};
    OwnedProcessingContract contract;
    if(frames::own_contract(value,frames::frame_limits(limits),limits.max_owned_metadata_bytes,contract)!=frames::Status::ok)return false;
    source.outputs.clear();
    for(PortId port=0;port<outputs;++port)source.outputs.push_back({port,PortDirection::Output,contract});
    return set_rate(source,rate) && graph_core::processing_values::attach_parameter_ports(source,limits)==frames::Status::ok;
}
}
std::uint32_t numeric_source_output_count(const domain::ConfiguredProcessingNode& source,std::uint32_t native_outputs) noexcept {
    const auto* fields=std::get_if<domain::EndpointProcessingParameters>(&source.parameters);
    if(!fields)return 0;
    for(const auto& parameter:fields->values)if(parameter.key=="output_count") {
        const auto* literal=std::get_if<frames::Number>(&parameter.value);
        if(!literal)return 0;
        const auto value=std::visit([](auto n){return static_cast<double>(n);},*literal);
        if(!declared_source_bound("output_count",value) || std::floor(value)!=value)return 0;
        return value?std::min(native_outputs,std::uint32_t(value)):native_outputs;
    }
    return native_outputs;
}
namespace {
class SourceFormatFailure {
    QString* message;
    NumericSourceFormatDiagnostic* diagnostic;
    NodeId node;
public:
    SourceFormatFailure(QString* text,NumericSourceFormatDiagnostic* detail,NodeId id)
        :message(text),diagnostic(detail),node(id) {
        if(message)message->clear();
        if(diagnostic)*diagnostic={NumericSourceFormatError::None,node,{},{}};
    }
    bool reject(NumericSourceFormatError reason,const char* text,std::optional<PortId> port={}) const {
        if(message)*message=QString::fromUtf8(text);
        if(diagnostic)*diagnostic={reason,node,port,{}};
        return false;
    }
    bool reject_route(const ProcessingDiagnostic& failure) const {
        if(message)*message=QString("Native source format requires an explicit compatible route: node %1, port %2, error %3, parameter %4")
            .arg(failure.node).arg(failure.port).arg(unsigned(failure.error))
            .arg(QString::fromUtf8(failure.parameter.data(),qsizetype(failure.parameter.size())));
        if(diagnostic)*diagnostic={NumericSourceFormatError::IncompatibleRoute,node,{},
            NumericSourceRouteFailure{application::editor_graph::ProcessingError(failure.error),failure.node,failure.port}};
        return false;
    }
};
class SourceFormatResolution {
    NumericProcessingGraph candidate;
    NodeId id;
    std::uint32_t rate,outputs;
    const SourceFormatFailure& failure;
    const ProcessingAdmissionLimits& limits;
    ConfiguredProcessingNode* source=nullptr;
    bool connected_outputs_present() const {
        for(const auto& edge:candidate.edges) {
            if(edge.from!=id || edge.output_port<outputs || edge.output_port==sample_rate_output)continue;
            return failure.reject(NumericSourceFormatError::ConnectedOutputUnavailable,
                "Native source format has no connected output",edge.output_port);
        }
        return true;
    }
    bool prepare_source() {
        source=find_source(candidate,id);
        if(!source || source->kind!="AudioSource" || source->outputs.empty())
            return failure.reject(NumericSourceFormatError::MissingSource,"Missing physical source");
        outputs=numeric_source_output_count(*source,outputs);
        if(!outputs)return failure.reject(NumericSourceFormatError::InvalidContract,"Invalid physical source contract");
        if(outputs>=limits.max_ports_per_node)
            return failure.reject(NumericSourceFormatError::AdmissionLimit,"Native source output count exceeds execution admission limits");
        return connected_outputs_present();
    }
    bool evaluate(NumericProcessingGraph& out) {
        NumericProcessingGraph evaluated,executable;
        const auto result=resolve_numeric_parameter_bindings(candidate,limits,evaluated,executable,id);
        if(!result)return failure.reject_route(result);
        out=std::move(evaluated);
        return true;
    }
public:
    SourceFormatResolution(NumericProcessingGraph graph,NodeId node,std::uint32_t fs,std::uint32_t count,const ProcessingAdmissionLimits& admission,const SourceFormatFailure& error)
        :candidate(std::move(graph)),id(node),rate(fs),outputs(count),failure(error),limits(admission){}
    bool resolve(NumericProcessingGraph& out) {
        if(!prepare_source())return false;
        if(!rebuild_outputs(*source,rate,outputs,limits))
            return failure.reject(NumericSourceFormatError::InvalidContract,"Invalid physical source contract");
        return evaluate(out);
    }
};
}
bool resolve_numeric_source_format(domain::NumericProcessingGraph& graph,domain::NodeId id,
    std::uint32_t rate,std::uint32_t outputs,const domain::ProcessingAdmissionLimits& admission,
    QString* error,NumericSourceFormatDiagnostic* diagnostic) {
    const SourceFormatFailure failure(error,diagnostic,id);
    if(!supported_source_format(rate,outputs))
        return failure.reject(NumericSourceFormatError::UnsupportedBounds,"Native source format exceeds supported bounds");
    NumericProcessingGraph candidate;
    if(graph_core::processing_values::copy_admitted_execution_graph(graph,admission,candidate)!=frames::Status::ok)
        return failure.reject(NumericSourceFormatError::AdmissionLimit,"Native source graph exceeds execution admission limits");
    return SourceFormatResolution(std::move(candidate),id,rate,outputs,admission,failure).resolve(graph);
}
}

namespace desktop {
std::uint32_t numeric_source_output_count(const editing::ConfiguredProcessingNode& node,std::uint32_t native_outputs) {
    return numeric_source_output_count(pipeline::core_editor_node(node),native_outputs);
}
bool resolve_numeric_source_format(editing::NumericProcessingGraph& draft,editing::NodeId node,std::uint32_t fs,
    std::uint32_t outputs,const editing::ProcessingAdmissionLimits& limits,QString* error,
    NumericSourceFormatDiagnostic* diagnostic) {
    const SourceFormatFailure failure(error,diagnostic,node);
    if(!supported_source_format(fs,outputs))
        return failure.reject(NumericSourceFormatError::UnsupportedBounds,"Native source format exceeds supported bounds");
    const auto admission=pipeline::core_editor_limits(limits);
    domain::NumericProcessingGraph candidate,graph;
    if(!pipeline::core_admitted_execution_graph(draft,admission,candidate))
        return failure.reject(NumericSourceFormatError::AdmissionLimit,"Native source graph exceeds execution admission limits");
    if(!SourceFormatResolution(std::move(candidate),node,fs,outputs,admission,failure).resolve(graph))return false;
    auto resolved=pipeline::editor_graph(graph);
    // Core evaluates execution state. The draft still owns its original document links.
    resolved.configuration_bindings=std::move(draft.configuration_bindings);
    draft=std::move(resolved);
    return true;
}
}
