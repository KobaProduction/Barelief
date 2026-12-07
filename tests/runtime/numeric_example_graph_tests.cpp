#include <graph_core/data_exchange.h>
#include "../support/frame_access.h"
#include "../support/basic_signal_probe.h"
#include "../support/numeric_transport_fixture.h"
#include "../support/synthetic_capture.h"
#include <core_app/numeric_default_graph.h>
#include <domain/numeric/array_math.h>
#include <domain/numeric/array_processing_ports.h>
#include <domain/numeric/correlation_ports.h>
#include <dsp_kernels/vector_normalization.h>
#include <QCoreApplication>
#include <array>
#include <atomic>
#include <cstdio>

static void verify_basic_window(std::size_t size) {
    using namespace transport_fixture;
    const auto graph=numeric_basic_signal_graph(48000,size);
    require(basic_signal_probe::graph_is_basic(graph,size),"exact three-node basic graph");
    NumericEngine engine;Replies replies(engine);replies.accepted(apply(graph));
    const auto state=engine.snapshot();
    const auto observation=std::make_shared<basic_signal_probe::Observation>(size,pipeline::DeliveryStamp{state.graph_revision,state.epoch});
    const auto tap=engine.subscribe_numeric_tap(basic_signal_probe::endpoints(),[observation](const auto& frame){observation->observe(frame);},{});
    require(tap!=0,"basic source/Window/view tap");
    const bool ready=wait([&]{return observation->ready();},5000);
    engine.unsubscribe_numeric_tap(tap);observation->report("headless");
    require(ready&&observation->good(),"basic Window samples, output count and delivery progression");
}
static void verify_reference_acf_connections(const domain::NumericProcessingGraph& graph) {
    using transport_fixture::require;
    const auto correlation=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){
        return domain::node_kind(node.kind)==domain::NodeKind::DirectCorrelation;
    });
    require(correlation!=graph.nodes.end(),"Reference uses explicit correlation");
    const auto input=[&](domain::CorrelationInput port){
        return std::find_if(graph.edges.begin(),graph.edges.end(),[&](const auto& edge){
            return edge.to==correlation->id && edge.input_port==domain::PortId(port);
        });
    };
    const auto reference=input(domain::CorrelationInput::Reference);
    const auto compared=input(domain::CorrelationInput::Compared);
    const auto lags=input(domain::CorrelationInput::LagCount);
    require(reference!=graph.edges.end() && compared!=graph.edges.end() && lags!=graph.edges.end(),
        "Reference correlation has both signals and an explicit lag count");
    require(reference->from==compared->from && reference->output_port==compared->output_port,
        "Both correlation inputs receive the same windowed signal");
    const auto kind=[&](domain::NodeId id){
        const auto* node=basic_signal_probe::node(graph,id);
        return node ? domain::node_kind(node->kind) : std::nullopt;
    };
    require(kind(reference->from)==domain::NodeKind::ArrayMultiply,"Correlation input is explicitly windowed");
    require(kind(lags->from)==domain::NodeKind::ArrayLength,"Correlation lag count follows the input length");
    require(std::any_of(graph.edges.begin(),graph.edges.end(),[&](const auto& edge){
        return edge.to==reference->from && edge.input_port==domain::PortId(domain::BinaryInput::Right)
            && kind(edge.from)==domain::NodeKind::WindowFunction;
    }),"Window coefficients reach the correlation input multiplier");
    require(std::any_of(graph.edges.begin(),graph.edges.end(),[&](const auto& edge){
        return edge.from==correlation->id && kind(edge.to)==domain::NodeKind::VectorNormalize;
    }),"Correlation output is normalized explicitly");
}

static void require_reference_output(const domain::ConfiguredProcessingNode* node,domain::NodeKind kind,
    signal_contracts::Rank rank) {
    using transport_fixture::require;
    require(node && domain::node_kind(node->kind)==kind && !node->outputs.empty() &&
        node->outputs.front().id==domain::processing_output,"Reference operation has its expected output port");
    const auto contract=node->outputs.front().contract.view();
    const auto* numeric=std::get_if<signal_contracts::NumericContract>(&contract);
    require(numeric && numeric->shape.rank==rank && numeric->dtype==signal_contracts::DType::Float32,
        "Reference operation has its expected Float32 output shape");
}

