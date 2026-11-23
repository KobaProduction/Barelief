#include <desktop/numeric_source_format.h>
#include <desktop/numeric_project_document.h>
#include <desktop/editor_project_access.h>
#include <domain/graph/node_factory.h>
#include <core_app/numeric_default_graph.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <stdexcept>

namespace {
thread_local std::size_t* maximum_allocation=nullptr;
struct AllocationProbe {
    std::size_t maximum=0;
    AllocationProbe(){maximum_allocation=&maximum;}
    ~AllocationProbe(){maximum_allocation=nullptr;}
};
}
void* operator new(std::size_t bytes) {
    if(auto* maximum=maximum_allocation)*maximum=std::max(*maximum,bytes);
    if(auto* memory=std::malloc(bytes?bytes:1))return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes){return ::operator new(bytes);}
void operator delete(void* memory) noexcept {std::free(memory);}
void operator delete[](void* memory) noexcept {std::free(memory);}
void operator delete(void* memory,std::size_t) noexcept {std::free(memory);}
void operator delete[](void* memory,std::size_t) noexcept {std::free(memory);}

namespace {
using namespace domain;
using namespace signal_contracts;
constexpr ProcessingAdmissionLimits limits{128,1024,128,128,1048576,16777216,
    {64,16777216,16777216,16777216,1024,16777216}};
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
ConfiguredProcessingNode make(std::string_view kind,NodeId id){
    ConfiguredProcessingNode result;require(bool(make_processing_node(kind,id,limits,result)),"factory fixture");return result;
}
const ConfiguredProcessingNode& find(const NumericProcessingGraph& graph,NodeId id){
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[=](const auto& value){return value.id==id;});
    require(node!=graph.nodes.end(),"fixture node");return *node;
}
void unchanged_node(const ConfiguredProcessingNode& before,const ConfiguredProcessingNode& after){
    require(before.kind==after.kind && before.clock_node==after.clock_node && before.enabled==after.enabled,"source discovery changed unrelated node identity");
    require(same_processing_parameters(before.parameters,after.parameters),"source discovery retuned unrelated parameters");
    require(before.outputs.size()==after.outputs.size(),"source discovery changed unrelated ports");
    for(std::size_t i=0;i<before.outputs.size();++i)
        require(same_contract(before.outputs[i].contract.view(),after.outputs[i].contract.view()),"source discovery changed unrelated output contract");
}
NumericProcessingGraph independent_sources(){
    auto graph=numeric_generator_graph();
    std::erase_if(graph.nodes,[](const auto& node){return node.id!=1 && node.id!=16;});
    graph.edges.clear();graph.execution_interval={1,119};graph.nodes.push_back(make("AudioSource",13));
    return graph;
}
void no_implicit_retuning(){
    auto graph=independent_sources();const auto before=graph;QString error;
    require(desktop::resolve_numeric_source_format(graph,13,44100,2,limits,&error),"native reconciliation of independent capture");
    require(graph.execution_interval==before.execution_interval,"native Fs rounded the analysis cadence");
    require(graph.configuration_bindings==before.configuration_bindings,"native Fs rewrote clock bindings");
    unchanged_node(find(before,1),find(graph,1));unchanged_node(find(before,16),find(graph,16));
    const auto outputs=data_outputs(find(graph,13));require(outputs.size()==2,"native data output count excludes auxiliary Fs");
    for(const auto& port:outputs)require(std::get<NumericContract>(port.contract.view()).clock.sample_rate==44100,"native capture Fs declared");
    const auto& all=find(graph,13).outputs;
    require(std::any_of(all.begin(),all.end(),[](const auto& port){return port.id==sample_rate_output;}),"native capture retains explicit Fs output");
}
void declared_source_rate_bounds(){
    auto graph=independent_sources();
    QString error;
    require(desktop::resolve_numeric_source_format(graph,13,1000,1,limits,&error),"native capture must use AudioSource bounds rather than SampleClock bounds");
    const auto outputs=data_outputs(find(graph,13));
    require(outputs.size()==1,"low-rate native capture remains mono");
    require(std::get<NumericContract>(outputs.front().contract.view()).clock.sample_rate==1000,"native rate is declared exactly");
    unchanged_node(find(independent_sources(),1),find(graph,1));
}
void incompatible_route_is_atomic(){
    auto graph=independent_sources();graph.nodes.push_back(make("Number",30));graph.nodes.push_back(make("RealFourier",31));
    graph.edges.push_back({30,31,0,0});
    QByteArray before,after;require(bool(desktop::encode_numeric_graph(graph,before)),"serialize incompatible draft before discovery");
    desktop::NumericSourceFormatDiagnostic diagnostic;
    require(!desktop::resolve_numeric_source_format(graph,13,44100,1,limits,nullptr,&diagnostic),"incompatible scalar-to-FFT route must refuse reconciliation");
    require(diagnostic.error==desktop::NumericSourceFormatError::IncompatibleRoute && diagnostic.node==13,
            "route refusal reports the source and typed error");
    require(diagnostic.route && diagnostic.route->node==31 && diagnostic.route->port==processing_input,
            "route refusal preserves the incompatible FFT input");
    require(desktop::encode_numeric_graph(graph,after) && before==after,"refused native format changed the draft");
}
NumericProcessingGraph connected_native_outputs() {
    auto graph=independent_sources();QString error;
    require(desktop::resolve_numeric_source_format(graph,13,48000,2,limits,&error),"two-channel native declaration");
    auto sink=make("NetworkOutput",40);
    require(bool(configure_processing_input(sink,data_outputs(find(graph,13))[1].contract.view(),limits)),"sink contract");
    graph.nodes.push_back(std::move(sink));graph.edges.push_back({13,40,1,0});
    return graph;
}
void connected_native_outputs_unchanged(const NumericProcessingGraph& graph,const QByteArray& before) {
    QByteArray after;
    require(data_outputs(find(graph,13)).size()==2,"refused native format preserves data outputs");
    require(graph.edges.size()==1 && graph.edges.front().output_port==1,"refused native format preserves the connected edge");
    require(desktop::encode_numeric_graph(graph,after) && before==after,"refused native output removal preserves the document");
    unchanged_node(find(independent_sources(),1),find(graph,1));
}
void removed_channel_refuses_atomically(){
    auto graph=connected_native_outputs();
    QString error;
    QByteArray before;
    require(bool(desktop::encode_numeric_graph(graph,before)),"serialize connected native source");
    desktop::NumericSourceFormatDiagnostic diagnostic;
    require(!desktop::resolve_numeric_source_format(graph,13,48000,1,limits,&error,&diagnostic),"connected native output removal must refuse");
    require(diagnostic.error==desktop::NumericSourceFormatError::ConnectedOutputUnavailable && diagnostic.node==13 && diagnostic.port==PortId{1},"native failure identifies the unavailable connected output");
    connected_native_outputs_unchanged(graph,before);
}
void restrictive_profile_is_atomic(const ProcessingAdmissionLimits& admission) {
    auto graph=independent_sources();
    QByteArray before,after;
    require(bool(desktop::encode_numeric_graph(graph,before)),"serialize profile refusal fixture");
    QString error;
    desktop::NumericSourceFormatDiagnostic diagnostic;
    require(!desktop::resolve_numeric_source_format(graph,13,44100,2,admission,&error,&diagnostic),"native discovery must obey caller admission");
    require(diagnostic.error==desktop::NumericSourceFormatError::AdmissionLimit && diagnostic.node==13 && !diagnostic.port,"profile refusal has typed source diagnostic");
    require(!error.isEmpty(),"profile refusal has reason");
    require(desktop::encode_numeric_graph(graph,after) && before==after,"profile refusal preserves graph atomically");
}
void owning_profile_limits() {
    auto bounded=limits;
    bounded.max_nodes=1;
    restrictive_profile_is_atomic(bounded);
    bounded=limits;bounded.max_owned_metadata_bytes=1;
    restrictive_profile_is_atomic(bounded);
    bounded=limits;bounded.max_ports_per_node=2;
    restrictive_profile_is_atomic(bounded);
}

