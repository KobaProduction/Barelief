#include "support.h"
#include "beat_comparison.h"
#include "streaming_pcm_evidence.h"
#include "streaming_retry_diagnostics.h"
#include "streaming_timing_adapter.h"
#include "streaming_run_hooks.h"
#include "streaming_capacity.h"
#include <core_app/numeric_streaming_rhythm.h>
#include "streaming_energy_policy.h"
#include <desktop/numeric_dsp_profile.h>
#include <desktop/offline_execution.h>
#include <dataflow_runtime/numeric_operation.h>
#include <offline/audio_decoder.h>
#include <desktop/numeric_source_format.h>
#include <desktop/numeric_project_document.h>
#include <core_app/numeric_default_graph.h>
#include <domain/graph/node_factory.h>
#include <domain/music/contracts.h>
#include <speex_backend.h>
#include <dsp_kernels/prepared_resampler.h>
#include <dsp_kernels/sample_cadence.h>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLockFile>
#include <QSaveFile>
#include <QCoreApplication>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace rhythm_replay {
namespace {
using namespace signal_contracts;
using namespace dataflow_runtime;
using detail::require;
const char* streaming_btrack_grid_name(StreamingBTrackGridMode mode) noexcept {
    if(mode==StreamingBTrackGridMode::Absent)return "absent";
    return mode==StreamingBTrackGridMode::On?"on":"off";
}
std::uint64_t monotonic_time(void*) noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
NumericRuntimeProfile replay_profile() {
    constexpr FrameLimits frame{64,131072,524288,65536,4096,1048576};
    constexpr domain::ProcessingAdmissionLimits admission{512,2048,128,128,1048576,16777216,frame};
    NumericRuntimeProfile profile{admission,{{16777216,67108864,67108864,1048576},0,268435456},
        {131072,64,524288,524288,16777216},{true,true,true}};
    profile.music_enabled=true;profile.experimental_resampling_enabled=true;
    profile.resampler_backend=&desktop_resampling::speex_backend_factory();
    profile.monotonic_nanoseconds=monotonic_time;return profile;
}
void require_status(Status status,const char* operation) {
    if(status!=Status::ok)throw std::runtime_error(std::string(operation)+": status "+std::to_string(unsigned(status)));
}
void require_status(graph_core::frames::Status status,const char* operation) {require_status(Status(status),operation);}
void save_bytes(const QString& path,const QByteArray& content) {
    QSaveFile file(path);require(file.open(QIODevice::WriteOnly),"Cannot open replay artifact");
    require(file.write(content)==content.size() && file.commit(),"Cannot commit replay artifact");
}
QByteArray hash_file(const QString& path) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),"Cannot hash replay input");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    require(hash.addData(&file),"Cannot read replay input hash");return hash.result().toHex();
}
QString exact_u64(std::uint64_t value) {return QString::number(qulonglong(value));}
QJsonObject streaming_node_counters(const NodeStats& value) {
    return {{"calls",exact_u64(value.calls)},{"produced",exact_u64(value.produced)},
        {"errors",exact_u64(value.errors)},{"self_elapsed_ns",exact_u64(value.self_nanoseconds)},
        {"max_self_elapsed_ns",exact_u64(value.max_self_nanoseconds)}};
}
QJsonObject streaming_scheduler_counters(const SchedulerDiagnostics& value) {
    return {{"accepted",exact_u64(value.accepted)},{"not_accepted",exact_u64(value.not_accepted)},
        {"rejected",exact_u64(value.rejected)},{"terminal",exact_u64(value.terminal)},
        {"failed",exact_u64(value.failed)},{"cancelled",exact_u64(value.cancelled)},{"stale",exact_u64(value.stale)},
        {"dropped_packets",exact_u64(value.dropped_packets)},{"dropped_samples",exact_u64(value.dropped_samples)},
        {"dispatcher_passes",exact_u64(value.dispatcher_passes)},{"dispatcher_candidates",exact_u64(value.dispatcher_candidates)},
        {"active_tasks",exact_u64(value.active_tasks)},{"active_ingress",exact_u64(value.active_ingress)},
        {"ready",exact_u64(value.ready)},{"finished",exact_u64(value.finished)},
        {"streaming_issued",exact_u64(value.streaming_issued)},{"streaming_unavailable",exact_u64(value.streaming_unavailable)},
        {"streaming_no_delivery",exact_u64(value.streaming_no_delivery)},{"streaming_refused",exact_u64(value.streaming_refused)},
        {"streaming_unobserved",exact_u64(value.streaming_unobserved)},{"streaming_controls",exact_u64(value.streaming_controls)}};
}
QJsonObject streaming_prepared_graph_memory(const PreparedGraph& plan) {
    const auto memory=plan.memory_requirements();
    return {{"state_bytes",exact_u64(memory.state_bytes)},{"buffer_bytes",exact_u64(memory.buffer_bytes)},
        {"scratch_bytes",exact_u64(memory.scratch_bytes)}};
}
struct StreamingNodeStatsCollector {
    const PreparedGraph& plan;
    const RuntimeContext& context;
    QJsonArray rows;
    static void collect(void* user,const NumericPreparedStage& stage) {
        auto& self=*static_cast<StreamingNodeStatsCollector*>(user);
        QJsonObject row{{"node",qint64(stage.node)},
            {"kind",QString::fromUtf8(stage.kind.data(),qsizetype(stage.kind.size()))},
            {"origin",QString::fromUtf8(stage.origin.data(),qsizetype(stage.origin.size()))},
            {"counters",QJsonValue::Null},{"metadata_output",QJsonValue::Null}};
        if(stage.metadata_output)row["metadata_output"]=QJsonObject{
            {"node",qint64(stage.metadata_output->node)},{"port",int(stage.metadata_output->port)}};
        const auto stats=self.plan.node_stats(stage.node,self.context);
        row["availability"]=stats?"available":"unavailable";
        if(stats)row["counters"]=streaming_node_counters(*stats);
        else row["reason"]="missing_runtime_node";
        self.rows.append(row);
    }
};
void configure_rate(domain::NumericProcessingGraph& graph,unsigned rate) {
    graph.execution_interval={1,rate};
    for(auto& node:graph.nodes)if(node.id==1102 || node.kind=="MatrixAutocorrelation" || node.kind=="MatrixFFT" || node.kind=="TempoEvidence"){
        auto& fields=std::get<domain::TransformProcessingParameters>(node.parameters).values;
        for(auto& field:fields)if(field.key=="feature_rate_fps" || field.key=="frame_rate_fps" ||
            (node.kind=="MatrixFFT" && field.key=="sample_rate"))field.value=NumericLiteral{std::uint64_t(rate)};
    }
}
void declare_file_packets(domain::NumericProcessingGraph& graph,std::size_t maximum,const FrameLimits& limits,std::size_t metadata) {
    for(const auto id:{13,200}){
        const auto source=std::find_if(graph.nodes.begin(),graph.nodes.end(),[=](const auto& node){return node.id==id;});
        require(source!=graph.nodes.end(),"File ingress source/selector missing");
        auto& port=source->outputs.front();auto value=std::get<NumericContract>(port.contract.view());
        value.shape.extents[0]={1,id==13?maximum:std::max(value.shape.extents[0].maximum,std::uint64_t(maximum))};
        domain::OwnedProcessingContract owned;
        require_status(domain::own_processing_contract(value,limits,metadata,owned),"Cannot declare bounded file route");
        port.contract=std::move(owned);
    }
}
void prepare_file_route(domain::NumericProcessingGraph& graph,const domain::ProcessingAdmissionLimits& limits) {
    const auto source=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==13;});
    const auto selector=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==200;});
    require(source!=graph.nodes.end() && selector!=graph.nodes.end(),"File route endpoints missing");
    const auto lane=std::find_if(selector->inputs.begin(),selector->inputs.end(),[](const auto& input){return input.id==2;});
    require(lane!=selector->inputs.end(),"File selector lane missing");lane->contract=source->outputs.front().contract;
    domain::NumericProcessingGraph evaluated,executable;
    const auto result=domain::resolve_numeric_parameter_bindings(graph,limits,evaluated,executable,200);
    if(!result)throw std::runtime_error("File packet route: node "+std::to_string(result.node)+", port "+std::to_string(result.port)+", error "+std::to_string(unsigned(result.error)));
    graph=std::move(evaluated);
}
void bind_analyzer_history(domain::NumericProcessingGraph& graph,const domain::ProcessingAdmissionLimits& limits) {
    const auto history=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==7;});
    const auto analyzer=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==1102;});
    require(history!=graph.nodes.end() && analyzer!=graph.nodes.end(),"Replay history/analyzer missing");
    require(bool(domain::configure_processing_input(*analyzer,history->outputs[0].contract.view(),limits)),"Cannot bind explicit analyzer history");
}
double timing_seconds(const QJsonValue& value) {
    const auto seconds=value.toDouble(-1);
    require(std::isfinite(seconds) && seconds>=0,"Streaming owner timing seconds must be finite and nonnegative");
    return seconds;
}
std::optional<detail::StreamingOwnerTiming> owner_timing(const Options& options) {
    if(!options.streaming_owner_timing)return {};
    const auto fields=QJsonDocument::fromJson(options.streaming_owner_timing->toUtf8()).array();
    require(fields.size()==3 && fields[0].isArray(),"Streaming owner timing requires [leases, required lead, owner visibility lag]");
    detail::StreamingOwnerTiming result{{},timing_seconds(fields[1]),timing_seconds(fields[2])};
    const auto leases=fields[0].toArray();
    require(leases.size()==qsizetype(result.leases.size()),"Streaming owner timing requires eight primitive leases");
    for(qsizetype i=0;i<leases.size();++i)if(!leases[i].isNull())result.leases[std::size_t(i)]=timing_seconds(leases[i]);
    return result;
}
void validate_streaming_energy_policy(const Options& options) {
    require(!options.streaming_pcm_energy_owner || options.streaming_pcm_energy_phase_at_raw.has_value(),
        "PCM energy owner publication requires an explicit RAW nomination");
    require(!options.streaming_pcm_energy_phase_at_raw || (options.beat_graph==BeatGraph::StreamingRhythm &&
        options.streaming_timing==StreamingTimingMode::CorrectedPaced && *options.streaming_pcm_energy_phase_at_raw &&
        !options.streaming_capacity && !options.streaming_controlled_c1),
        "PCM energy phase requires ordinary corrected-paced streaming-rhythm replay and a positive RAW sample count");
    if(options.streaming_beat_phase_update.isEmpty())return;
    const auto request=detail::energy_policy_request(options.streaming_beat_phase_update);
    require(request.has_value(),"Beat phase update must be auto, per-block or hold-and-recalculate");
    require(options.beat_graph==BeatGraph::StreamingRhythm,"Beat phase update requires the streaming-rhythm graph");
    if(*request==dataflow_runtime::BeatPhaseUpdateRequest::Auto)return;
    require(options.streaming_timing==StreamingTimingMode::CorrectedPaced &&
        options.streaming_owner_timing && !options.streaming_capacity && !options.streaming_controlled_c1 && !options.streaming_adaptive_refinement &&
        !options.streaming_pcm_energy_phase_at_raw && !options.streaming_pcm_energy_owner,
        "Continuous PCM energy needs declared owner timing, independent ACF cadence and ordinary corrected-paced streaming-rhythm replay");
}
void validate_streaming_policy(const Options& options) {
    const bool streaming=options.beat_graph==BeatGraph::StreamingRhythm;
    const bool configured=!options.streaming_policy_id.isEmpty() || options.streaming_tempo_refinement!="refine-when-needed" ||
        options.streaming_budget_ops!=30000 || options.streaming_refinement_period_frames!=1;
    require(streaming || !configured,"Streaming policy settings require the streaming-rhythm graph");
    require(domain::tempo_refinement_mode(options.streaming_tempo_refinement.toStdString()).has_value(),"Unknown tempo refinement mode");
    require(options.streaming_budget_ops<=UINT32_MAX && options.streaming_refinement_period_frames>0,"Streaming policy parameters exceed their declared range");
    require(options.streaming_refinement_period_frames==1 || options.streaming_tempo_refinement=="refine-when-needed","Periodic refinement requires refine-when-needed");
    require(!options.streaming_controlled_c1 || (streaming && options.streaming_timing==StreamingTimingMode::CorrectedPaced && !options.streaming_capacity),
        "Controlled C1 PCM evidence requires corrected-paced streaming-rhythm replay");
    require(!options.streaming_owner_timing || (streaming && options.streaming_timing==StreamingTimingMode::CorrectedPaced && !options.streaming_capacity),
        "Streaming owner timing requires corrected-paced streaming-rhythm replay with heavy evidence");
    require(!options.streaming_postdurational_accents || (streaming && options.streaming_timing==StreamingTimingMode::CorrectedPaced &&
        !options.streaming_capacity && !options.streaming_controlled_c1),
        "Postdurational accents require ordinary corrected-paced streaming rhythm PCM with heavy evidence");
    require(!options.streaming_peak96_spectral_roles || (streaming && options.streaming_timing==StreamingTimingMode::CorrectedPaced &&
        !options.streaming_capacity && !options.streaming_controlled_c1),
        "Peak96 roles require ordinary corrected-paced streaming rhythm PCM with heavy evidence");
    validate_streaming_energy_policy(options);
    if(const auto& adaptive=options.streaming_adaptive_refinement){
        const domain::RhythmAdaptiveRefinementParameters pair{adaptive->maximum_period_frames,adaptive->stable_frames};
        require(pair.valid(),"Streaming adaptive refinement needs a maximum period of 1, 2, 4 or 8 and positive stable frames");
        require(streaming && options.streaming_tempo_refinement=="refine-when-needed" && options.streaming_refinement_period_frames==1 &&
            options.streaming_timing==StreamingTimingMode::CorrectedPaced && !options.streaming_capacity,
            "Streaming adaptive refinement requires corrected-paced streaming-rhythm with refine-when-needed mode, period 1 and heavy evidence");
    }
}
std::optional<dataflow_runtime::StreamingNoteOnsetMode> streaming_note_onsets(const Options& options) {
    using Mode=dataflow_runtime::StreamingNoteOnsetMode;
    const auto& mode=options.streaming_note_onsets;
    if(mode.isEmpty())return {};
    require(options.beat_graph==BeatGraph::StreamingRhythm && options.streaming_timing==StreamingTimingMode::CorrectedPaced &&
        options.streaming_owner_timing && options.streaming_postdurational_accents && !options.streaming_peak96_spectral_roles,
        "Streaming note onsets need ordinary corrected-paced streaming rhythm PCM, declared owner timing and whole-vector accents");
    if(mode=="off")return Mode::Broadband;
    if(mode=="legacy")return Mode::NoteLegacy;
    if(mode=="local-peak")return Mode::NoteLocalPeak;
    throw std::invalid_argument("Streaming note onsets must be off, legacy or local-peak");
}
void set_accent_parameter(domain::TransformProcessingParameters& target,std::string key,domain::ProcessingParameterValue value) {
    auto& fields=target.values;
    const auto at=std::find_if(fields.begin(),fields.end(),[&](const auto& field){return field.key==key;});
    if(at==fields.end())fields.push_back({std::move(key),std::move(value)});
    else at->value=std::move(value);
}
void set_controlled_route(domain::TransformProcessingParameters& target,unsigned route,std::uint64_t first,
    std::uint64_t count,const char* kind,std::uint64_t provenance,std::uint64_t group) {
    const auto key="accent_"+std::to_string(route)+"_";
    set_accent_parameter(target,key+"first",NumericLiteral{first});
    set_accent_parameter(target,key+"count",NumericLiteral{count});
    set_accent_parameter(target,key+"kind",std::string{kind});
    set_accent_parameter(target,key+"provenance",NumericLiteral{provenance});
    set_accent_parameter(target,key+"group",NumericLiteral{group});
}
void configure_controlled_c1(domain::ConfiguredProcessingNode& analyzer) {
    auto& parameters=std::get<domain::TransformProcessingParameters>(analyzer.parameters);
    set_accent_parameter(parameters,"accent_source_model",std::string{"controlled-signatures.v1"});
    set_accent_parameter(parameters,"accent_channel_count",NumericLiteral{std::uint64_t{2}});
    set_controlled_route(parameters,0,0,1,"Bass",101,1);
    set_controlled_route(parameters,1,32,33,"Hat",201,2);
}
void configure_adaptive_refinement(domain::ConfiguredProcessingNode& analyzer,const StreamingAdaptiveRefinement& adaptive) {
    auto& fields=std::get<domain::TransformProcessingParameters>(analyzer.parameters).values;
    fields.push_back({std::string(domain::rhythm_adaptive_maximum_period_key),NumericLiteral{std::uint64_t(adaptive.maximum_period_frames)}});
    fields.push_back({std::string(domain::rhythm_adaptive_stable_frames_key),NumericLiteral{std::uint64_t(adaptive.stable_frames)}});
}
void validate_options(const Options& options) {
    validate_streaming_policy(options);
    streaming_note_onsets(options);
    require(!options.input.isEmpty() && !options.output_directory.isEmpty(),"Replay input and output are required");
    require(options.packet_samples>0 && options.packet_samples<=4096,"Replay packet must have 1..4096 samples");
    const bool streaming=options.beat_graph==BeatGraph::StreamingRhythm;
    require(!options.streaming_source_prefix_samples || (streaming && *options.streaming_source_prefix_samples &&
        options.streaming_timing==StreamingTimingMode::DiagnosticUnpaced),
        "A positive streaming source prefix requires diagnostic-unpaced streaming-rhythm replay");
    require(!options.runtime_stats || streaming,"Runtime statistics require the streaming-rhythm graph");
    require(!options.streaming_capacity || (streaming && options.analysis_rate==60 && !options.reference_trace &&
        !options.runtime_stats && !options.drop_sample && options.streaming_timing==StreamingTimingMode::CorrectedPaced),
        "Streaming capacity requires explicit corrected-paced StreamingRhythm/60Hz without optional trace/stats/drop");
    const bool comparison=options.beat_graph!=BeatGraph::Replay && !streaming;
    require(comparison || !options.drop_sample,"Packet loss is available for beat comparisons");
    require(!comparison || (options.packet_samples==512 && options.analysis_rate==60 && !options.reference_trace),
        "Beat comparisons use 512-sample packets, preset cadence and no reference trace");
    require(options.drop_sample%512==0,"Drop sample must start on a 512-sample packet boundary");
    require(options.analysis_rate==30 || options.analysis_rate==45 || options.analysis_rate==60,"Replay analysis rate must be 30, 45 or 60 Hz");
    require(!streaming || (options.analysis_rate==60 && !options.reference_trace),"Streaming rhythm profile uses60Hz and no legacy reference trace");
}
std::size_t maximum_cadence_hop(unsigned sample_rate,unsigned analysis_rate) {
    dsp_kernels::SampleCadence cadence;
    require(cadence.prepare(sample_rate,1,analysis_rate),"Cannot declare replay cadence capacity");
    return cadence.base+std::size_t(cadence.fraction!=0);
}
std::size_t minimum_cadence_fifo(std::size_t packet,unsigned streaming_rate,unsigned analysis_rate) {
    const auto batch=dsp_kernels::PreparedResampler::maximum_output(packet,streaming_rate,rhythm_replay_graph::pcm_rate);
    const auto hop=maximum_cadence_hop(rhythm_replay_graph::pcm_rate,analysis_rate);
    // One extra sample covers a rounded SRC endpoint before the streaming ceil deadline.
    require(batch && hop<SIZE_MAX && batch<=SIZE_MAX-hop-1,"Replay cadence FIFO bound exhausted");
    return batch+hop+1;
}
void configure_cadence_fifo(domain::NumericProcessingGraph& graph,std::size_t samples) {
    require(samples<=UINT64_MAX/1000,"Replay cadence FIFO duration exhausted");
    const auto duration=std::uint64_t(samples)*1000,rate=std::uint64_t(rhythm_replay_graph::pcm_rate);
    const auto milliseconds=duration/rate+std::uint64_t(duration%rate!=0);
    require(milliseconds>=domain::min_mixer_fifo_ms && milliseconds<=domain::max_mixer_fifo_ms,"Replay cadence FIFO exceeds its bounded profile");
    const auto found=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.id==rhythm_replay_graph::pcm_mixer;});
    require(found!=graph.nodes.end(),"Replay cadence mixer missing");
    auto* parameters=std::get_if<domain::MixerProcessingParameters>(&found->parameters);
    require(parameters && parameters->consumption==domain::MixerConsumption::ClockedFifo,"Replay cadence requires an explicit FIFO mixer");
    parameters->fifo_milliseconds=std::max(parameters->fifo_milliseconds,std::uint32_t(milliseconds));
}
void validate_cadence_contract(const PreparedGraph& plan,std::size_t maximum_hop) {
    const auto declared=plan.port_contract(rhythm_replay_graph::pcm_mixer,domain::PortDirection::Output,0);
    require(declared.has_value(),"Replay PCM cadence contract missing");
    const auto* pcm=std::get_if<NumericContract>(&*declared);
    require(pcm && pcm->dtype==DType::Float32 && pcm->shape.rank==Rank::Vector && pcm->channel_order.size()==1,
        "Replay PCM cadence requires a mono Float32 vector");
    require(pcm->clock.domain=="local" && pcm->clock.sample_rate==rhythm_replay_graph::pcm_rate &&
        pcm->clock.tick_seconds==Ratio{1,rhythm_replay_graph::pcm_rate},"Replay PCM cadence clock differs");
    require(pcm->shape.extents[0].minimum<=1 && pcm->shape.extents[0].maximum>=maximum_hop,
        "Replay PCM cadence contract cannot hold its rational hop");
}
class ReplayCadence {
    dsp_kernels::SampleCadence streaming_,pcm_;
    std::uint64_t streaming_floor_=0,streaming_deadline_=0,pcm_begin_=0,pcm_end_=0,sequence_=0;
    std::size_t hop_=0;
    void advance_deadline() {
        const auto streaming_hop=streaming_.next();hop_=pcm_.next();
        require(streaming_hop && hop_ && streaming_floor_<=UINT64_MAX-streaming_hop,"Replay cadence source timeline exhausted");
        streaming_floor_+=streaming_hop;
        require(!streaming_.remainder || streaming_floor_<UINT64_MAX,"Replay cadence deadline exhausted");
        streaming_deadline_=streaming_floor_+std::uint64_t(streaming_.remainder!=0);
        require(pcm_begin_<=std::uint64_t(INT64_MAX)-hop_,"Replay cadence PCM timeline exhausted");
        pcm_end_=pcm_begin_+hop_;
    }
public:
    MixerInputStats queue(const PreparedGraph& plan,const RuntimeContext& state) const {
        const auto stats=plan.mixer_input_stats(rhythm_replay_graph::pcm_mixer,0,state);
        require(stats.has_value(),"Replay PCM cadence FIFO missing");
        require(!stats->dropped_samples && !stats->underrun_samples,"Replay PCM cadence FIFO dropped or invented samples");
        require(stats->depth<=stats->capacity,"Replay PCM cadence FIFO depth exceeds capacity");
        return *stats;
    }
    void prepare(unsigned streaming_rate,unsigned analysis_rate,std::size_t packet,const PreparedGraph& plan,const RuntimeContext& state) {
        require(streaming_.prepare(streaming_rate,1,analysis_rate) && pcm_.prepare(rhythm_replay_graph::pcm_rate,1,analysis_rate),
            "Cannot prepare exact replay cadence");
        const auto maximum_hop=pcm_.base+std::size_t(pcm_.fraction!=0);
        validate_cadence_contract(plan,maximum_hop);
        require(queue(plan,state).capacity>=minimum_cadence_fifo(packet,streaming_rate,analysis_rate),
            "Replay PCM cadence FIFO cannot hold one source packet and pending hop");
        advance_deadline();
    }
    bool due(std::uint64_t source_samples) const noexcept {return source_samples>=streaming_deadline_;}
    std::size_t hop() const noexcept {return hop_;}
    FrameStamp tick() {
        require(sequence_<UINT64_MAX,"Replay cadence sequence exhausted");
        FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence_;stamp.epoch=stamp.producer_epoch=1;
        stamp.stream_id="file-replay";stamp.has_sample_interval=true;stamp.discontinuity=pcm_begin_==0;
        stamp.sample_begin=stamp.timestamp_ticks=std::int64_t(pcm_begin_);stamp.sample_count=hop_;
        return stamp;
    }
    void commit() {pcm_begin_=pcm_end_;advance_deadline();}
    void finish(std::uint64_t source_samples,const MixerInputStats& queued) const {
        if(due(source_samples))throw std::runtime_error("Replay cadence EOF lacks real PCM: input="+std::to_string(source_samples)+
            " deadline="+std::to_string(streaming_deadline_)+" queued="+std::to_string(queued.depth)+" hop="+std::to_string(hop_));
    }
};
class Session {
    std::unique_ptr<QLockFile> streaming_output_lease_;
    const Options& options_;
    const SpectrumBeatReplay* spectrum_;
    const StreamingBTrackReplay* btrack_;
    const detail::StreamingRunHooks* hooks_;
    detail::StreamingCapacity capacity_;
    bool hot_=false;
    std::uint64_t decoded_samples_=0;
    Result result_;
    desktop_analysis::offline::AudioDecoder decoder_;
    NumericRuntimeProfile profile_=replay_profile();
    desktop::OfflineWorkers workers_;
    std::shared_ptr<const PreparedGraph> plan_;
    std::unique_ptr<RuntimeContext> state_;
    domain::OwnedProcessingContract source_;
    detail::Observations observations_;
    ReplayCadence cadence_;
    std::optional<detail::BeatComparison> beat_;
    std::shared_ptr<detail::StreamingTimingAdapter> streaming_timing_;
    std::optional<detail::StreamingPcmEvidence> streaming_;
    std::unique_ptr<detail::StreamingRetryDiagnostics> retry_diagnostics_;
    streaming_rhythm::Ports streaming_ports_;
    rhythm_frontend::Port streaming_rms_;
    detail::StreamingEnergySelection streaming_energy_selection_;
    dsp_kernels::rhythm::EnergyPhaseStatistics streaming_energy_statistics_;
    bool dropped_=false,gap_=false,streaming_processing_drained_=false;
    std::size_t trailing_samples_=0;
    std::vector<float> buffer_;
    std::size_t source_capacity_=0;
    std::uint64_t sequence_=0;
    QByteArray graph_json_,input_sha_;
    bool is_streaming() const noexcept {return options_.beat_graph==BeatGraph::StreamingRhythm;}
    static void receive_energy_statistics(void* raw,const dsp_kernels::rhythm::EnergyPhaseStatistics& values) noexcept {
        static_cast<Session*>(raw)->streaming_energy_statistics_=values;
    }
    void capacity_profile() noexcept {
        if(!options_.streaming_capacity)return;
        profile_.monotonic_nanoseconds=nullptr;profile_.measurement_clock=nullptr;
        profile_.execution_sample=nullptr;profile_.execution_sample_user=nullptr;profile_.ready_task_trace_fft_node=-1;
    }
    NumericRuntimeCallbacks streaming_callbacks() noexcept {return {streaming_output,nullptr,nullptr,this,streaming_terminal};}
    void observe_streaming_pcm(const NumericPortFrameView& event) {
        const auto pcm=rhythm_frontend::endpoints().pcm;
        if(event.identity.node!=pcm.node || event.identity.port!=pcm.port || event.status!=Status::ok || !event.frame.stamp.available)return;
        const auto count=std::get<NumericView>(event.frame.payload).actual[0];
        capacity_.emitted_target_samples(count);
        if(streaming_)streaming_->emitted_target_samples(count);
    }
    static void streaming_output(void* user,const NumericPortFrameView& event) {
        auto& self=*static_cast<Session*>(user);
        if(event.direction!=domain::PortDirection::Output)return;
        self.observe_streaming_pcm(event);
        if(self.streaming_ && self.streaming_rms_.node>=0 && event.identity.node==self.streaming_rms_.node)
            self.observe_evidence(event,std::nullopt);
        if(event.identity.node!=self.streaming_ports_.analyzer.node || event.identity.port>19)return;
        const auto outcome=self.state_->streaming_publication_receipt(event.publication);
        self.capacity_.observe(event,outcome);
        if(self.hooks_ && self.hooks_->output)self.hooks_->output(self.hooks_->user,event);
        if(self.streaming_)self.observe_evidence(event,outcome);
    }
    static void streaming_contextual_accent(void* user,const dataflow_runtime::StreamingPublicationReceipt& outcome,
        std::uint64_t ingress,std::uint64_t publication_ns,const dsp_kernels::rhythm::ContextualAccent& accent) noexcept {
        auto& self=*static_cast<Session*>(user);
        if(self.streaming_)self.streaming_->observe_contextual_accent(outcome,ingress,publication_ns,accent);
    }
    static void streaming_selected_tempo(void* user,const dataflow_runtime::StreamingPublicationReceipt& outcome,
        std::uint64_t ingress,std::uint64_t publication_ns,const dataflow_runtime::StreamingTempoSelectionReceipt& tempo) noexcept {
        auto& self=*static_cast<Session*>(user);
        if(self.streaming_)self.streaming_->observe_selected_tempo(outcome,ingress,publication_ns,tempo);
    }
    void observe_evidence(const NumericPortFrameView& event,const std::optional<dataflow_runtime::StreamingPublicationReceipt>& outcome) {
        const auto ingress=state_->numeric_publication_ingress(event.publication);
        const auto invocation=state_->numeric_publication_invocation(event.publication);
        const detail::StreamingPublicationReceipt receipt{1,ingress?std::optional{ingress}:std::nullopt,
            invocation?std::optional{invocation}:std::nullopt,monotonic_time(nullptr),outcome};
        streaming_->observe(event,receipt);
    }
    static void streaming_failure(void* user,const NumericNodeFailure& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        const auto receipt=self.state_->streaming_publication_receipt(event.publication);
        self.capacity_.observe_failure(receipt);
        if(self.streaming_)self.streaming_->observe_failure(receipt);
    }
    static void streaming_terminal(void* user,const NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        if(self.streaming_)(void)self.streaming_->terminal(1,event);
        const auto status=self.streaming_timing_->terminal(event.ticket);self.capacity_.terminal(event,status);
        if(status!=detail::StreamingIngressStatus::Ok && self.streaming_)self.streaming_->processing_failed();
    }
    void bind_source(domain::NodeId id) {
        const auto contract=plan_->port_contract(id,domain::PortDirection::Output,0);
        require(contract.has_value(),"Replay source contract missing");
        require_status(domain::own_processing_contract(*contract,profile_.admission.frame,profile_.admission.max_owned_metadata_bytes,source_),"Cannot own replay source");
        const auto numeric=std::get<NumericContract>(source_.view());
        require(numeric.shape.extents[0].minimum<=options_.packet_samples && options_.packet_samples<=numeric.shape.extents[0].maximum,"Replay packet exceeds source contract");
    }
    void prepare_beat_graph() {
        beat_.emplace(options_.beat_graph,result_.source_rate,spectrum_);
        auto graph=beat_->graph();QString error;
        if(beat_->source()==13 && !desktop::resolve_numeric_source_format(graph,13,result_.source_rate,1,profile_.admission,&error))
            throw std::runtime_error(error.toStdString());
        profile_=desktop::with_numeric_dsp(std::move(profile_));
        if(spectrum_)profile_=spectrum_->attach_operations(std::move(profile_));
        require_status(PreparedGraph::prepare_numeric(graph,profile_,plan_,state_),"Cannot prepare beat comparison graph");
        bind_source(beat_->source());
        const auto source=std::get<NumericContract>(source_.view());
        buffer_.resize(std::size_t(source.shape.extents[0].maximum));
        require(bool(desktop::encode_numeric_graph(graph,graph_json_)),"Cannot serialize beat comparison graph");
        beat_->open(options_.output_directory);
    }
    void prepare_streaming_directory() {
        const QDir directory(options_.output_directory);
        require(QDir().mkpath(options_.output_directory),"Cannot create replay output directory");
        const QString lease_name=QStringLiteral(".barelief-streaming-replay.lock");
        streaming_output_lease_=std::make_unique<QLockFile>(directory.filePath(lease_name));
        streaming_output_lease_->setStaleLockTime(0);
        require(streaming_output_lease_->tryLock(0),"Cannot claim replay output directory");
        auto entries=directory.entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot);
        entries.removeOne(lease_name);
        require(entries.empty(),"Replay output directory must be empty");
    }
    void describe_accent_policy(QJsonObject& policy) const {
        if(options_.streaming_controlled_c1)policy["accent_source_model"]="controlled-signatures.v1";
        if(options_.streaming_peak96_spectral_roles)policy["accent_source_model"]="peak96-role-majority.v1";
        if(options_.streaming_postdurational_accents)policy["contextual_accent_model"]="postdurational-median3.v1";
        if(!options_.streaming_note_onsets.isEmpty())policy["note_onsets"]=options_.streaming_note_onsets;
    }
    QJsonObject streaming_policy() const {
        QJsonObject policy{{"policy_id",options_.streaming_policy_id},{"tempo_refinement",options_.streaming_tempo_refinement},
            {"budget_ops",qint64(options_.streaming_budget_ops)},
            {"refinement_period_frames",qint64(options_.streaming_refinement_period_frames)}};
        describe_accent_policy(policy);
        if(options_.streaming_adaptive_refinement)
            policy["adaptive_refinement"]=detail::streaming_adaptive_refinement_json(*options_.streaming_adaptive_refinement);
        if(!options_.streaming_beat_phase_update.isEmpty())policy["beat_phase_update"]=options_.streaming_beat_phase_update;
        if(!options_.streaming_capacity)policy["pcm_energy_selection"]=streaming_energy_selection_json();
        return policy;
    }
    QJsonObject streaming_energy_selection_json() const {
        const auto& selection=streaming_energy_selection_;
        return {{"requested",energy_policy_text(selection.requested)},
            {"effective",selection.effective?QJsonValue(energy_policy_text(detail::energy_policy_name(*selection.effective))):QJsonValue()},
            {"unavailable_reason",selection.unavailable_reason.empty()?QJsonValue():QJsonValue(energy_policy_text(selection.unavailable_reason))}};
    }
    static QString energy_policy_text(std::string_view value) {
        return QString::fromLatin1(value.data(),qsizetype(value.size()));
    }
    std::uint64_t streaming_source_samples() const noexcept {
        return options_.streaming_source_prefix_samples.value_or(decoder_.length());
    }
    void bind_streaming_evidence_timing(detail::StreamingEvidenceSettings& settings) const {
        // The observer borrows SOURCE1's functional ledger. The scheduler's
        // global root capacity also includes configuration/constant sources.
        settings.ingress_capacity=streaming_timing_->ledger().capacity();
        settings.source_clock_domain=std::string(std::get<NumericContract>(source_.view()).clock.domain);
        settings.timing_kind=options_.streaming_timing==StreamingTimingMode::CorrectedPaced?2:1;
        settings.owner_timing_declaration=options_.streaming_owner_timing;
        if(!profile_.streaming_rhythm_timing)return;
        settings.timing_policy=profile_.streaming_rhythm_timing->timing.policy;
        // The stock adapter and selected callback observations use the same steady clock.
        if(!(hooks_ && hooks_->clock_fixture))settings.receiver_clock=profile_.streaming_rhythm_timing->timing.clock;
    }
    void bind_streaming_evidence_projections(detail::StreamingEvidenceSettings& settings) const {
        settings.controlled_c1=options_.streaming_controlled_c1;
        settings.postdurational_accents=options_.streaming_postdurational_accents;
        settings.selected_tempo=profile_.streaming_selected_tempo.has_value();
        settings.peak96_spectral_roles=options_.streaming_peak96_spectral_roles;
    }
    detail::StreamingEvidenceSettings streaming_evidence_settings() const {
        detail::StreamingEvidenceSettings settings;
        settings.analyzer=streaming_ports_.analyzer.node;settings.intended_source_samples=streaming_source_samples();
        settings.source_rate=result_.source_rate;
        if(options_.streaming_source_prefix_samples)settings.source_file_samples=decoder_.length();
        settings.policy_id=options_.streaming_policy_id.toStdString();settings.tempo_refinement=options_.streaming_tempo_refinement.toStdString();
        settings.budget_ops=std::uint32_t(options_.streaming_budget_ops);settings.refinement_period_frames=options_.streaming_refinement_period_frames;
        bind_streaming_evidence_projections(settings);
        if(options_.streaming_pcm_energy_phase_at_raw)
            settings.energy_phase=detail::StreamingEnergyPhaseSettings{streaming_rms_.node,*options_.streaming_pcm_energy_phase_at_raw};
        settings.adaptive_refinement=options_.streaming_adaptive_refinement;
        bind_streaming_evidence_timing(settings);
        return settings;
    }
    void prepare_streaming_evidence() {
        streaming_.emplace();
        require(streaming_->prepare(streaming_evidence_settings(),streaming_timing_->ledger()),"Cannot prepare bounded streaming evidence observer");
        state_->set_numeric_failure_observer(streaming_failure,this);
        if(options_.runtime_stats)retry_diagnostics_=std::make_unique<detail::StreamingRetryDiagnostics>();
    }

    void prepare_streaming_clock() {
        if(options_.streaming_source_prefix_samples){
            require(streaming_source_samples()<=decoder_.length() && streaming_source_samples()<=24ULL*result_.source_rate,
                "Streaming source prefix exceeds the decoded file or the 24-second bound");
        }else require(result_.source_rate==48000 && decoder_.length()<=24*48000,
            "Streaming rhythm input requires a finite mono-decoded48k WAV of at most24s without an explicit diagnostic prefix");
        prepare_streaming_directory();
        streaming_timing_=detail::StreamingTimingAdapter::prepare(profile_.source_terminal_slots.value_or(profile_.result_slots_per_node),1,hooks_?hooks_->clock_fixture:nullptr);
        require(bool(streaming_timing_),"Cannot prepare functional streaming clock/ingress ledger");
    }
    void prepare_streaming_context(const domain::NumericProcessingGraph& graph) {
        bind_streaming_energy(graph);
        capacity_profile();
        require_status(PreparedGraph::prepare_numeric(graph,profile_,plan_,state_),"Cannot prepare streaming rhythm graph");
        bind_source(1);buffer_.resize(4096);
        require(bool(desktop::encode_numeric_graph(graph,graph_json_)),"Cannot serialize streaming rhythm graph");
        require(capacity_.prepare(*plan_,streaming_ports_.analyzer.node,streaming_source_samples(),streaming_timing_->ledger().context_generation()),
            "Cannot prepare bounded all20 streaming sink");
        state_->set_numeric_failure_observer(streaming_failure,this);
        if(!options_.streaming_capacity)prepare_streaming_evidence();
    }
    void prepare_streaming_graph() {
        const auto authority=owner_timing(options_);
        require(!options_.streaming_pcm_energy_owner || authority.has_value(),"PCM energy owner publication requires declared owner timing");
        require(!authority || !hooks_ || !hooks_->clock_fixture,"Streaming owner timing uses the real replay clock");
        prepare_streaming_clock();
        const auto onsets=streaming_note_onsets(options_);
        auto composition=streaming_rhythm::make_shared(result_.source_rate,4096,{options_.streaming_tempo_refinement.toStdString(),
            options_.streaming_budget_ops,options_.streaming_refinement_period_frames,onsets.has_value()});
        streaming_ports_=composition.streaming;
        auto& builder=composition.builder;
        configure_streaming_builder(builder,authority,onsets);
        profile_=desktop::with_numeric_dsp(std::move(profile_));
        if(btrack_)attach_streaming_btrack(builder,authority.has_value());
        prepare_streaming_context(builder.finish());
    }
    void attach_streaming_btrack(examples::Builder& builder,bool authority) {
        require(authority && streaming_energy_selection_.effective && !options_.streaming_pcm_energy_phase_at_raw &&
            !options_.streaming_controlled_c1 && !options_.streaming_capacity,"BTrack grid requires trusted continuous Streaming PCM");
        btrack_->attach(builder,profile_,btrack_->mode,btrack_->select_tempo);
        const bool warm=btrack_->mode!=StreamingBTrackGridMode::Absent;
        require(profile_.streaming_alternate_grid.has_value()==warm,"Unexpected prepared BTrack grid route");
        require(profile_.streaming_selected_tempo.has_value()==btrack_->select_tempo,"Missing declared tempo selection route");
        if(profile_.streaming_selected_tempo){
            profile_.streaming_selected_tempo->receive=streaming_selected_tempo;
            profile_.streaming_selected_tempo->user=this;
        }
    }
    void configure_streaming_builder(examples::Builder& builder,const std::optional<detail::StreamingOwnerTiming>& authority,
        std::optional<dataflow_runtime::StreamingNoteOnsetMode> onsets) {
        if(onsets)profile_.streaming_note_onset=dataflow_runtime::StreamingNoteOnsetBinding{streaming_ports_.analyzer.node,*onsets};
        auto& analyzer=builder.node(streaming_ports_.analyzer.node);
        if(options_.streaming_controlled_c1)configure_controlled_c1(analyzer);
        if(options_.streaming_adaptive_refinement)
            configure_adaptive_refinement(analyzer,*options_.streaming_adaptive_refinement);
        if(options_.streaming_timing==StreamingTimingMode::CorrectedPaced)bind_streaming_timing(analyzer,authority);
        streaming_energy_selection_=detail::select_streaming_energy(options_,result_.source_rate,authority?profile_.streaming_rhythm_timing.get():nullptr);
        if(options_.streaming_pcm_energy_phase_at_raw || streaming_energy_selection_.effective)append_streaming_pcm_energy(builder);
    }
    void append_streaming_pcm_energy(examples::Builder& builder) {
        require(options_.streaming_pcm_energy_phase_at_raw.value_or(1)<=streaming_source_samples(),"PCM energy phase RAW request exceeds the input");
        streaming_rms_=streaming_rhythm::append_pcm_energy(builder,{1,0},12002,streaming_ports_.analyzer.node);
    }
    void bind_streaming_energy(const domain::NumericProcessingGraph& graph) {
        namespace r=dsp_kernels::rhythm;
        if(!streaming_energy_selection_.effective)return;
        const auto policy=*streaming_energy_selection_.effective;
        const dataflow_runtime::StreamingPcmEnergyBinding binding{
            1,streaming_rms_.node,streaming_ports_.analyzer.node,0,streaming_rms_.port,options_.streaming_pcm_energy_phase_at_raw.value_or(1),policy,
            policy==r::BeatPhaseUpdate::OneShot?nullptr:receive_energy_statistics,this};
        if(policy==r::BeatPhaseUpdate::OneShot){profile_.streaming_pcm_energy=binding;return;}
        const auto selected=dataflow_runtime::prepare_streaming_pcm_energy(profile_,graph,
            detail::energy_policy_request(options_.streaming_beat_phase_update).value(),binding);
        require(selected.effective==streaming_energy_selection_.effective,"Core declined the declared continuous PCM energy route");
    }
    void bind_streaming_timing(const domain::ConfiguredProcessingNode& analyzer,const std::optional<detail::StreamingOwnerTiming>& authority) {
        const auto clock=detail::streaming_feature_clock(analyzer);require(clock.has_value(),"Streaming timing requires the explicit numeric feature input0 clock");
        profile_.streaming_rhythm_timing=streaming_timing_->port(*clock,1,authority);
        if(options_.streaming_postdurational_accents)profile_.streaming_contextual_accent={streaming_contextual_accent,this};
        profile_.streaming_peak96_spectral_roles=options_.streaming_peak96_spectral_roles;
        require(bool(profile_.streaming_rhythm_timing),"Cannot replace the immutable streaming replay clock binding");
    }
    void prepare_graph() {
        auto graph=numeric_rhythm_replay_graph();configure_rate(graph,options_.analysis_rate);QString error;
        declare_file_packets(graph,source_capacity_,profile_.admission.frame,profile_.admission.max_owned_metadata_bytes);
        prepare_file_route(graph,profile_.admission);
        if(!desktop::resolve_numeric_source_format(graph,13,result_.source_rate,1,profile_.admission,&error))throw std::runtime_error(error.toStdString());
        bind_analyzer_history(graph,profile_.admission);
        configure_cadence_fifo(graph,minimum_cadence_fifo(options_.packet_samples,result_.source_rate,options_.analysis_rate));
        require_status(PreparedGraph::prepare_numeric(graph,profile_,plan_,state_),"Cannot prepare replay graph");
        cadence_.prepare(result_.source_rate,options_.analysis_rate,options_.packet_samples,*plan_,*state_);
        bind_source(13);
        require(bool(desktop::encode_numeric_graph(graph,graph_json_)),"Cannot serialize replay graph");
    }
    void prepare_source_storage() {
        source_capacity_=std::max(options_.packet_samples,maximum_cadence_hop(result_.source_rate,options_.analysis_rate));
        require(source_capacity_<=profile_.admission.frame.max_elements &&
            source_capacity_<=profile_.admission.frame.max_payload_bytes/sizeof(float),"Replay source capacity exceeds its bounded profile");
        buffer_.resize(source_capacity_);
    }
    void prepare_execution_profile() {
        profile_.ready_task_executor=workers_.executor();profile_.ready_task_workers=options_.compute_workers;
        profile_.ready_task_slots=std::max(profile_.ready_task_slots,std::size_t(options_.compute_workers));
        if(is_streaming()) {
            // Source receipts stay live until all descendants acknowledge completion.
            const auto floor=profile_.source_terminal_slots.value_or(profile_.result_slots_per_node);
            profile_.source_terminal_slots=std::max(floor,profile_.ready_task_workers);
        }
        require(numeric_operation_add_bytes(profile_.resources.retained_working_bytes,workers_.reserved_bytes()),"Replay worker reservation overflow");
    }
    void open_source() {
        validate_options(options_);QString error;
        if(!decoder_.open(options_.input,error,application::frequency_analysis::ChannelPolicy::Mean))throw std::runtime_error(error.toStdString());
        result_.source_rate=decoder_.sample_rate();input_sha_=hash_file(options_.input);
        prepare_source_storage();
    }
    void prepare() {
        prepare_execution_profile();
        open_source();
        if(options_.beat_graph==BeatGraph::Replay){
            prepare_graph();
            observations_.open(options_.output_directory,options_.analysis_rate,options_.reference_trace,profile_.max_windows_per_ingress);
        } else if(options_.beat_graph==BeatGraph::StreamingRhythm)prepare_streaming_graph();
        else prepare_beat_graph();
        save_bytes(QDir(options_.output_directory).filePath("graph.json"),graph_json_);
        if(hooks_ && hooks_->prepared)hooks_->prepared(hooks_->user,*plan_,*state_);
    }
    FrameStamp stamp(std::size_t count) {
        FrameStamp stamp;stamp.sequence=sequence_++;stamp.source_sequence=stamp.sequence;stamp.epoch=1;stamp.producer_epoch=1;
        stamp.available=true;stamp.stream_id="file-replay";
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(result_.input_samples);stamp.sample_count=count;stamp.has_sample_interval=true;
        stamp.discontinuity=(beat_ || is_streaming()) && (!result_.input_samples || gap_);
        return stamp;
    }
    void process_beat(std::size_t count,const NumericView& view) {
        if(count!=options_.packet_samples){trailing_samples_=count;return;}
        if(options_.drop_sample && options_.drop_sample==result_.input_samples){
            dropped_=gap_=true;return;
        }
        beat_->begin_packet(double(result_.input_samples+count)/result_.source_rate);
        const auto start=monotonic_time(nullptr);
        const NumericRuntimeCallbacks callbacks{detail::BeatComparison::receive,nullptr,nullptr,&*beat_};
        const auto input_stamp=stamp(count);
        const auto status=Status(workers_.submit(*plan_,*state_,callbacks,[&]{return plan_->process_numeric_ports(beat_->source(),{input_stamp,view},*state_,{},callbacks);}));
        beat_->finish_packet(double(monotonic_time(nullptr)-start)/1000);
        require_status(status,"Beat comparison ingress");gap_=false;
    }
    void process(std::size_t count) {
        require(result_.input_samples<=std::uint64_t(INT64_MAX)-count,"Replay source timeline exhausted");
        const auto contract=std::get<NumericContract>(source_.view());
        const PlaneLayout plane{0,{sizeof(float),0}};
        // Storage covers the prepared envelope; actual/sample_count contain
        // only decoded samples, including the short final packet.
        NumericView view{&contract,std::as_bytes(std::span{buffer_}),{&plane,1},{count,1}};
        if(is_streaming())process_streaming(count,view);
        else if(beat_)process_beat(count,view);
        else process_replay(count,view);
        result_.input_samples+=count;
        if(!beat_ && !is_streaming())drain_cadence();
    }
    struct StreamingOfferWork {
        Session& session;
        const NumericRuntimeCallbacks& callbacks;
        Status status=Status::ok;
        static bool service(void* user,std::chrono::steady_clock::time_point deadline) noexcept {
            auto& work=*static_cast<StreamingOfferWork*>(user);
            auto& owner=work.session;
            work.status=Status(owner.workers_.service_until(*owner.plan_,*owner.state_,work.callbacks,deadline));
            return work.status==Status::ok;
        }
    };
    Status offer_streaming(const DataFrameView& frame,const NumericRuntimeCallbacks& callbacks) noexcept {
        if(frame.stamp.sample_begin<0 || frame.stamp.sample_count>UINT64_MAX-std::uint64_t(frame.stamp.sample_begin))return Status::overflow;
        const auto end=std::uint64_t(frame.stamp.sample_begin)+frame.stamp.sample_count;
        StreamingOfferWork work{*this,callbacks};
        const auto offered=streaming_timing_->offer_entry(end,result_.source_rate,options_.streaming_timing==StreamingTimingMode::CorrectedPaced,
            {StreamingOfferWork::service,&work});
        if(work.status!=Status::ok)return work.status;
        return submit_streaming(frame,callbacks,offered);
    }
    Status submit_streaming(const DataFrameView& frame,const NumericRuntimeCallbacks& callbacks,
        dsp_kernels::rhythm::ClockReading offered) noexcept {
        const auto submission=plan_->submit_numeric_ports(1,0,frame,*state_,{},callbacks);
        if(submission.admission==NumericAdmission::NotAccepted){
            if(retry_diagnostics_)retry_diagnostics_->observe(*plan_,*state_,frame.stamp);
            return Status::would_block;
        }
        if(submission.admission!=NumericAdmission::Accepted)return submission.status==Status::ok?Status::invalid_argument:submission.status;
        const auto bound=streaming_timing_->accepted(submission.ticket,frame.stamp,offered);
        if(bound!=detail::StreamingIngressStatus::Ok)return Status::exhausted;
        return submission.status;
    }
    Status retry_streaming(const DataFrameView& frame,const NumericRuntimeCallbacks& callbacks) noexcept {
        // Intermediate completions may leave the source's admission credits occupied.
        switch(plan_->source_retry_state(1,0,frame.stamp,*state_)) {
        case SourceRetryState::Ready:
        case SourceRetryState::Inactive:
        case SourceRetryState::InvalidSource:
            return offer_streaming(frame,callbacks);
        default:
            return Status::would_block;
        }
    }
    void process_streaming(std::size_t count,const NumericView& view) {
        const DataFrameView frame{stamp(count),view};
        const auto callbacks=streaming_callbacks();
        // Admission owns the input before return. Bind its ledger receipt before
        // later paced service or the credit-driven owner retry.
        auto status=offer_streaming(frame,callbacks);
        if(status==Status::would_block)
            status=Status(workers_.submit(*plan_,*state_,callbacks,[&]{return retry_streaming(frame,callbacks);}));
        require_status(status,"Streaming rhythm deferred ingress");gap_=false;
    }
    void process_replay(std::size_t count,const NumericView& view) {
        observations_.available_at(double(result_.input_samples+count)/result_.source_rate);
        const NumericRuntimeCallbacks callbacks{detail::Observations::receive,nullptr,nullptr,&observations_};
        const auto input_stamp=stamp(count);
        const auto status=Status(workers_.submit(*plan_,*state_,callbacks,[&]{return plan_->process_numeric_ports(13,{input_stamp,view},*state_,{},callbacks);}));
        require_status(workers_.drain(*plan_,*state_,callbacks),"Replay committed ingress before cadence inspection");
        observations_.finish_packet();
        if(status!=Status::ok)throw std::runtime_error("Replay ingress sample "+std::to_string(result_.input_samples)+" count "+std::to_string(count)+" status "+std::to_string(unsigned(status)));
    }
    void emit_cadence(const MixerInputStats& queued) {
        const auto hop=cadence_.hop();
        const NumericRuntimeCallbacks callbacks{detail::Observations::receive,nullptr,nullptr,&observations_};
        const auto tick=cadence_.tick();
        require_status(workers_.submit(*plan_,*state_,callbacks,[&]{return plan_->process_clock(rhythm_replay_graph::pcm_clock,tick,*state_,{},callbacks);}),"Replay PCM cadence tick");
        require_status(workers_.drain(*plan_,*state_,callbacks),"Replay committed cadence before queue inspection");
        observations_.check();
        const auto after=cadence_.queue(*plan_,*state_);
        require(queued.depth>=hop && after.depth==queued.depth-hop,"Replay PCM cadence consumption differs");
        cadence_.commit();
    }
    void drain_cadence() {
        auto queued=cadence_.queue(*plan_,*state_);
        while(cadence_.due(result_.input_samples) && queued.depth>=cadence_.hop()){
            emit_cadence(queued);queued=cadence_.queue(*plan_,*state_);
        }
    }
    std::size_t emit_streaming_packets(std::size_t count) {
        std::size_t offset=0;
        while(count-offset>=options_.packet_samples) {
            // Reuse the consumed prefix as the contract's full4096 envelope.
            // Only this packet is moved; later undecoded packets stay intact.
            if(offset)std::move(buffer_.begin()+offset,buffer_.begin()+offset+options_.packet_samples,buffer_.begin());
            process(options_.packet_samples);offset+=options_.packet_samples;
        }
        // Accepted ingress has copied these samples into prepared owning slots.
        // Carry only the incomplete packet across the next bounded decode read.
        const auto remaining=count-offset;
        if(offset && remaining)std::move(buffer_.begin()+offset,buffer_.begin()+count,buffer_.begin());
        return remaining;
    }
    std::size_t decode_streaming_packet(std::span<float> packet,std::optional<std::uint64_t> prefix) {
        if(prefix)packet=packet.first(std::size_t(std::min<std::uint64_t>(*prefix-decoded_samples_,packet.size())));
        std::size_t count=0;
        QString error;
        if(!decoder_.read(packet,count,error))throw std::runtime_error(error.toStdString());
        require(count<=UINT64_MAX-decoded_samples_,"Streaming decoder sample count overflow");
        decoded_samples_+=count;
        return count;
    }
    void read_streaming_stream() {
        std::size_t retained=0;
        const auto prefix=options_.streaming_source_prefix_samples;
        while(!prefix || decoded_samples_<*prefix) {
            const auto count=decode_streaming_packet(std::span{buffer_}.subspan(retained),prefix);
            if(!count){
                require(!prefix,"Streaming decoder ended before its declared source prefix");
                break;
            }
            retained=emit_streaming_packets(retained+count);
        }
        if(retained)process(retained);
    }
    void read_stream() {
        if(is_streaming()){read_streaming_stream();return;}
        const auto packet=std::span{buffer_}.first(options_.packet_samples);
        for(;;){
            std::size_t count=0;QString error;
            if(!decoder_.read(packet,count,error))throw std::runtime_error(error.toStdString());
            if(!count)break;
            process(count);
        }
    }
    QJsonObject finish_observations() {
        if(is_streaming())return options_.streaming_capacity?finish_capacity():finish_streaming();
        if(!beat_){
            cadence_.finish(result_.input_samples,cadence_.queue(*plan_,*state_));
            result_.analysis_frames=observations_.frames();
            auto summary=observations_.finish();summary["schema"]="rhythm-replay.v1";
            summary["analysis_rate"]=int(options_.analysis_rate);summary["analyzer_input"]="float32-linear";
            return summary;
        }
        require(!options_.drop_sample || dropped_,"Requested packet loss lies outside complete audio packets");
        auto summary=beat_->finish(*plan_,*state_,profile_);result_.analysis_frames=beat_->frames();
        summary["graph_id"]=QString::fromStdString(plan_->numeric_definition()->graph_id);
        summary["analysis_rate"]=options_.beat_graph==BeatGraph::Reference?result_.source_rate/512.:60.;
        summary["dropped_at_sample"]=double(options_.drop_sample);
        summary["trailing_samples_excluded"]=double(trailing_samples_);
        return summary;
    }
    void save_streaming_receipt() {
        detail::StreamingEvidenceIdentity identity{QString::fromLatin1(input_sha_),
            QString::fromLatin1(QCryptographicHash::hash(graph_json_,QCryptographicHash::Sha256).toHex()),
            QString::fromLatin1(hash_file(QCoreApplication::applicationFilePath()))};
        identity.workers=std::uint32_t(options_.compute_workers);identity.packet_samples=std::uint32_t(options_.packet_samples);
        auto report=streaming_->report(identity);
        if(btrack_)report["streaming_btrack_grid"]=streaming_btrack_grid_name(btrack_->mode);
        save_bytes(QDir(options_.output_directory).filePath("streaming-pcm-evidence.json"),QJsonDocument(report).toJson());
    }
    void begin_hot() noexcept {
        if(!is_streaming())return;
        if(options_.streaming_capacity)capacity_.begin_measurement();
        hot_=true;if(hooks_ && hooks_->hot_begin)hooks_->hot_begin(hooks_->user);
    }
    void end_hot() noexcept {
        if(!hot_)return;
        if(hooks_ && hooks_->hot_end)hooks_->hot_end(hooks_->user);
        if(options_.streaming_capacity)capacity_.end_measurement();hot_=false;
    }
    void drain_execution() {
        const NumericRuntimeCallbacks callbacks=is_streaming()?streaming_callbacks():beat_?NumericRuntimeCallbacks{detail::BeatComparison::receive,nullptr,nullptr,&*beat_}:
            NumericRuntimeCallbacks{detail::Observations::receive,nullptr,nullptr,&observations_};
        const auto status=workers_.drain(*plan_,*state_,callbacks);
        if(is_streaming()) {
            if(status!=graph_core::frames::Status::ok)capacity_.processing_failed();
            capacity_.finish(streaming_timing_->ledger(),decoded_samples_,state_->scheduler_diagnostics());
            if(streaming_)streaming_->finish();
            streaming_processing_drained_=status==graph_core::frames::Status::ok;
        }
        require_status(status,"Replay EOF accepted work drain");
    }
    QJsonObject capacity_binding() const {
        const auto& mapping=profile_.streaming_rhythm_timing->timing.policy.mapping;
        return {{"provider_id",exact_u64(mapping.provider_id)},{"provider_epoch",exact_u64(mapping.provider_epoch)},
            {"source_domain_id",exact_u64(mapping.source_domain_id)},{"source_epoch",exact_u64(mapping.source_epoch)},
            {"mapping_ref",exact_u64(mapping.mapping_ref)},{"mapping_flags",int(mapping.flags)},
            {"provider_scope",hooks_ && hooks_->clock_fixture?"private_recorded_fixture":"process_pinned_std_chrono_steady_clock"},
            {"source_release_policy","integer_ceil_source_packet_end_from_preparation_origin"},
            {"replay_clock_origin_ns",exact_u64(streaming_timing_->origin_ns())},{"clock_meaning","declared_replay_schedule_not_ADC_or_UTC"}};
    }
    void save_capacity_receipt() {
        const detail::StreamingCapacityIdentity identity{QString::fromLatin1(input_sha_),
            QString::fromLatin1(QCryptographicHash::hash(graph_json_,QCryptographicHash::Sha256).toHex()),
            QString::fromLatin1(hash_file(QCoreApplication::applicationFilePath())),capacity_binding(),streaming_policy()};
        const auto storage=detail::streaming_capacity_storage(*plan_,*state_,streaming_timing_->ledger(),sizeof(Session));
        save_bytes(QDir(options_.output_directory).filePath("streaming-pcm-capacity.json"),
            QJsonDocument(capacity_.report(identity,storage,streaming_timing_->ledger(),state_->scheduler_diagnostics(),
                decoded_samples_,options_.packet_samples,options_.compute_workers)).toJson());
    }
    QJsonObject finish_capacity() {
        result_.analysis_frames=capacity_.cohorts();save_capacity_receipt();
        require(capacity_.complete(),"Streaming capacity processing incomplete; inspect streaming-pcm-capacity.json");
        return {{"schema","rhythm-streaming-pcm-run.v2"},{"profile_id","streaming-r4.shared-peak96.36k4096h600.corrected-paced.v2"},
            {"policy",streaming_policy()},
            {"streaming_timing_profile","corrected-paced"},{"observer_policy","capacity_minimal_all20"},
            {"analysis_frames",exact_u64(result_.analysis_frames)},{"quality_claim","bridge_functional_only"}};
    }
    QJsonObject finish_streaming() {
        save_streaming_receipt();result_.analysis_frames=streaming_->frame_count();
        save_streaming_runtime_stats();
        require(streaming_->complete(),"Streaming rhythm evidence is incomplete; inspect streaming-pcm-evidence.json");
        const bool corrected=options_.streaming_timing==StreamingTimingMode::CorrectedPaced;
        return {{"schema","rhythm-streaming-pcm-run.v2"},
            {"profile_id",detail::streaming_evidence_profile_id(corrected,bool(options_.streaming_source_prefix_samples))},
            {"policy",streaming_policy()},
            {"streaming_timing_profile",corrected?"corrected-paced":"diagnostic-unpaced"},
            {"replay_clock_origin_ns",exact_u64(streaming_timing_->origin_ns())},
            {"source_release_policy",corrected?"integer_ceil_source_packet_end_from_preparation_origin":"unpaced_diagnostic"},
            {"analysis_frames",double(result_.analysis_frames)},{"quality_claim","bridge_functional_only"}};
    }
    void save_streaming_runtime_stats() const {
        if(!options_.runtime_stats)return;
        require(!state_->has_pending_tasks(),"Runtime statistics require completed EOF drain");
        StreamingNodeStatsCollector collector{*plan_,*state_,{}};
        plan_->inspect_numeric_stages(StreamingNodeStatsCollector::collect,&collector);
        const auto receipt=QDir(options_.output_directory).filePath("streaming-pcm-evidence.json");
        const QJsonObject report{{"schema","streaming-runtime-stats.v1"},
            {"raw_artifact_sha256",QString::fromLatin1(hash_file(receipt))},
            {"boundary","after_finite_input_and_owner_drain"},
            {"duration_kind","monotonic_elapsed_not_thread_cpu"},
            {"node_duration_scope","existing_node_self_elapsed_may_include_descheduling_or_overlapping_scopes"},
            {"external_cpu_scope","process_lifetime_including_setup_hash_and_cold_reports"},
            {"additive_cpu_decomposition",false},
            {"input_samples",exact_u64(result_.input_samples)},{"packet_samples",int(options_.packet_samples)},
            {"scheduler",streaming_scheduler_counters(state_->scheduler_diagnostics())},{"nodes",collector.rows},
            {"prepared_graph_memory",streaming_prepared_graph_memory(*plan_)},
            {"source_retry",retry_diagnostics_->report(state_->scheduler_diagnostics().not_accepted)}};
        save_bytes(QDir(options_.output_directory).filePath("streaming-runtime-stats.json"),QJsonDocument(report).toJson());
    }
    QJsonObject streaming_energy_report() const {
        const auto& values=streaming_energy_statistics_;
        return {{"policy",energy_policy_text(detail::energy_policy_name(*streaming_energy_selection_.effective))},
            {"observations",exact_u64(values.observations)},
            {"eligible",exact_u64(values.eligible)},{"fits",exact_u64(values.fits)},{"holds",exact_u64(values.holds)},
            {"rejected",exact_u64(values.rejected)},{"no_new_block",exact_u64(values.no_new_block)},
            {"unavailable",exact_u64(values.unavailable)},{"offered_periods",exact_u64(values.offered_periods)},
            {"measured_periods",exact_u64(values.measured_periods)},
            {"fit_blocks",exact_u64(values.fit_blocks)},{"materialized_blocks",exact_u64(values.materialized_blocks)}};
    }
    void failed_streaming_receipt() noexcept {
        if(!is_streaming() || !state_ || !streaming_timing_ || streaming_processing_drained_)return;
        capacity_.processing_failed();if(streaming_)streaming_->processing_failed();
        try {drain_execution();}catch(...) {}
        end_hot();
        try {
            if(options_.streaming_capacity)save_capacity_receipt();
            else {streaming_->finish();save_streaming_receipt();}
        }catch(...) { /* Preserve primary processing failure. */ }
    }
    void finish() {
        auto summary=finish_observations();summary["input"]=QFileInfo(options_.input).absoluteFilePath();
        if(streaming_energy_selection_.effective && *streaming_energy_selection_.effective!=dsp_kernels::rhythm::BeatPhaseUpdate::OneShot)
            summary["streaming_pcm_energy"]=streaming_energy_report();
        summary["input_sha256"]=QString::fromLatin1(input_sha_);summary["input_samples"]=double(result_.input_samples);
        summary["source_rate"]=int(result_.source_rate);
        summary["packet_samples"]=double(options_.packet_samples);summary["channel_policy"]="mean";
        summary["graph_sha256"]=QString::fromLatin1(QCryptographicHash::hash(graph_json_,QCryptographicHash::Sha256).toHex());
        if(btrack_)summary["streaming_btrack_grid"]=streaming_btrack_grid_name(btrack_->mode);
        summary["labels_supplied_to_analyzer"]=false;
        save_bytes(QDir(options_.output_directory).filePath("summary.json"),QJsonDocument(summary).toJson());
        result_.success=true;
    }