static void verify_reference_outputs(const domain::NumericProcessingGraph& graph) {
    using transport_fixture::require;
    using namespace signal_contracts;
    const auto* tempo=basic_signal_probe::node(graph,35);
    const auto* normalization=basic_signal_probe::node(graph,34);
    require_reference_output(tempo,domain::NodeKind::TempoEstimate,Rank::Scalar);
    require_reference_output(normalization,domain::NodeKind::VectorNormalize,Rank::Vector);
    const auto& parameters=std::get<domain::TransformProcessingParameters>(normalization->parameters).values;
    const std::array expected_parameters{
        std::pair{"axis",unsigned(domain::ArrayAxis::First)},
        std::pair{"method",unsigned(dsp_kernels::VectorNormalization::Maximum)}};
    for(const auto& [key,expected]:expected_parameters){
        const auto field=std::find_if(parameters.begin(),parameters.end(),[key](const auto& value){return value.key==key;});
        require(field!=parameters.end(),"Reference normalization declares its axis and method");
        require(std::visit([expected](auto value){return value==expected;},std::get<NumericLiteral>(field->value)),
            "Reference normalization uses the maximum along the first axis");
    }
}

static void verify_reference_structure(const domain::NumericProcessingGraph& graph) {
    using transport_fixture::require;
    for(const auto& node:graph.nodes)
        require(node.kind!="PcmOnsetEnvelope" && node.kind!="PcmResampler" && node.kind!="FrameBuffer" &&
            node.kind!="EnvelopeBeatPath" && node.kind!="FrequencyStep" && node.kind!="IndexExtract",
            "Reference uses the explicit streaming frontend and beat path");
    for(const auto id:{46,83,85,86,87,88,91,92,93,94,97})
        require(!basic_signal_probe::node(graph,id),"Retired reference branches and reroutes remain absent");
    require(basic_signal_probe::node(graph,49),"Reference retains the window coefficients view");
    require(std::any_of(graph.edges.begin(),graph.edges.end(),[](const auto& edge){
        return edge.from==22 && edge.to==25 && edge.input_port==domain::window_coefficients_input;
    }),"Spectral projection receives explicit window coefficients");
    verify_reference_acf_connections(graph);
    verify_reference_outputs(graph);
}

static void verify_live_reference() {
    using namespace transport_fixture;
    NumericEngine engine(test_fixture::startup_capture_factory());Replies replies(engine);
    const auto graph=numeric_reference_beat_example().graph;
    verify_reference_structure(graph);
    replies.accepted(apply(graph));
    std::atomic<unsigned> received{0};
    const auto tap=engine.subscribe_numeric_tap({{graph.graph_id,1,pipeline::PortDirection::Output,0},
        {graph.graph_id,3,pipeline::PortDirection::Output,0},{graph.graph_id,4,pipeline::PortDirection::Output,0},
        {graph.graph_id,35,pipeline::PortDirection::Output,0},{graph.graph_id,30,pipeline::PortDirection::Output,0}},[&](const auto& delivered){
        if(!delivered.frame || !delivered.context)return;
        const auto& endpoint=delivered.context->endpoint;
        const auto frame=pipeline::frame_view(delivered.frame);
        const auto* value=std::get_if<NumericView>(&frame.payload);
        if(!frame.stamp.available || !value || !value->actual[0] ||
            signal_contracts::validate_view(frame,graph_core::data_exchange::desktop_limits().frame)!=Status::ok)return;
        if(endpoint.node==1 && value->actual[0]==512)received.fetch_or(1u);
        if(endpoint.node==3 && value->contract->shape.rank==signal_contracts::Rank::Scalar)received.fetch_or(2u);
        if(endpoint.node==4 && endpoint.port==0)received.fetch_or(4u);
        if(endpoint.node==35 && value->contract->shape.rank==signal_contracts::Rank::Scalar)received.fetch_or(8u);
        if(endpoint.node==30 && value->actual[0]==128)received.fetch_or(16u);
    },{});
    require(tap!=0,"streaming rhythm subscriptions");
    const bool ready=wait([&]{return received.load()==31;},6000);engine.unsubscribe_numeric_tap(tap);
    require(ready,"direct source, scalar onset/BPM, beat grid and one difference frame");
    std::puts("Headless desktop streaming without Mel display history PASS");
}
int main(int argc,char** argv) {
    QCoreApplication application(argc,argv);
    try {
        const auto examples=numeric_example_graphs();
        transport_fixture::require(examples.size()==3 && std::string_view(examples[0].id)=="reference-beat" &&
            std::string_view(examples[1].id)=="compact-spectrogram" && std::string_view(examples[2].id)=="streaming-rhythm",
            "registered product presets retain references and include StreamingRhythm");
        transport_fixture::require(basic_signal_probe::graph_is_basic(numeric_startup_example().graph,500),"basic default is three nodes and N500");
        for(const auto size:{1,10,200,500,1024})verify_basic_window(size);
        verify_live_reference();
        std::puts("Basic default, registered presets and reference signal progress PASS");return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"basic headless: %s\n",error.what());return 1;}
}
