#include <graph_core/graph_lifecycle.h>
#include <algorithm>
#include <iterator>
#include <utility>
#include <new>
#include <stdexcept>
namespace graph_core {
namespace {
bool same_ports(std::span<const domain::ProcessingPort> left,std::span<const domain::ProcessingPort> right) noexcept {
    if(left.size()!=right.size())return false;
    for(std::size_t i=0;i<left.size();++i)
        if(left[i].id!=right[i].id || left[i].direction!=right[i].direction || !signal_contracts::same_contract(left[i].contract.view(),right[i].contract.view()))return false;
    return true;
}
bool same_node(const domain::ConfiguredProcessingNode& left,const domain::ConfiguredProcessingNode& right) noexcept {
    // clock_node is a derived cache; only explicit associations define identity.
    return left.id==right.id && left.kind==right.kind && left.enabled==right.enabled && domain::same_processing_parameters(left.parameters,right.parameters) && same_ports(left.inputs,right.inputs) && same_ports(left.outputs,right.outputs);
}
bool same_processing_versions(const domain::ProcessingVersions& left,const domain::ProcessingVersions& right) noexcept {
    return left.graph==right.graph && left.processing==right.processing;
}
bool same_execution_configuration(const domain::NumericProcessingGraph& a,const domain::NumericProcessingGraph& b) noexcept {
    const auto executable=[](const auto& graph,auto from) {
        return std::find_if(from,graph.configuration_bindings.end(),[&](const auto& binding) {
            return !domain::presentation_configuration_binding(graph,binding);
        });
    };
    auto first=executable(a,a.configuration_bindings.begin());
    auto second=executable(b,b.configuration_bindings.begin());
    while(first!=a.configuration_bindings.end() && second!=b.configuration_bindings.end()) {
        if(*first!=*second)return false;
        first=executable(a,std::next(first));second=executable(b,std::next(second));
    }
    return first==a.configuration_bindings.end() && second==b.configuration_bindings.end();
}
}
bool same_numeric_processing_graph(const domain::NumericProcessingGraph& a,const domain::NumericProcessingGraph& b) noexcept {
    if(a.graph_id!=b.graph_id || a.execution_interval!=b.execution_interval || !same_processing_versions(a.versions,b.versions) ||
       a.edges!=b.edges || !same_execution_configuration(a,b) || a.nodes.size()!=b.nodes.size())return false;
    // clock_node is derived during preparation from explicit configuration
    // associations. It is absent on the wire and cannot define graph identity.
    for(std::size_t i=0;i<a.nodes.size();++i)if(!same_node(a.nodes[i],b.nodes[i]))return false;
    return true;
}

bool MemoryRequirements::fits(std::size_t budget) const noexcept {
    if(state_bytes>budget)return false;
    budget-=state_bytes;if(buffer_bytes>budget)return false;
    return scratch_bytes<=budget-buffer_bytes;
}
Status PlatformGraphRuntime::prepare_numeric(const domain::NumericProcessingGraph& requested,
    const NumericRuntimeLimits& limits,PreparedExecution& out) {
    ProcessingPreparationDefinition definition;
    const auto result=resolve_processing_graph(requested,limits,definition);
    return result?prepare_resolved(definition,limits,out):result.status;
}
std::optional<LifecycleResult> PlatformGraphRuntime::prepare_requested(const domain::NumericProcessingGraph& requested,
    const NumericRuntimeLimits& limits,const NumericRuntimeLimits& baseline,domain::NumericDeviceCapabilities capabilities,
    PreparedExecution& out) {
    return stage_requested_graph(requested,limits,baseline,capabilities,out);
}
Status PlatformGraphRuntime::prepare_resolved(const ProcessingPreparationDefinition& definition,
    const NumericRuntimeLimits& limits,PreparedExecution& out) {
    return Status(stage_platform_graph(definition,limits,out));
}
Status PlatformGraphRuntime::apply(PreparedExecution&& prepared) {
    return Status(apply_platform_graph(std::move(prepared)));
}
Status PlatformGraphRuntime::shutdown() {return Status(shutdown_platform_graph());}

GraphLifecycle::GraphLifecycle(NumericGraphPreparationPort& preparation,GraphRuntimePort& runtime,
    domain::NumericDeviceCapabilities capabilities,NumericRuntimeLimits limits)
    :preparation_(preparation),runtime_(runtime),capabilities_(capabilities),limits_(limits) {}
LifecycleResult GraphLifecycle::prepare_transactional(const domain::NumericProcessingGraph& graph) {
    return prepare_numeric_transactional(graph,limits_);
}
LifecycleResult resolve_processing_graph(const domain::NumericProcessingGraph& requested,const NumericRuntimeLimits& limits,
    ProcessingPreparationDefinition& out) {
    ProcessingPreparationDefinition candidate;
    const auto values=domain::resolve_numeric_parameter_bindings(requested,limits.admission,
        candidate.configured_,candidate.bound_,-1,&limits.preparation_values);
    if(!values)return {Status::invalid_argument,values};
    const auto outputs=domain::lower_numeric_metadata_outputs(candidate.bound_,limits.admission,
        candidate.lowered_,candidate.aliases_,&limits.preparation_values);
    if(!outputs)return {Status::invalid_argument,outputs};
    out=std::move(candidate);
    return {};
}
namespace {
LifecycleResult preparation_capabilities(const domain::NumericDeviceCapabilities& configured,const NumericRuntimeLimits& limits,
    const NumericRuntimeLimits& baseline,domain::NumericDeviceCapabilities& out) {
    auto candidate=configured;candidate.profile=limits.resources;
    const auto overhead=configured.profile.retained_working_bytes>baseline.resources.retained_working_bytes?
        configured.profile.retained_working_bytes-baseline.resources.retained_working_bytes:0;
    if(overhead>SIZE_MAX-candidate.profile.retained_working_bytes)return {Status::exhausted,{domain::ProcessingError::ResourceLimit}};
    candidate.profile.retained_working_bytes+=overhead;out=candidate;return {};
}
LifecycleResult admit_preparation_graph(const domain::NumericProcessingGraph& graph,const NumericRuntimeLimits& limits,
    const domain::NumericDeviceCapabilities& capabilities) {
    if(graph.nodes.size()>limits.admission.max_nodes)return {Status::exhausted,{domain::ProcessingError::Limit}};
    if(graph.nodes.size()>std::vector<std::size_t>().max_size()/2)return {Status::overflow,{domain::ProcessingError::Limit}};
    std::vector<std::size_t> workspace(graph.nodes.size()*2);domain::ProcessingGraphAdmission admitted;
    const auto diagnostic=domain::admit_processing_graph(graph,limits.admission,capabilities,workspace,admitted);
    const auto status=diagnostic.error==domain::ProcessingError::ResourceLimit?Status::exhausted:Status::invalid_argument;
    return diagnostic?LifecycleResult{}:LifecycleResult{status,diagnostic};
}
LifecycleResult prepare_execution(NumericGraphPreparationPort& port,const ProcessingPreparationDefinition& graph,
    const NumericRuntimeLimits& limits,PreparedExecution& candidate) {
    const auto status=port.prepare_resolved(graph,limits,candidate);
    if(status!=Status::ok)return {status,{}};
    const auto* numeric=candidate?candidate.plan->numeric_definition():nullptr;
    if(!numeric || !same_numeric_processing_graph(*numeric,graph.configured()))return {Status::invalid_argument,{domain::ProcessingError::InvalidContract}};
    if(!candidate.plan->memory_requirements().fits(limits.resources.max_peak_bytes))return {Status::exhausted,{domain::ProcessingError::ResourceLimit}};
    return {};
}
LifecycleResult validate_requested_execution(const domain::NumericProcessingGraph& requested,
    const NumericRuntimeLimits& limits,const PreparedExecution& candidate) noexcept {
    const auto* definition=candidate?candidate.plan->numeric_definition():nullptr;
    if(!definition || definition->graph_id!=requested.graph_id || !same_processing_versions(definition->versions,requested.versions))
        return {Status::invalid_argument,{domain::ProcessingError::InvalidContract}};
    return candidate.plan->memory_requirements().fits(limits.resources.max_peak_bytes)?LifecycleResult{}:
        LifecycleResult{Status::exhausted,{domain::ProcessingError::ResourceLimit}};
}
LifecycleResult stage_numeric_execution(NumericGraphPreparationPort& preparation,const domain::NumericProcessingGraph& requested,
    const NumericRuntimeLimits& limits,const NumericRuntimeLimits& baseline,const domain::NumericDeviceCapabilities& configured,PreparedExecution& candidate) {
    if(const auto handled=preparation.prepare_requested(requested,limits,baseline,configured,candidate))
        return *handled?validate_requested_execution(requested,limits,candidate):*handled;
    ProcessingPreparationDefinition graph;
    auto result=resolve_processing_graph(requested,limits,graph);if(!result)return result;
    domain::NumericDeviceCapabilities capabilities;
    result=preparation_capabilities(configured,limits,baseline,capabilities);if(!result)return result;
    result=admit_preparation_graph(graph.lowered(),limits,capabilities);if(!result)return result;
    return prepare_execution(preparation,graph,limits,candidate);
}
}
LifecycleResult validate_processing_graph(const domain::NumericProcessingGraph& graph,const NumericRuntimeLimits& limits,
    domain::NumericDeviceCapabilities capabilities) {
    ProcessingPreparationDefinition definition;
    const auto result=resolve_processing_graph(graph,limits,definition);
    return result?validate_processing_graph(definition,limits,capabilities):result;
}
LifecycleResult resolve_preparation_capabilities(const domain::NumericDeviceCapabilities& configured,
    const NumericRuntimeLimits& limits,const NumericRuntimeLimits& baseline,domain::NumericDeviceCapabilities& out) {
    return preparation_capabilities(configured,limits,baseline,out);
}
LifecycleResult validate_processing_graph(const ProcessingPreparationDefinition& definition,const NumericRuntimeLimits& limits,
    domain::NumericDeviceCapabilities capabilities) {
    return admit_preparation_graph(definition.lowered(),limits,capabilities);
}
LifecycleResult GraphLifecycle::prepare_numeric_transactional(const domain::NumericProcessingGraph& requested,const NumericRuntimeLimits& limits) {
#if defined(__cpp_exceptions)
    try {
#endif
    PreparedExecution candidate;
    const auto result=stage_numeric_execution(preparation_,requested,limits,limits_,capabilities_,candidate);if(!result)return result;
    pending_=std::move(candidate);return {};
#if defined(__cpp_exceptions)
    }catch(const std::bad_alloc&){return {Status::exhausted,{domain::ProcessingError::ResourceLimit}};}
    catch(const std::length_error&){return {Status::exhausted,{domain::ProcessingError::ResourceLimit}};}
#endif
}
LifecycleResult GraphLifecycle::apply_transactional() {
    if(!pending_)return {Status::invalid_argument,{}};
    const auto plan=pending_.plan;
    const auto status=runtime_.apply(std::move(pending_));
    if(status!=Status::ok)return {status,{}};
    pending_={};working_=plan;state_=LifecycleState::Running;
    return {};
}
LifecycleResult GraphLifecycle::connect(const domain::Edge& edge) {
    const auto* working=working_numeric_graph();if(!working)return {Status::invalid_argument,{}};
    auto graph=*working;graph.edges.push_back(edge);
    auto result=prepare_transactional(graph);return result?apply_transactional():result;
}
LifecycleResult GraphLifecycle::disconnect(domain::NodeId to,std::uint16_t port) {
    const auto* working=working_numeric_graph();if(!working)return {Status::invalid_argument,{}};
    auto graph=*working;
    if(!std::erase_if(graph.edges,[&](const auto& edge){return edge.to==to&&edge.input_port==port;}))return {};
    auto result=prepare_transactional(graph);return result?apply_transactional():result;
}
Status GraphLifecycle::shutdown_transactional() {
    const auto status=runtime_.shutdown();
    if(status==Status::ok){pending_={};working_.reset();state_=LifecycleState::Empty;}return status;
}
} // namespace graph_core