public:
    explicit Session(const Options& options,const SpectrumBeatReplay* spectrum=nullptr,const detail::StreamingRunHooks* hooks=nullptr,
        const StreamingBTrackReplay* btrack=nullptr):
        options_(options),spectrum_(spectrum),btrack_(btrack),hooks_(hooks),workers_(options.compute_workers){}
    ~Session(){workers_.stop();}
    Result run(){
        try {prepare();begin_hot();read_stream();drain_execution();end_hot();finish();return result_;}
        catch(...) {failed_streaming_receipt();end_hot();throw;}
    }
};
}
namespace {
Result run_session(const Options& options,const SpectrumBeatReplay* spectrum,const StreamingBTrackReplay* btrack=nullptr) {
    try{return Session(options,spectrum,nullptr,btrack).run();}
    catch(const std::exception& error){Result result;result.error=QString::fromUtf8(error.what());return result;}
}
}
Result run(const Options& options) {return run_session(options,nullptr);}
Result run_streaming_btrack(const Options& options,const StreamingBTrackReplay& btrack) {
    if(options.beat_graph!=BeatGraph::StreamingRhythm || !btrack.attach ||
        (btrack.mode==StreamingBTrackGridMode::Absent && btrack.select_tempo)){
        Result result;result.error="BTrack grid requires a StreamingRhythm owner composition";return result;
    }
    return run_session(options,nullptr,&btrack);
}
Result detail::run_streaming_for_test(const Options& options,const StreamingRunHooks& hooks) {
    if(options.beat_graph!=BeatGraph::StreamingRhythm){Result result;result.error="Streaming rhythm hooks require the streaming-rhythm graph";return result;}
    try {return Session(options,nullptr,&hooks).run();}
    catch(const std::exception& error){Result result;result.error=QString::fromUtf8(error.what());return result;}
}
Result run_spectrum_beat(const Options& options,const SpectrumBeatReplay& spectrum) {
    auto comparison=options;comparison.beat_graph=BeatGraph::Compact;
    return run_session(comparison,&spectrum);
}
}
