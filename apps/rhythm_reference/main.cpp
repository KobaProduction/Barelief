// SPDX-License-Identifier: AGPL-3.0-or-later
#include <pipeline/graph_editor_access.h>
#include "export_graphs.h"
#include "value_probe.h"
#include "fourier_profile.h"
#include "research_profile.h"
#include "offline_run.h"
#include "comparison_run.h"
#include "project_synthetic.h"
#include <core_app/numeric_adapted_reference_graphs.h>
#include <core_app/numeric_essentia_reference_graph.h>
#include <rhythm_replay/spectrum_beat_replay.h>
#include <pipeline/numeric_engine.h>
#include <control/numeric_control_server.h>
#include <control/numeric_remote_support.h>
#include <desktop/numeric_project_document.h>
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QJsonDocument>
#include <QDebug>
#include <QTimer>
#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
void admission_ledger(const NumericExampleGraph& example,const dataflow_runtime::NumericRuntimeProfile& profile) {
    auto capabilities=dataflow_runtime::PreparedGraph::numeric_capabilities(profile);
    const auto unlimited=std::numeric_limits<std::size_t>::max();
    capabilities.profile.maximum={unlimited,unlimited,unlimited,unlimited};capabilities.profile.max_peak_bytes=unlimited;
    std::vector<std::size_t> workspace(example.graph.nodes.size()*2);domain::ProcessingGraphAdmission ledger;
    const auto result=domain::admit_processing_graph(example.graph,profile.admission,capabilities,workspace,ledger);
    qInfo()<<"Research admission ledger"<<unsigned(result.error)<<"plan"<<qulonglong(ledger.resources.plan_bytes)
        <<"payload"<<qulonglong(ledger.resources.payload_bytes)<<"scratch"<<qulonglong(ledger.resources.scratch_bytes)
        <<"stack"<<qulonglong(ledger.resources.stack_bytes)<<"peak"<<qulonglong(ledger.peak_bytes)
        <<"plan_limit"<<qulonglong(profile.resources.maximum.plan_bytes)<<"peak_limit"<<qulonglong(profile.resources.max_peak_bytes);
}
pipeline::NumericEngine::ProfileDecorator profile_for(const NumericExampleGraph& example) {
    return [&example,fourier=research_fourier_backend(example.graph)](auto profile){
        auto result=research_profile(std::move(profile),fourier);admission_ledger(example,result);return result;};
}
void add_streaming_options(QCommandLineParser& parser) {
    parser.addOption({"streaming-btrack-grid","Paced streaming rhythm PCM with BTrack absent or warm, with grid selection off or on","absent|off|on"});
    parser.addOption({"streaming-btrack-tempo","Publish and receive the streaming-first selected tempo on the paced BTrack route"});
    parser.addOption({"streaming-owner-timing","Streaming rhythm owner timing [primitive leases, required lead, owner visibility lag], seconds","json"});
    parser.addOption({"streaming-beat-phase-update","Beat phase update on the paced BTrack route","auto|per-block|hold-and-recalculate","per-block"});
}
void options(QCommandLineParser& parser) {
    add_whole_input_options(parser);
    add_comparison_options(parser);
    add_streaming_options(parser);
    parser.addOption({"spectrum-beat","Replay the same 36 kHz STFT: complex, full, compact-float, compact-u8, compact-aubio-flux, full-aubio-flux, broadband48-aubio-flux, full-flux or broadband48-flux","mode"});
    parser.addOption({"drop-sample","Skip one source PCM packet at the specified offset during spectrum replay","sample","0"});
    parser.addHelpOption();parser.addOption({"export","Export fresh loadable research graph projects","directory"});
    parser.addOption({"preset","Library reference stable ID","id","aubio-reference"});
    parser.addOption({"project","Load a versioned graph project instead of a built-in recipe","path"});
    parser.addOption({"duration","Bounded run in milliseconds","ms","15000"});
    parser.addOption({"port","Loopback CONTROL/DATA port (0 disables)","port","0"});
    parser.addOption({"synthetic","Use internal changing tones without speakers"});
}
void add_probe_options(QCommandLineParser& parser) {
    parser.addOption({"observe","Require an available nonempty output and report its value","node:port"});
    parser.addOption({"project-pcm-packets","For a synthetic project, feed this many complete source packets within --duration","count"});
    parser.addOption({"project-frame-proof","Require this FrameBuffer node and exact number of output frames from the finite PCM prefix","node:count"});
}
pipeline::AudioSourceFactory capture_factory(bool synthetic) {
    if(!synthetic)return {};
    auto source=pipeline::default_audio_source_factory();
    return [source=std::move(source)](auto){return source(pipeline::AudioSourceKind::TestSignal);};
}
void apply(pipeline::NumericEngine& engine,const NumericExampleGraph& example,QCoreApplication& app,pipeline::DeliveryStamp& applied) {
    engine.set_reply_handler([&app,&applied](const pipeline::EngineReply& reply){
        if(reply.accepted)applied={reply.snapshot.graph_revision,reply.snapshot.epoch};
        else{qCritical()<<reply.error;app.exit(3);}
    });
    pipeline::EngineCommand command;command.kind=pipeline::EngineCommand::ApplyGraph;
    command.processing=pipeline::make_graph_submission(example.graph);
    engine.submit(std::move(command));
}
void finish(QCoreApplication& app,pipeline::NumericEngine& engine,const ValueProbe& probe,bool applied) {
    qInfo().noquote()<<QJsonDocument(engine.snapshot().diagnostics).toJson(QJsonDocument::Compact);
    qInfo().noquote()<<"Observed output"<<QJsonDocument(probe.report()).toJson(QJsonDocument::Compact);
    app.exit(applied?(probe.satisfied()?0:4):3);
}
void control_ledger(pipeline::NumericEngine& engine,const NumericExampleGraph& example) {
    namespace control=graph_core::control_exchange;
    using pipeline::remote_numeric::control_limits;
    const auto capabilities=engine.capabilities();
    pipeline::remote_numeric::CapabilitySnapshot advertised;
    const auto status=advertised.assign(example.graph,capabilities);
    if(status!=graph_core::frames::Status::ok) {
        qInfo()<<"Research CONTROL capabilities"<<unsigned(status);
        return;
    }
    const auto first=control::reply_envelope_fits(example.graph,control_limits(),advertised.value);
    const auto frame_limits=graph_core::frames::frame_limits(capabilities.numeric->runtime.admission);
    const auto research=control_limits(frame_limits,research_local_control_envelope_bytes);
    const auto second=control::reply_envelope_fits(example.graph,research,advertised.value);
    qInfo()<<"Research CONTROL reply envelope"<<unsigned(first.status)<<"profile reply envelope"<<unsigned(second.status)
        <<"local_reply_bound_bytes"<<qulonglong(research_local_control_envelope_bytes);
}
struct RunSettings {int duration=0,port=0;unsigned workers=pipeline::DefaultComputeWorkers;};
std::optional<RunSettings> run_settings(const QCommandLineParser& parser) {
    bool duration_ok=false,port_ok=false;const auto duration=parser.value("duration").toInt(&duration_ok),port=parser.value("port").toInt(&port_ok);
    if(!duration_ok || duration<1 || !port_ok || port<0 || port>65535)return {};
    bool workers_ok=false;const auto workers=parser.value("dsp-workers").toUInt(&workers_ok);
    if(!workers_ok || !pipeline::valid_compute_workers(workers))return {};
    return RunSettings{duration,port,workers};
}
ProjectSyntheticInput::Scope project_scope(const QCommandLineParser& parser,unsigned packets) {
    const auto proof=parser.value("project-frame-proof").split(':');
    if(proof.size()!=2)throw std::invalid_argument("Project frame proof expects node:count");
    bool node_ok=false,count_ok=false;
    const auto node=proof[0].toInt(&node_ok);const auto count=proof[1].toUInt(&count_ok);
    if(!node_ok || node<0 || !count_ok || !count)throw std::invalid_argument("Project frame proof requires a node and positive frame count");
    return {packets,node,count};
}
std::unique_ptr<ProjectSyntheticInput> finite_project(const QCommandLineParser& parser,const domain::NumericProcessingGraph& graph) {
    if(!parser.isSet("project-pcm-packets"))return {};
    bool valid=false;const auto packets=parser.value("project-pcm-packets").toUInt(&valid);
    if(!valid || !packets)throw std::invalid_argument("Finite project input requires a positive source packet count");
    return std::make_unique<ProjectSyntheticInput>(graph,project_scope(parser,packets));
}
int run_live(QCoreApplication& app,pipeline::NumericEngine& engine,const NumericExampleGraph& example,
             const ValueProbe& probe,const RunSettings& settings,ProjectSyntheticInput* finite) {
    pipeline::DeliveryStamp applied;apply(engine,example,app,applied);
    pipeline::NumericControlServer server(engine);
    if(settings.port && !server.listen(QHostAddress::LocalHost,quint16(settings.port),true)){qCritical()<<server.error_string();return 3;}
    qInfo()<<"Research graph"<<example.id<<"port"<<server.port()<<"duration_ms"<<settings.duration;
    if(finite)return finite->run(app,engine,probe,applied,settings.duration);
    QTimer::singleShot(settings.duration,&app,[&]{finish(app,engine,probe,applied.graph_revision!=0);});
    return app.exec();
}
int run(QCoreApplication& app,const QCommandLineParser& parser,const NumericExampleGraph& example) {
    const auto settings=run_settings(parser);if(!settings)return 2;
    const auto finite=finite_project(parser,example.graph);
    auto factory=finite?finite->factory():capture_factory(parser.isSet("synthetic"));
    pipeline::NumericEngine engine(std::move(factory),nullptr,profile_for(example),research_local_control_envelope_bytes,settings->workers);
    control_ledger(engine,example);
    ValueProbe probe(engine,example.graph,parser.value("observe"),bool(finite));
    return run_live(app,engine,example,probe,*settings,finite.get());
}
std::optional<EssentiaSpectrum> spectrum_mode(const QString& mode) {
    static constexpr std::array<std::pair<const char*,EssentiaSpectrum>,9> modes{{
        {"complex",EssentiaSpectrum::FullComplex},{"full",EssentiaSpectrum::Full},
        {"compact-float",EssentiaSpectrum::CompactFloat},{"compact-u8",EssentiaSpectrum::CompactUInt8},
        {"compact-aubio-flux",EssentiaSpectrum::CompactAubioFlux},{"full-aubio-flux",EssentiaSpectrum::FullAubioFlux},
        {"broadband48-aubio-flux",EssentiaSpectrum::BroadbandAubioFlux},{"full-flux",EssentiaSpectrum::FullMagnitudeFlux},
        {"broadband48-flux",EssentiaSpectrum::BroadbandFlux}}};
    for(const auto& [name,input]:modes)if(mode==QLatin1String(name))return input;
    return {};
}
rhythm_replay::SpectrumBeatReplay make_spectrum_replay(EssentiaSpectrum input) {
    const auto display=input==EssentiaSpectrum::CompactFloat || input==EssentiaSpectrum::CompactUInt8 ||
        input==EssentiaSpectrum::CompactAubioFlux;
    const auto history=display?49152u:0u;
    return {numeric_essentia_spectrum_example(input).graph,attach_research_operations,40,45,46,50,61,2,480,history};
}
int run_spectrum_beat(const QCommandLineParser& parser) {
    const auto input=spectrum_mode(parser.value("spectrum-beat"));
    if(!input || !parser.isSet("input") || !parser.isSet("output"))return 2;
    bool valid_drop=false;const auto drop=parser.value("drop-sample").toULongLong(&valid_drop);
    if(!valid_drop)return 2;
    bool workers_ok=false;const auto workers=parser.value("dsp-workers").toUInt(&workers_ok);
    if(!workers_ok || !pipeline::valid_compute_workers(workers))return 2;
    const auto replay=make_spectrum_replay(*input);
    const auto result=rhythm_replay::run_spectrum_beat({parser.value("input"),parser.value("output"),512,60,false,rhythm_replay::BeatGraph::Compact,drop,workers},replay);
    if(!result.success)qCritical().noquote()<<result.error;
    return result.success?0:2;
}
domain::NodeId streaming_analysis_frame(const examples::Builder& graph) {
    const auto frontend=rhythm_frontend::endpoints();
    const auto marker=std::ranges::find_if(graph.graph.edges,[&](const auto& edge){
        return edge.to==frontend.unwindowed_pcm.node && edge.input_port==0 && edge.output_port==0;
    });
    if(marker==graph.graph.edges.end())throw std::invalid_argument("Missing shared BTrack analysis window");
    return marker->from;
}
void attach_streaming_btrack(examples::Builder& graph,dataflow_runtime::NumericRuntimeProfile& profile,
    rhythm_replay::StreamingBTrackGridMode mode,bool tempo) {
    using Mode=rhythm_replay::StreamingBTrackGridMode;
    profile=attach_research_operations(std::move(profile));
    profile.analysis_frame_node=streaming_analysis_frame(graph);
    if(mode==Mode::Absent)return;
    btrack_adapted::Config settings;
    settings.tempo_update_receipt=tempo;
    const auto btrack=btrack_adapted::append(graph,rhythm_frontend::endpoints(),{},settings,14048);
    profile.streaming_alternate_grid=dataflow_runtime::StreamingAlternateGridBinding{btrack.decision.node,mode==Mode::On};
    if(tempo)profile.streaming_selected_tempo=dataflow_runtime::StreamingSelectedTempoBinding{btrack.decision.node,btrack.comb.node};
}
bool compatible_btrack_options(const QCommandLineParser& parser) {
    for(const auto option:{"project","spectrum-beat","whole-input","full-comparison","comparison-catalog",
        "comparison-capacity","comparison-config","export","drop-sample","synthetic"})
        if(parser.isSet(option))return false;
    return parser.isSet("input") && parser.isSet("output") && parser.values("streaming-owner-timing").size()==1 &&
        (!parser.isSet("packet-samples") || parser.value("packet-samples")=="256") &&
        (!parser.isSet("dsp-workers") || parser.value("dsp-workers")=="1");
}
rhythm_replay::Options streaming_btrack_options(const QCommandLineParser& parser) {
    rhythm_replay::Options options;
    options.input=parser.value("input");options.output_directory=parser.value("output");
    options.beat_graph=rhythm_replay::BeatGraph::StreamingRhythm;
    options.streaming_timing=rhythm_replay::StreamingTimingMode::CorrectedPaced;
    options.streaming_owner_timing=parser.value("streaming-owner-timing");
    options.streaming_postdurational_accents=true;
    options.streaming_beat_phase_update=parser.value("streaming-beat-phase-update");
    options.runtime_stats=true;
    options.compute_workers=1;
    return options;
}
std::optional<rhythm_replay::StreamingBTrackGridMode> streaming_btrack_mode(const QString& selection) {
    using Mode=rhythm_replay::StreamingBTrackGridMode;
    if(selection=="absent")return Mode::Absent;
    if(selection=="off")return Mode::Off;
    if(selection=="on")return Mode::On;
    return {};
}
int run_streaming_btrack(const QCommandLineParser& parser) {
    const auto mode=streaming_btrack_mode(parser.value("streaming-btrack-grid"));
    const bool tempo=parser.isSet("streaming-btrack-tempo");
    const auto energy=parser.value("streaming-beat-phase-update");
    if(!mode || (*mode==rhythm_replay::StreamingBTrackGridMode::Absent && tempo) || !compatible_btrack_options(parser) ||
       parser.values("streaming-beat-phase-update").size()>1 || (energy!="auto" && energy!="per-block" && energy!="hold-and-recalculate"))return 2;
    const auto result=rhythm_replay::run_streaming_btrack(streaming_btrack_options(parser),{attach_streaming_btrack,*mode,tempo});
    if(!result.success)qCritical().noquote()<<result.error;
    return result.success?0:2;
}
int run_project(QCoreApplication& app,const QCommandLineParser& parser) {
    desktop::NumericProjectDocument document;domain::NumericProcessingGraph graph;
    const auto loaded=desktop::load_numeric_project(parser.value("project"),document,graph);
    if(!loaded){qCritical()<<loaded.path<<loaded.error;return 2;}
    const auto id=graph.graph_id;
    const NumericExampleGraph example{id.c_str(),id.c_str(),std::move(graph)};
    return run(app,parser,example);
}
}
namespace {
void validate_aubio_btrack_pair(const QCommandLineParser& parser) {
    if(!parser.isSet("comparison-aubio-btrack-pair")){
        if(parser.isSet("comparison-aubio-acf-every-window"))
            throw std::invalid_argument("--comparison-aubio-acf-every-window requires --comparison-aubio-btrack-pair");
        return;
    }
    if(!parser.isSet("full-comparison"))
        throw std::invalid_argument("--comparison-aubio-btrack-pair requires --full-comparison");
    for(const auto option:{"comparison-config","project","whole-input","spectrum-beat","export"})
        if(parser.isSet(option))throw std::invalid_argument(std::string("Aubio/BTrack pair is incompatible with --")+option);
}
void validate_measurement_options(const QCommandLineParser& parser) {
    validate_aubio_btrack_pair(parser);
    if(parser.isSet("comparison-causal-metrics") && !parser.isSet("full-comparison"))
        throw std::invalid_argument("--comparison-causal-metrics requires --full-comparison");
    if(parser.isSet("comparison-aubio-context-timing") && !parser.isSet("comparison-causal-metrics"))
        throw std::invalid_argument("--comparison-aubio-context-timing requires --comparison-causal-metrics");
    if(parser.isSet("comparison-dispatch-timing") && !parser.isSet("comparison-capacity"))
        throw std::invalid_argument("--comparison-dispatch-timing requires --comparison-capacity");
    if(parser.isSet("comparison-capture-selected") && !parser.isSet("full-comparison"))
        throw std::invalid_argument("--comparison-capture-selected requires --full-comparison");
}
void validate_project_options(const QCommandLineParser& parser) {
    if(parser.isSet("project-pcm-packets")!=parser.isSet("project-frame-proof"))
        throw std::invalid_argument("Finite PCM requires both --project-pcm-packets and --project-frame-proof");
    if(!parser.isSet("project-pcm-packets"))return;
    if(!parser.isSet("project") || !parser.isSet("synthetic") || parser.value("observe").isEmpty() || parser.isSet("whole-input") ||
        parser.isSet("full-comparison") || parser.isSet("comparison-catalog") || parser.isSet("comparison-capacity") ||
        parser.isSet("spectrum-beat") || parser.isSet("export") || parser.value("port")!="0")
        throw std::invalid_argument("Finite PCM requires --project --synthetic --observe and no CONTROL listener");
}
int run_builtin(QCoreApplication& app,const QCommandLineParser& parser) {
    const auto presets=numeric_library_reference_presets();
    if(parser.isSet("export"))return export_reference_graphs(parser.value("export"),presets)?0:2;
    const auto selected=parser.value("preset").toStdString();
    const auto matches=[&](const auto& example){return selected==example.id;};
    const auto preset=std::find_if(presets.begin(),presets.end(),matches);
    if(preset!=presets.end())return run(app,parser,*preset);
    const auto variants=numeric_library_reference_examples();
    const auto variant=std::find_if(variants.begin(),variants.end(),matches);
    return variant==variants.end()?2:run(app,parser,*variant);
}
int run_requested_mode(QCoreApplication& app,const QCommandLineParser& parser) {
    if(parser.isSet("full-comparison") || parser.isSet("comparison-catalog") || parser.isSet("comparison-capacity"))return run_comparison(comparison_arguments(parser));
    if(parser.isSet("comparison-config"))return 2;
    if(parser.isSet("spectrum-beat"))return run_spectrum_beat(parser);
    if(parser.isSet("whole-input"))return run_whole_input(whole_input_arguments(parser));
    if(parser.isSet("input") || parser.isSet("output") || parser.isSet("packet-samples"))return 2;
    if(parser.isSet("project"))return run_project(app,parser);
    return run_builtin(app,parser);
}
}

int main(int argc,char** argv) {
    qputenv("QT_FORCE_STDERR_LOGGING","1");
    QCoreApplication app(argc,argv);app.setApplicationName("rhythm_reference_runner");
    QCommandLineParser parser;options(parser);add_probe_options(parser);parser.process(app);
    try {
        validate_project_options(parser);
        validate_measurement_options(parser);
        if(parser.isSet("streaming-btrack-grid"))return run_streaming_btrack(parser);
        if(parser.isSet("streaming-owner-timing") || parser.isSet("streaming-btrack-tempo") || parser.isSet("streaming-beat-phase-update"))return 2;
        return run_requested_mode(app,parser);
    }catch(const std::exception& error){qCritical()<<error.what();return 2;}
}
