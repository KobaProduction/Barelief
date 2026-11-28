// SPDX-License-Identifier: AGPL-3.0-or-later
#include "project_synthetic.h"
#include "value_probe.h"
#include <graph_core/frame_contract.h>
#include <graph_core/test_signal_generator.h>
#include <pipeline/numeric_engine.h>
#include <pipeline/test_signal.h>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>
#include <algorithm>
#include <stdexcept>

namespace {
constexpr int inactivity_ms=15000;

std::uint64_t counter(const QJsonObject& row,const char* name) {
    return row.value(QLatin1String(name)).toString().toULongLong();
}

struct InputPort {domain::NodeId node;std::size_t samples;};

InputPort input_port(const domain::ConfiguredProcessingNode& source) {
    const auto port=std::ranges::find(source.outputs,domain::PortId(0),&domain::ProcessingPort::id);
    if(port==source.outputs.end())throw std::invalid_argument("Synthetic project source needs PCM port 0");
    const auto contract=graph_core::frames::describe(port->contract);
    const auto* numeric=std::get_if<graph_core::frames::NumericContract>(&contract);
    if(!numeric || numeric->shape.rank!=graph_core::frames::Rank::Vector || numeric->semantic!=graph_core::frames::Semantic::PCM ||
       numeric->channel_order.size()!=1 ||
       !numeric->shape.extents[0].maximum || numeric->shape.extents[0].maximum>4096)
        throw std::invalid_argument("Synthetic project input needs bounded mono PCM (1..4096 samples per packet)");
    return {source.id,std::size_t(numeric->shape.extents[0].maximum)};
}

InputPort project_input(const domain::NumericProcessingGraph& graph) {
    const auto capture=[](const auto& node){return node.enabled && (node.kind=="AudioSource" || node.kind=="TestSignal");};
    if(std::ranges::count_if(graph.nodes,capture)!=1)
        throw std::invalid_argument("Synthetic project input requires exactly one enabled capture source");
    return input_port(*std::ranges::find_if(graph.nodes,capture));
}

class Source final:public pipeline::IAudioSource {
public:
    Source(std::size_t samples,Source*& active):active_(active) {
        frame_.channel_count=1;frame_.generation=1;
        frame_.frame_count=samples;frame_.samples.resize(samples);
    }
    ~Source() override {stop();}
    void configure(const QJsonObject& json) override {
        pipeline::TestSignalSettings settings;QString error;
        if(!pipeline::TestSignalSettings::parse(json,settings,error))throw std::invalid_argument(error.toStdString());
        sweep_={unsigned(settings.tones),std::uint32_t(settings.sample_rate),settings.minimum_hz,settings.maximum_hz,
            settings.amplitude,settings.period_seconds,settings.sweep_depth};
        frame_.sample_rate=sweep_.sample_rate;
    }
    void start() override {active_=this;if(status_)status_(true,{});}
    void stop() override {if(active_==this)active_=nullptr;}
    bool is_running() const override {return active_==this;}
    pipeline::AudioSourceKind source() const override {return pipeline::AudioSourceKind::TestSignal;}
    void set_audio_handler(AudioHandler cb) override {audio_=std::move(cb);}
    void set_status_handler(StatusHandler cb) override {status_=std::move(cb);}
    void set_lifecycle_handler(LifecycleHandler) override {}

    bool submit() {
        if(!audio_ || generator_.render(sweep_,frame_.samples)!=graph_core::frames::Status::ok ||
           !pipeline::test_signal_sample_time_ns(frame_.sample_position,sweep_.sample_rate,0,frame_.timestamp_ns))return false;
        frame_.discontinuity=frame_.sequence++==0;
        audio_(frame_);frame_.sample_position+=frame_.frame_count;
        return true;
    }
private:
    Source*& active_;
    graph_core::TestSignalGenerator generator_;
    graph_core::TestSignalSweep sweep_;
    pipeline::AudioFrame frame_;
    AudioHandler audio_;
    StatusHandler status_;
};

const char* execution_error(const QJsonObject& scheduler) {
    for(const auto* key:{"failed","cancelled","stale","rejected","dropped_packets","pcm_dropped_samples"})
        if(counter(scheduler,key))return key;
    return nullptr;
}
bool settled_counter(const QJsonArray& counters,domain::NodeId node,const char* key,std::uint64_t expected) {
    for(const auto value:counters){
        const auto row=value.toObject();
        if(row.value("node").toInt(-1)!=node)continue;
        return row.value("counters_current").toBool() && !counter(row,"errors") && counter(row,key)==expected;
    }
    return false;
}
bool matches_applied_lineage(const ValueProbe::Lineage& lineage,pipeline::DeliveryStamp applied,std::uint64_t expected) {
    return lineage.count==expected && lineage.fence==applied && lineage.continuous && lineage.first.generation && lineage.first.producer_epoch;
}
}

