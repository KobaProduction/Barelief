// Retained SDK helper behavior through the canonical numeric API.
// Transport/replay fences live in embedded_numeric_session_tests.
#include <embedded_support/synthetic_pipeline.h>
#include <graph_core/control_exchange.h>
#include <graph_core/data_exchange.h>
#include <domain/graph/node_factory.h>
#include <domain/music/contracts.h>
#include <domain/music/rhythm_projection.h>
#include "../support/test_assertions.h"
#include <dsp_kernels/dsp.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

using signal_contracts::Status;
namespace es=embedded_support;
namespace sc=signal_contracts;
namespace nd=graph_core::data_exchange;
namespace {int failures=0;bool tracking=false;std::size_t allocations=0;}
void* operator new(std::size_t n){if(tracking)++allocations;auto* p=std::malloc(n?n:1);if(!p)std::abort();return p;}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
namespace {
#define CHECK(x) test_assertions::record(bool(x), #x, __FILE__, __LINE__, failures)
struct Capture {
    sc::Semantic semantic=sc::Semantic::PCM;
    std::size_t channels=1,elements=256,frames=0;
    std::uint64_t sequence=0;
    bool positive=false,changed=false;float previous=0;
};
void receive(void* user,const nd::Message& message) {
    auto& c=*static_cast<Capture*>(user);++c.frames;
    CHECK(message.kind==nd::Kind::Frame && message.stamp.available);
    CHECK(message.endpoint.direction==nd::Direction::Input);
    CHECK(message.stamp.sequence>c.sequence);c.sequence=message.stamp.sequence;
    const auto* contract=std::get_if<sc::NumericContract>(&message.contract);
    CHECK(contract);if(!contract)return;
    CHECK(contract->semantic==c.semantic && contract->channel_order.size()==c.channels);
    CHECK(contract->dtype==sc::DType::Float32 && contract->representation.encoding==sc::StorageEncoding::FixedLittleEndian);
    const auto frame=message.frame_view();CHECK(sc::validate_view(frame,{2,8192,32768,2048,64,256})==Status::ok);
    const auto& numeric=std::get<sc::NumericView>(frame.payload);
    CHECK(numeric.actual[0]==c.elements);
    for(std::size_t channel=0;channel<c.channels;++channel)for(std::size_t element=0;element<c.elements;++element) {
        float value=0;CHECK(sc::load_element(numeric,{channel,element,0},value)==Status::ok);
        CHECK(std::isfinite(value));c.positive|=value>0;
        if(!channel && !element){if(c.frames>1)c.changed|=value!=c.previous;c.previous=value;}
    }
}
void describe_preparation(const es::Profile& profile,Status prepared) {
    auto device=es::device_profile(profile);domain::NumericProcessingGraph graph,evaluated,executable;
    const auto composed=es::default_processing_graph(profile,"sdk-helper",graph);
    std::printf("SDK preparation N=%u result=%u compose=%u\n",profile.fft_size,unsigned(prepared),unsigned(composed));
    if(composed!=Status::ok)return;
    const auto bound=domain::resolve_numeric_parameter_bindings(graph,device.runtime.admission,evaluated,executable,-1,&device.runtime.preparation_values);
    std::printf("SDK bindings error=%u node=%d port=%u\n",unsigned(bound.error),bound.node,unsigned(bound.port));
    if(!bound)return;
    std::array<std::size_t,2*graph_core::control_exchange::device_limits().nodes> workspace{};
    domain::ProcessingGraphAdmission accepted;
    const auto admitted=domain::admit_processing_graph(executable,device.runtime.admission,es::numeric_capabilities(device),workspace,accepted);
    std::printf("SDK admission error=%u node=%d port=%u\n",unsigned(admitted.error),admitted.node,unsigned(admitted.port));
}
void run(bool spectral,std::uint32_t fft) {
    es::Profile profile;profile.spectral=spectral;profile.fft_size=fft;
    // Helper implementation oracle; the whole ordinary320KiB composition is separate.
    profile.memory_bytes=2*1024*1024;
    es::SyntheticPipeline pipeline;
    const auto prepared=pipeline.prepare(profile,"sdk-helper");
    if(prepared!=Status::ok)describe_preparation(profile,prepared);
    CHECK(prepared==Status::ok);if(prepared!=Status::ok)return;
    CHECK(es::admit(profile,10,pipeline.memory_requirements()).status==Status::ok);
    CHECK(pipeline.output_binding().stream=="sdk-helper");
    Capture capture;capture.semantic=spectral?sc::Semantic::MelEnergy:sc::Semantic::PCM;
    capture.channels=1;capture.elements=spectral?8:256;
    allocations=0;tracking=true;
    for(unsigned tick=0;tick<64;++tick)CHECK(pipeline.tick(receive,&capture)==Status::ok);
    tracking=false;CHECK(allocations==0 && capture.frames>0 && capture.positive && capture.changed);
    if(!spectral)CHECK(capture.frames==64);
    // Failed cold replacement keeps the previous prepared helper usable.
    auto insufficient=profile;insufficient.memory_bytes=64*1024;
    CHECK(pipeline.prepare(insufficient,"rejected")==Status::exhausted);
    const auto frames=capture.frames;CHECK(pipeline.tick(receive,&capture)==Status::ok);
    if(!spectral)CHECK(capture.frames==frames+1);
    CHECK(pipeline.output_binding().stream=="sdk-helper");
}

namespace rt=dataflow_runtime;
constexpr domain::NodeId feature_source=1,rhythm_analyzer=2;
constexpr unsigned analysis_rate=60,feature_sample_rate=32768,feature_bands=64;
constexpr std::size_t draft_history_rows=512;
constexpr auto scalar_count=domain::rhythm_scalar_output_count;

rt::NumericRuntimeProfile rhythm_validation_profile() {
    es::Profile admission;
    admission.memory_bytes=8*1024*1024;
    auto runtime=es::device_profile(admission).runtime;
    CHECK(!runtime.music_enabled && !runtime.rhythm_diagnostic_outputs);
    // Enable portable analysis for this host fixture and measure graph reservations.
    runtime.music_enabled=true;
    runtime.admission.max_ports_per_node=domain::rhythm_output_count;
    runtime.admission.frame.max_elements=draft_history_rows*feature_bands;
    runtime.admission.frame.max_payload_bytes=runtime.admission.frame.max_elements*sizeof(float);
    return runtime;
}

bool configure_rhythm_graph(const domain::ProcessingAdmissionLimits& limits,domain::NumericProcessingGraph& graph,bool diagnostics) {
    domain::ConfiguredProcessingNode analyzer,source;
    const domain::NodeFactorySettings factory{feature_sample_rate,4096,256,draft_history_rows,diagnostics};
    const auto created=domain::make_processing_node("RhythmAnalyzer",rhythm_analyzer,limits,analyzer,factory);
    if(!created){std::fprintf(stderr,"SDK rhythm node factory: error=%u\n",unsigned(created.error));return false;}
    auto input=std::get<sc::NumericContract>(analyzer.inputs[0].contract.view());
    input.shape={sc::Rank::Vector,{sc::Axis::Band,sc::Axis::None},
        {sc::ExtentBounds{feature_bands,feature_bands},sc::ExtentBounds{}}};
    input.semantic=sc::Semantic::Numeric;
    domain::OwnedProcessingContract owned;
    const auto owned_status=domain::own_processing_contract(input,limits.frame,limits.max_owned_metadata_bytes,owned);
    if(owned_status!=Status::ok){std::fprintf(stderr,"SDK rhythm feature contract: status=%u\n",unsigned(owned_status));return false;}
    const auto configured=domain::configure_processing_input(analyzer,owned.view(),limits);
    if(!configured){std::fprintf(stderr,"SDK rhythm feature binding: error=%u\n",unsigned(configured.error));return false;}
    source.id=feature_source;source.kind="NetworkInput";
    source.outputs={{0,domain::PortDirection::Output,std::move(owned)}};
    graph.graph_id="sdk-rhythm-profile";graph.execution_interval={1,analysis_rate};
    graph.nodes={std::move(source),std::move(analyzer)};graph.edges={{feature_source,rhythm_analyzer,0,0}};
    return true;
}

struct RhythmPlan {
    std::shared_ptr<const rt::PreparedGraph> graph;
    std::unique_ptr<rt::RuntimeContext> context;
    Status prepare(const domain::NumericProcessingGraph& definition,const rt::NumericRuntimeProfile& profile) {
        return rt::PreparedGraph::prepare_numeric(definition,profile,graph,context);
    }
};

struct RhythmReceipt {
    std::array<std::uint64_t,scalar_count> values{};
    unsigned ports=0,available=0;
    static void receive(void* raw,const rt::NumericPortFrameView& event) {
        if(event.identity.node!=rhythm_analyzer || event.direction!=domain::PortDirection::Output)return;
        const auto port=event.identity.port;
        CHECK(port<domain::rhythm_output_count);if(port>=domain::rhythm_output_count)return;
        auto& self=*static_cast<RhythmReceipt*>(raw);
        const auto bit=1u<<port;
        CHECK(!(self.ports&bit));self.ports|=bit;
        if(port>=scalar_count || !event.frame.stamp.available)return;
        CHECK(event.status==Status::ok);
        self.available|=bit;
        const auto& value=std::get<sc::NumericView>(event.frame.payload);
        CHECK(sc::load_bits(value,{},sc::DType::Float32,self.values[port])==Status::ok);
    }
};

RhythmReceipt rhythm_frame(RhythmPlan& plan,const sc::DataFrameView& frame) {
    RhythmReceipt receipt;
    const auto status=plan.graph->process_numeric_ports(feature_source,frame,*plan.context,{},
        {RhythmReceipt::receive,nullptr,nullptr,&receipt});
    CHECK(status==Status::ok);
    return receipt;
}

void compare_rhythm_scalars(RhythmPlan& compact,RhythmPlan& diagnostics,const sc::NumericContract& input) {
    std::array<float,feature_bands> samples{};
    const sc::PlaneLayout plane{0,{sizeof(float),0}};
    const sc::NumericView view{&input,std::as_bytes(std::span(samples)),{&plane,1},{samples.size(),1}};
    bool has_tempo_candidate=false;
    for(unsigned index=0;index<620;++index){
        samples.fill(index%30==0?.8f:0.f);
        sc::FrameStamp stamp;stamp.sequence=index;stamp.epoch=1;stamp.producer_epoch=1;
        stamp.timestamp_ticks=std::int64_t(std::llround(double(index)*feature_sample_rate/analysis_rate));
        const auto reduced=rhythm_frame(compact,{stamp,view});
        const auto all=rhythm_frame(diagnostics,{stamp,view});
        CHECK(reduced.ports==(1u<<scalar_count)-1);
        CHECK(all.ports==(1u<<domain::rhythm_output_count)-1);
        CHECK(reduced.available==all.available && reduced.values==all.values);
        has_tempo_candidate|=(reduced.available&1u)!=0 && reduced.values[0]!=0;
    }
    CHECK(has_tempo_candidate);
}

unsigned diagnostic_buffer_ports(const RhythmPlan& plan) {
    unsigned ports=0;
    plan.graph->inspect_numeric_buffers(*plan.context,[](void* user,const rt::NumericBufferAllocation& allocation) {
        if(allocation.node==rhythm_analyzer && allocation.port>=scalar_count &&
           allocation.port<domain::rhythm_output_count && allocation.owned)
            *static_cast<unsigned*>(user)|=1u<<(allocation.port-scalar_count);
    },&ports);
    return ports;
}

void check_rhythm_plan_storage(const RhythmPlan& compact,const RhythmPlan& diagnostics) {
    for(domain::PortId port=0;port<domain::rhythm_output_count;++port){
        const auto reduced=compact.graph->port_contract(rhythm_analyzer,domain::PortDirection::Output,port);
        const auto all=diagnostics.graph->port_contract(rhythm_analyzer,domain::PortDirection::Output,port);
        CHECK(bool(all) && bool(reduced)==(port<scalar_count));
        if(reduced && all)CHECK(sc::same_contract(*reduced,*all));
    }
    CHECK(diagnostic_buffer_ports(compact)==0);
    CHECK(diagnostic_buffer_ports(diagnostics)==(1u<<domain::rhythm_projection::output_count)-1);
    const auto compact_bytes=compact.graph->memory_requirements().buffer_bytes;
    const auto full_bytes=diagnostics.graph->memory_requirements().buffer_bytes;
    const auto compact_slots=compact.context->scheduler_diagnostics().publication_capacity;
    const auto full_slots=diagnostics.context->scheduler_diagnostics().publication_capacity;
    CHECK(full_bytes>=compact_bytes+2*domain::rhythm_projection::maximum_payload_bytes);
    CHECK(full_slots>=compact_slots+domain::rhythm_projection::output_count);
    std::printf("SDK rhythm reservations: compact buffers=%zu, full buffers=%zu; compact publication slots=%zu, full slots=%zu\n",
                compact_bytes,full_bytes,compact_slots,full_slots);
}

void compact_sdk_rhythm_keeps_scalar_analysis() {
    auto sdk=rhythm_validation_profile();
    domain::NumericProcessingGraph full_definition;
    const bool configured=configure_rhythm_graph(sdk.admission,full_definition,true);
    CHECK(configured);if(!configured)return;
    RhythmPlan compact,diagnostics;
    CHECK(compact.prepare(full_definition,sdk)!=Status::ok);
    auto desktop=sdk;desktop.rhythm_diagnostic_outputs=true;
    const auto full_status=diagnostics.prepare(full_definition,desktop);
    if(full_status!=Status::ok)std::fprintf(stderr,"SDK rhythm full preparation: status=%u\n",unsigned(full_status));
    CHECK(full_status==Status::ok);if(full_status!=Status::ok)return;
    sdk.admission.max_ports_per_node=scalar_count;
    domain::NumericProcessingGraph compact_definition;
    const bool compact_configured=configure_rhythm_graph(sdk.admission,compact_definition,false);
    CHECK(compact_configured);if(!compact_configured)return;
    const auto compact_status=compact.prepare(compact_definition,sdk);
    if(compact_status!=Status::ok)std::fprintf(stderr,"SDK rhythm compact preparation: status=%u\n",unsigned(compact_status));
    CHECK(compact_status==Status::ok);if(compact_status!=Status::ok)return;
    check_rhythm_plan_storage(compact,diagnostics);
    const auto input=std::get<sc::NumericContract>(compact_definition.nodes.front().outputs[0].contract.view());
    compare_rhythm_scalars(compact,diagnostics,input);
}
}
int main() {
    es::SyntheticPipeline empty;CHECK(empty.tick(nullptr,nullptr)==Status::unavailable);
    run(false,512);
    for(auto fft:{512u,1024u,2048u,4096u}) {
        if(fft<=dsp_kernels::max_fft_samples)run(true,fft);
        else {es::Profile p;p.spectral=true;p.fft_size=fft;CHECK(es::admit(p,3).status==Status::invalid_argument);}
    }
    compact_sdk_rhythm_keeps_scalar_analysis();
    std::printf("embedded canonical SDK helper: %d failures\n",failures);return failures?1:0;
}