namespace eg=application::editor_graph;
namespace en=application::editor_numeric;
constexpr eg::ProcessingAdmissionLimits editor_limits{8,0,16,32,256,65536,{8,32768,65536,16384,256,8192}};
constexpr eg::ConfigurationBinding frequency_grid{13,14,eg::ConfigurationRole::FrequencyGrid,eg::ConfigurationRole::FrequencyGrid};
constexpr eg::ConfigurationBinding sample_clock{13,14,eg::ConfigurationRole::SampleClock,eg::ConfigurationRole::SampleClock};
constexpr std::size_t legacy_count=262144,legacy_bytes=legacy_count*sizeof(eg::ConfigurationBinding);
eg::NumericProcessingGraph editor_capture_graph() {
    eg::NumericProcessingGraph draft;
    draft.graph_id="editor-native-format";
    draft.nodes.resize(2);
    require(bool(eg::make_processing_node("AudioSource",13,editor_limits,draft.nodes[0])),"editor source factory");
    require(bool(eg::make_processing_node("AudioLineView",14,editor_limits,draft.nodes[1])),"editor view factory");
    draft.configuration_bindings.assign(legacy_count,frequency_grid);
    draft.configuration_bindings.back()=sample_clock;
    return draft;
}
bool editor_source_uses(const eg::NumericProcessingGraph& draft,std::uint32_t rate) {
    const auto outputs=eg::data_outputs(draft.nodes.front());
    return outputs.size()==2 && std::all_of(outputs.begin(),outputs.end(),[=](const auto& port) {
        return std::get<en::NumericContract>(port.contract.view()).clock.sample_rate==rate;
    });
}
void editor_source_format_keeps_durable_links() {
    auto draft=editor_capture_graph();
    const auto* original=draft.configuration_bindings.data();
    AllocationProbe allocations;
    require(desktop::resolve_numeric_source_format(draft,13,44100,2,editor_limits),"editor must budget only executable bindings");
    require(allocations.maximum<legacy_bytes,"editor allocated a Core copy of durable-only bindings");
    require(draft.configuration_bindings.data()==original&&draft.configuration_bindings.size()==legacy_count&&
            draft.configuration_bindings.front()==frequency_grid&&draft.configuration_bindings.back()==sample_clock,
            "editor changed durable presentation bindings");
    require(editor_source_uses(draft,44100),"editor did not publish the resolved source format");
}
void editor_source_format_rejects_executable_binding_budget() {
    auto draft=editor_capture_graph();
    require(desktop::resolve_numeric_source_format(draft,13,44100,2,editor_limits),"initialize editor source format");
    draft.configuration_bindings.back().to=99;
    const auto* original=draft.configuration_bindings.data();
    desktop::NumericSourceFormatDiagnostic diagnostic;
    AllocationProbe allocations;
    require(!desktop::resolve_numeric_source_format(draft,13,48000,2,editor_limits,nullptr,&diagnostic)&&
            diagnostic.error==desktop::NumericSourceFormatError::AdmissionLimit,"editor must count unknown destinations as executable");
    auto one_link=editor_limits;one_link.max_edges=1;
    require(!desktop::resolve_numeric_source_format(draft,13,48000,2,one_link,nullptr,&diagnostic)&&
            diagnostic.route&&diagnostic.route->error==eg::ProcessingError::MissingEndpoint,
            "editor must preserve invalid destination diagnostics within the edge budget");
    require(allocations.maximum<legacy_bytes&&draft.configuration_bindings.data()==original&&
            draft.configuration_bindings.back().to==99&&editor_source_uses(draft,44100),
            "editor copied durable bindings or published a rejected source format");
}

}
int main(){
    try{no_implicit_retuning();declared_source_rate_bounds();incompatible_route_is_atomic();removed_channel_refuses_atomically();owning_profile_limits();
        editor_source_format_keeps_durable_links();editor_source_format_rejects_executable_binding_budget();return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"FAIL native format: %s\n",error.what());return 1;}
}