struct ProjectSyntheticInput::State {
    State(const domain::NumericProcessingGraph& graph,Scope scope):input(project_input(graph)),graph_id(graph.graph_id),scope(scope) {
        const auto frame=std::ranges::find(graph.nodes,scope.frame_node,&domain::ConfiguredProcessingNode::id);
        if(frame==graph.nodes.end() || !frame->enabled || frame->kind!="FrameBuffer")
            throw std::invalid_argument("Project frame proof requires an enabled FrameBuffer node");
    }
    const InputPort input;
    const std::string graph_id;
    const Scope scope;
    Source* live=nullptr;
    unsigned submitted=0;
    std::uint64_t settled=0,observed=0;
    QElapsedTimer elapsed,progress;

    void observe_progress(const QJsonObject& scheduler,std::uint64_t frames) {
        const auto pcm=counter(scheduler,"pcm_settled_packets");
        if(pcm==settled && frames==observed)return;
        settled=pcm;observed=frames;progress.restart();
    }
    bool pcm_queue_settled(const QJsonObject& diagnostics) const {
        const auto queues=diagnostics.value("pcm_packet_queues").toArray();
        if(queues.size()!=1)return false;
        const auto queue=queues.first().toObject();
        return queue.value("node").toInt(-1)==input.node && queue.value("port").toInt(-1)==0 &&
            counter(queue,"accepted_samples")==std::uint64_t(scope.packets)*input.samples && counter(queue,"discontinuities")==1 &&
            !counter(queue,"queued_packets") && !counter(queue,"dropped_samples") && !counter(queue,"overflow_packets");
    }
    bool source_complete(const ValueProbe::Lineage& pcm,pipeline::DeliveryStamp applied) const {
        return matches_applied_lineage(pcm,applied,scope.packets) && pcm.first.sequence==1 && pcm.last.sequence==scope.packets &&
            pcm.first.sample_begin==0 && pcm.first.sample_count==input.samples &&
            pcm.last.sample_begin==std::int64_t(scope.packets-1)*std::int64_t(input.samples) && (scope.packets==1 || pcm.sample_step==input.samples);
    }
    bool observer_complete(const ValueProbe::Lineage& output,const ValueProbe::Lineage& pcm,pipeline::DeliveryStamp applied) const {
        return matches_applied_lineage(output,applied,scope.frames) && output.first.source_sequence>=pcm.first.source_sequence &&
            output.last.source_sequence==pcm.last.source_sequence && output.first.generation==pcm.first.generation &&
            output.first.producer_epoch==pcm.first.producer_epoch;
    }
    bool complete(const pipeline::EngineSnapshot& snapshot,pipeline::DeliveryStamp applied,domain::NodeId observer) const {
        const auto& diagnostics=snapshot.diagnostics;
        if(snapshot.graph_revision!=applied.graph_revision || snapshot.epoch!=applied.epoch ||
           counter(diagnostics,"prepared_stage_graph_revision")!=applied.graph_revision || !pcm_queue_settled(diagnostics))return false;
        const auto counters=diagnostics.value("node_stats").toArray();
        return settled_counter(counters,input.node,"produced",scope.packets) && settled_counter(counters,scope.frame_node,"produced",scope.frames) &&
            settled_counter(counters,observer,"calls",scope.frames);
    }
    bool ready(const QJsonObject& scheduler,const ValueProbe::Lineage& pcm,const ValueProbe::Lineage& output,pipeline::DeliveryStamp applied) const {
        return submitted==scope.packets && settled==scope.packets && !counter(scheduler,"pcm_pending_packets") &&
            !scheduler.value("admission_closed").toBool() && source_complete(pcm,applied) && observer_complete(output,pcm,applied);
    }
    const char* advance(const QJsonObject& scheduler,bool applied,int watchdog_ms) {
        if(const auto* error=execution_error(scheduler))return error;
        if(elapsed.elapsed()>=watchdog_ms)return "absolute watchdog";
        if(progress.elapsed()>=inactivity_ms)return "no Apply, PCM or observer progress";
        if(!applied || !live || submitted==scope.packets || scheduler.value("admission_closed").toBool() ||
           counter(scheduler,"pcm_pending_packets"))return nullptr;
        if(!live->submit())return "source generation failed";
        ++submitted;
        return nullptr;
    }
    QJsonObject receipt(const QJsonObject& scheduler,const char* error) const {
        return {{"expected_packets",qint64(scope.packets)},{"submitted_packets",qint64(submitted)},
            {"frame_node",scope.frame_node},{"expected_frames",qint64(scope.frames)},
            {"packet_samples",qint64(input.samples)},{"elapsed_ms",elapsed.elapsed()},
            {"reason",error?QJsonValue(QString::fromLatin1(error)):QJsonValue(QJsonValue::Null)},{"scheduler",scheduler}};
    }
    void finish(QCoreApplication& app,const QJsonObject& diagnostics,const ValueProbe& pcm,const ValueProbe& probe,
                const QJsonObject& scheduler,const char* error) const {
        qInfo().noquote()<<QJsonDocument(diagnostics).toJson(QJsonDocument::Compact);
        qInfo().noquote()<<"Observed output"<<QJsonDocument(probe.report(true)).toJson(QJsonDocument::Compact);
        qInfo().noquote()<<"Observed native PCM"<<QJsonDocument(pcm.lineage().report()).toJson(QJsonDocument::Compact);
        qInfo().noquote()<<"Finite project PCM"<<QJsonDocument(receipt(scheduler,error)).toJson(QJsonDocument::Compact);
        app.exit(error?4:0);
    }
    void pump(QCoreApplication& app,const pipeline::NumericEngine& engine,const ValueProbe& pcm,const ValueProbe& probe,
              pipeline::DeliveryStamp applied,int watchdog_ms) {
        const auto scheduler=engine.scheduler_diagnostics();
        const auto output=probe.lineage();observe_progress(scheduler,output.count);
        const auto* error=advance(scheduler,applied.graph_revision!=0,watchdog_ms);
        if(!error && !ready(scheduler,pcm.lineage(),output,applied))return;
        const auto snapshot=engine.snapshot();
        if(!error && !complete(snapshot,applied,probe.node()))return;
        finish(app,snapshot.diagnostics,pcm,probe,scheduler,error);
    }
};

ProjectSyntheticInput::ProjectSyntheticInput(const domain::NumericProcessingGraph& graph,Scope scope)
    :state_(std::make_unique<State>(graph,scope)) {}

ProjectSyntheticInput::~ProjectSyntheticInput()=default;

pipeline::AudioSourceFactory ProjectSyntheticInput::factory() {
    return [this](auto){return std::make_unique<Source>(state_->input.samples,state_->live);};
}

int ProjectSyntheticInput::run(QCoreApplication& app,pipeline::NumericEngine& engine,const ValueProbe& probe,
                                  const pipeline::DeliveryStamp& applied,int watchdog_ms) {
    ValueProbe pcm(engine,{state_->graph_id,state_->input.node,pipeline::PortDirection::Output,0},true);
    state_->elapsed.start();state_->progress.start();
    QTimer pump;
    QObject::connect(&pump,&QTimer::timeout,&pump,[this,&app,&engine,&pcm,&probe,&applied,watchdog_ms]{
        state_->pump(app,engine,pcm,probe,applied,watchdog_ms);
    });
    pump.start(16);
    return app.exec();
}
