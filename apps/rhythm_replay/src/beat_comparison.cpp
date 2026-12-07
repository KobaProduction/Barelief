#include "beat_comparison.h"
#include <rhythm_replay/window_timing.h>
#include <core_app/numeric_default_graph.h>
#include <QDir>
#include <algorithm>
#include <cmath>

namespace rhythm_replay::detail {
namespace {
using namespace signal_contracts;
using namespace dataflow_runtime;
float value(const NumericView& frame,std::size_t i=0) {
    float result=0;
    require(load_element(frame,{0,i,0},result)==Status::ok,"Invalid Float32 beat observation");
    return result;
}
QJsonObject percentiles(std::vector<double>& samples) {
    if(samples.empty())return {};
    std::sort(samples.begin(),samples.end());
    const auto quantile=[&](double p){return samples[std::size_t(std::ceil(samples.size()*p))-1];};
    return {{"count",double(samples.size())},{"p50",quantile(.5)},{"p95",quantile(.95)},{"p99",quantile(.99)}};
}
struct TraceNodes {
    domain::NodeId window,onset,tempo,beats,history,length;
};
TraceNodes trace_nodes(bool reference) noexcept {
    return reference?TraceNodes{0,3,35,4,27,38}:TraceNodes{2,2103,2108,2109,2104,2106};
}
bool rhythm_node(std::string_view kind) {
    return kind=="OnsetStrength" || kind=="PowerToDb" || kind=="FeatureAggregate" ||
        kind=="FrameStride" || kind=="AutocorrelationTempogram" || kind=="TempoEstimate" ||
        kind=="DynamicBeatPath" || kind=="SpectralOnset" || kind=="OnsetDescriptor" || kind=="PeriodBeatTracker" || kind=="BeatIntervalSummary";
}
QJsonObject resource_bytes(const domain::ProcessingResources& resources) {
    return {{"plan_bytes",double(resources.plan_bytes)},{"payload_bytes",double(resources.payload_bytes)},
        {"scratch_bytes",double(resources.scratch_bytes)},{"stack_bytes",double(resources.stack_bytes)}};
}
QJsonObject node_budget(const domain::ConfiguredProcessingNode& node,const NumericRuntimeProfile& profile) {
    domain::ResolvedProcessingNode resolved;
    if(!domain::resolve_processing_node(node,profile.admission,resolved))return {};
    const auto capabilities=PreparedGraph::numeric_capabilities(profile);
    const auto support=capabilities.query(capabilities.context,resolved,capabilities.profile);
    return support.supported?resource_bytes(support.resources):QJsonObject{};
}
QJsonObject node_timings(const PreparedGraph& plan,const RuntimeContext& state,const NumericRuntimeProfile& profile,TraceNodes trace) {
    QJsonObject nodes;
    double frontend=0,rhythm=0;
    for(const auto& node:plan.numeric_definition()->nodes){
        const auto stats=plan.node_stats(node.id,state);
        if(!stats || !stats->calls)continue;
        require(!stats->errors,"Beat replay node reported errors");
        const auto duration=double(stats->self_nanoseconds)/1000;
        const bool rhythmic=rhythm_node(node.kind) || node.id==trace.history || node.id==trace.length;
        (rhythmic?rhythm:frontend)+=duration;
        nodes[QString::number(node.id)] = QJsonObject{{"kind",QString::fromStdString(node.kind)},
            {"calls",double(stats->calls)},{"self_total_us",duration},{"self_max_us",double(stats->max_self_nanoseconds)/1000},
            {"node_budget",node_budget(node,profile)}};
    }
    return {{"frontend_and_history_us",frontend},{"rhythm_us",rhythm},{"nodes",nodes}};
}
}

BeatComparison::BeatComparison(BeatGraph graph,unsigned source_rate,const SpectrumBeatReplay* spectrum)
    :graph_(graph),spectrum_(spectrum),source_rate_(source_rate) {}
domain::NumericProcessingGraph BeatComparison::graph() const {
    if(spectrum_)return spectrum_->graph;
    if(is_reference())return numeric_reference_beat_example(source_rate_).graph;
    if(graph_==BeatGraph::Compact)return numeric_compact_reference_beat_example().graph;
    return numeric_matched_mel_beat_graph();
}
domain::NodeId BeatComparison::source() const noexcept {return is_reference()?1:13;}
void BeatComparison::open(const QString& directory) {
    const QDir dir(directory);
    require(!dir.exists() || dir.entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot).empty(),
        "Replay output directory must be empty");
    require(QDir().mkpath(directory),"Cannot create replay output directory");
    onsets_.open(dir.filePath("onsets.csv"),"frame,t_center,t_ready,onset,discontinuity,sample_begin,sample_count");
    tempo_.open(dir.filePath("tempo.csv"),"snapshot,frame,t_ready,bpm");
    beats_.open(dir.filePath("beats.csv"),"snapshot,frame,t_center,t_ready");
}
void BeatComparison::begin_packet(double ready) noexcept {
    ready_=ready;
    frame_at_packet_start_=frames();
}
void BeatComparison::finish_packet(double elapsed_us) {
    if(observation_error_)std::rethrow_exception(observation_error_);
    require(!window_,"Compact STFT window without a corresponding onset");
    packet_us_.push_back(elapsed_us);
    if(frames()!=frame_at_packet_start_)frame_packet_us_.push_back(elapsed_us);
}
void BeatComparison::capture_window(const FrameStamp& stamp) {
    require(!window_ && stamp.has_sample_interval && stamp.sample_count==4096,"Invalid compact STFT sample interval");
    const auto timing=window_content_time(stamp,36000);
    require(timing.available(),"Compact STFT corrected content timing unavailable");
    window_=OnsetRow{timing.center_s,ready_,0,stamp.discontinuity,stamp.sample_begin,stamp.sample_count};
}
void BeatComparison::onset(const Event& event,const NumericView& view) {
    if(is_reference()){
        const auto end=std::llround(ready_*source_rate_);
        onset_rows_.push_back({double(end-1024)/source_rate_,ready_,value(view),event.frame.stamp.discontinuity,end-2048,2048});
        return;
    }
    require(window_.has_value(),"Compact onset without a corresponding STFT window");
    window_->value=value(view);
    onset_rows_.push_back(*window_);window_.reset();
}
void BeatComparison::tempo(const NumericView& view) {
    require(frames()>0,"Tempo observation without onset frame");
    tempo_rows_.push_back({frames()-1,ready_,value(view)});
}
void BeatComparison::beats(const NumericView& view) {
    if(spectrum_){sparse_beats(view);return;}
    const auto count=view.actual[0];
    // Window uses a fixed capacity with left zero padding during warmup.
    const auto real=std::min(count,frames());
    for(std::size_t i=0;i<real;++i){
        std::uint8_t flag=0;
        require(load_element(view,{0,count-real+i,0},flag)==Status::ok && flag<=1,"Invalid beat mask");
        if(flag)beat_rows_.push_back({tempo_rows_.size(),frames()-real+i,ready_});
    }
}
void BeatComparison::sparse_beats(const NumericView& view) {
    const auto count=spectrum_->block_frames;
    require(frames()>=count,"Sparse grid published before a complete context");
    for(std::size_t i=0;i<view.actual[0];++i){
        const auto seconds=value(view,i);
        require(std::isfinite(seconds) && seconds>=0 && seconds<double(count)/60.,"Sparse beat time is outside the context");
        const auto offset=std::size_t(std::llround(double(seconds)*60.));
        require(offset<count,"Sparse beat index is outside the context");
        beat_rows_.push_back({tempo_rows_.size()+1,frames()-count+offset,ready_});
    }
}
bool BeatComparison::observes_port(const Event& event) const noexcept {
    return event.identity.port==(spectrum_ && event.identity.node==spectrum_->beats?spectrum_->beats_port:0);
}
void BeatComparison::receive(void* user,const Event& event) noexcept {
    auto& self=*static_cast<BeatComparison*>(user);
    if(self.observation_error_ || event.direction!=domain::PortDirection::Output ||
        !self.observes_port(event) || !event.frame.stamp.available)return;
    try {self.observe(event);}
    catch(...) {self.observation_error_=std::current_exception();}
}
void BeatComparison::observe(const Event& event) {
    const auto id=event.identity.node;
    const auto trace=spectrum_?TraceNodes{2,spectrum_->onset,spectrum_->tempo,spectrum_->beats,spectrum_->history,spectrum_->stride}:
        trace_nodes(is_reference());
    if(id==trace.window){capture_window(event.frame.stamp);return;}
    if(id!=trace.onset && id!=trace.tempo && id!=trace.beats)return;
    require(event.status==Status::ok,"Beat observation failed");
    const auto& view=std::get<NumericView>(event.frame.payload);
    if(id==trace.onset)onset(event,view);
    else if(id==trace.tempo)tempo(view);
    else beats(view);
}
void BeatComparison::write_rows() {
    for(std::size_t i=0;i<onset_rows_.size();++i){
        const auto& row=onset_rows_[i];
        std::fprintf(onsets_.get(),"%zu,%.10f,%.10f,%.9g,%d,%lld,%llu\n",i,row.center,row.ready,row.value,
            int(row.discontinuity),static_cast<long long>(row.begin),static_cast<unsigned long long>(row.count));
    }
    for(std::size_t i=0;i<tempo_rows_.size();++i){
        const auto& row=tempo_rows_[i];
        std::fprintf(tempo_.get(),"%zu,%zu,%.10f,%.9g\n",i+1,row.frame,row.ready,row.bpm);
    }
    for(const auto& row:beat_rows_)
        std::fprintf(beats_.get(),"%zu,%zu,%.10f,%.10f\n",row.snapshot,row.frame,onset_rows_[row.frame].center,row.ready);
}
QJsonObject BeatComparison::finish(const PreparedGraph& plan,const RuntimeContext& state,const NumericRuntimeProfile& profile) {
    write_rows();
    require(onsets_.flush() && tempo_.flush() && beats_.flush(),"Cannot flush beat replay CSV");
    const auto memory=plan.memory_requirements();
    const auto trace=spectrum_?TraceNodes{2,spectrum_->onset,spectrum_->tempo,spectrum_->beats,spectrum_->history,spectrum_->stride}:
        trace_nodes(is_reference());
    const auto history_bytes=spectrum_?spectrum_->spectral_history_bytes:(graph_==BeatGraph::Compact?49152:0);
    return {{"schema","beat-comparison.v1"},{"analysis_frames",double(frames())},{"snapshots",double(tempo_rows_.size())},
        {"useful_spectral_history_bytes",double(history_bytes)},
        {"state_bytes",double(memory.state_bytes)},{"buffer_bytes",double(memory.buffer_bytes)},
        {"scratch_bytes",double(memory.scratch_bytes)},{"context_frames",double(spectrum_?spectrum_->block_frames:0)},{"packet_wall_us",percentiles(packet_us_)},
        {"feature_producing_packet_wall_us",percentiles(frame_packet_us_)},{"operation_timings",node_timings(plan,state,profile,trace)}};
}
}
