#include "../support/control_fixture_limits.h"
#include <control/numeric_processing_message_mapper.h>
#include <control/numeric_remote_support.h>
#include <dataflow_runtime/runtime.h>
#include <core_app/numeric_full_comparison.h>
#include <pipeline/numeric_engine.h>
#include "research_profile.h"
#include <QCoreApplication>
#include <stdexcept>
#include <array>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace signal_contracts;
void check(bool valid,const char* message){if(!valid){std::fprintf(stderr,"research CONTROL: %s\n",message);std::exit(1);}}
dataflow_runtime::NumericRuntimeProfile profile() {
    const FrameLimits frame{8,4194304,16777216,65536,256,32768};
    return {{64,128,16,64,1048576,16777216,frame},
        {{16777216,67108864,67108864,1048576},0,536870912},
        {4194304,8,16777216,16777216,16777216},{true,true,true}};
}
domain::NumericProcessingGraph graph(std::size_t count) {
    static constexpr std::uint32_t mono=0;
    NumericContract contract;contract.channel_order={&mono,1};contract.dtype=DType::Float32;
    contract.shape={Rank::Vector,{Axis::Declared,Axis::None},{{{count,count},{1,1}}}};
    contract.clock={"control-profile",{1,44100},44100};
    auto bounds=profile().admission.frame;bounds.max_elements=8388608;bounds.max_payload_bytes=33554432;
    domain::OwnedProcessingContract owned;
    check(domain::own_processing_contract(contract,bounds,65536,owned)==Status::ok,"construct bounded metadata fixture");
    domain::ConfiguredProcessingNode source;source.id=1;source.kind="NetworkInput";
    source.parameters=domain::EndpointProcessingParameters{{{"sample_rate",NumericLiteral{std::uint64_t{44100}}}}};
    source.outputs={{0,domain::PortDirection::Output,std::move(owned)}};
    domain::NumericProcessingGraph result;result.graph_id="research-control-profile";result.nodes.push_back(std::move(source));return result;
}
void projection_bounds() {
    const auto ordinary=pipeline::remote_numeric::control_limits();
    const auto p=profile();const auto research=pipeline::remote_numeric::control_limits(graph_core::frames::frame_limits(p.admission));
    check(ordinary.frame.max_elements==desktop::numeric_profile::frame_limits.max_elements && ordinary.frame.max_payload_bytes==desktop::numeric_profile::frame_limits.max_payload_bytes,"default desktop frame ceiling unchanged");
    check(research.wire_bytes==ordinary.wire_bytes && research.arena_bytes==ordinary.arena_bytes && research.total_text_bytes==ordinary.total_text_bytes,"execution frame does not enlarge CONTROL storage envelope");
    control::numeric::GraphProjection desktop_projection,accepted;
    check(bool(desktop_projection.assign(graph(4194305),test_fixture::wire_limits(ordinary))),"desktop metadata uses representation limits");
    check(bool(accepted.assign(graph(1000000),test_fixture::wire_limits(research))),"explicit research frame admits metadata");
    check(!accepted.assign(graph(4194305),test_fixture::wire_limits(research)),"over research bound rejected");
    const auto& retained=std::get<NumericContract>(accepted.wire().nodes[0].outputs[0].contract);
    check(retained.shape.extents[0].maximum==1000000,"failed projection retains prior accepted owner");
}
void selected_capabilities() {
    const auto p=profile();graph_core::ProcessingCapabilities capabilities;
    capabilities.numeric=graph_core::NumericProcessingCapabilities{
        dataflow_runtime::PreparedGraph::numeric_capabilities(p),{p.admission,p.resources}};
    pipeline::remote_numeric::CapabilitySnapshot snapshot;
    check(snapshot.assign(graph(1000000),capabilities)==graph_core::frames::Status::ok && snapshot.rows.size()==1,"capability projection uses explicitly selected runtime frame");
    check(snapshot.assign(graph(4194305),capabilities)!=graph_core::frames::Status::ok,"capability projection retains declared upper bound");
}
void full_comparison_envelope() {
    auto composition=full_comparison::make();const auto definition=composition.graph.finish();
    const auto runtime=offline_research_profile({});graph_core::ProcessingCapabilities capabilities;
    capabilities.numeric=graph_core::NumericProcessingCapabilities{
        dataflow_runtime::PreparedGraph::numeric_capabilities(runtime),{runtime.admission,runtime.resources}};
    pipeline::remote_numeric::CapabilitySnapshot snapshot;
    const auto status=snapshot.assign(definition,capabilities);
    std::printf("FullComparison capability projection status=%d nodes=%zu\n",int(status),definition.nodes.size());
    check(status==graph_core::frames::Status::ok,"full comparison capability projection");
    auto limits=pipeline::remote_numeric::control_limits(graph_core::frames::frame_limits(runtime.admission));
    for(const auto bytes:{std::size_t{4194304},std::size_t{8388608}}) {
        limits.wire_bytes=limits.arena_bytes=limits.total_text_bytes=bytes;
        const auto measured=graph_core::control_exchange::reply_envelope_fits(definition,limits,snapshot.value);
        std::printf("FullComparison envelope bound=%zu status=%d wire=%zu scratch=%zu arena=%zu text=%zu\n",bytes,int(measured.status),measured.required_wire,measured.required_scratch,measured.required_arena,measured.required_text);
        check(bool(measured)==(bytes==research_local_control_envelope_bytes),"only explicit larger local research envelope admits full reply");
        if(measured){limits.wire_bytes=measured.required_wire-1;
            check(!graph_core::control_exchange::reply_envelope_fits(definition,limits,snapshot.value),"one byte beyond declared wire envelope is rejected");}
    }
}
std::size_t control_reservation(std::size_t bytes) {
    pipeline::NumericEngine engine({},nullptr,[](auto p){const auto backend=p.fourier_backend;return research_profile(std::move(p),backend);},bytes);
    return engine.capabilities().numeric->runtime.resources.retained_working_bytes;
}
void local_control_policy() {
    constexpr auto ordinary=pipeline::remote_numeric::DesktopControlEnvelopeBytes;
    const auto baseline=control_reservation(ordinary),research=control_reservation(research_local_control_envelope_bytes);
    check(research-baseline==4*(research_local_control_envelope_bytes-ordinary),"local envelope growth is charged as four extra conservative buffers");
    for(const auto invalid:{std::size_t{0},std::size_t{16*1024*1024+1}}){bool rejected=false;
        try{(void)control_reservation(invalid);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"local control policy rejects outside4..16MiB before resource ownership");}
    check(pipeline::remote_numeric::control_limits().wire_bytes==ordinary,"ordinary remote envelope remains4MiB");
}
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);projection_bounds();selected_capabilities();full_comparison_envelope();local_control_policy();std::puts("research CONTROL profile PASS");}
