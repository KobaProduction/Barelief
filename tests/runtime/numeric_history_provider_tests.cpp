#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include <pipeline/graph_editor_access.h>
#include <pipeline/numeric_engine.h>
#include <pipeline/test_signal.h>
#include <core_app/numeric_default_graph.h>
#include <graph_core/test_signal_generator.h>
#include <desktop/numeric_project_document.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
using namespace signal_contracts;
using namespace pipeline;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
constexpr std::size_t sample_rate=48000,window_size=4096,history_hop=256;
class PacedHistorySource final:public IAudioSource {
    PacedHistorySource*& observer;
    TestSignalSettings settings;
    graph_core::TestSignalGenerator generator;
    AudioFrame frame;
    AudioHandler audio;
    StatusHandler status;
    bool running=false;
public:
    explicit PacedHistorySource(PacedHistorySource*& target):observer(target) {observer=this;}
    ~PacedHistorySource() override {if(observer==this)observer=nullptr;}
    void configure(const QJsonObject& parameters) override {
        QString error;
        require(TestSignalSettings::parse(parameters,settings,error) && settings.sample_rate==int(sample_rate),
            "fixture capture matches the graph sample clock");
        frame.sample_rate=sample_rate;frame.channel_count=1;frame.frame_count=history_hop;
        frame.samples.resize(history_hop);
    }
    void start() override {running=true;if(status)status(true,{});}
    void stop() override {running=false;}
    bool is_running() const override {return running;}
    AudioSourceKind source() const override {return AudioSourceKind::TestSignal;}
    void set_audio_handler(AudioHandler handler) override {audio=std::move(handler);}
    void set_status_handler(StatusHandler handler) override {status=std::move(handler);}
    void set_lifecycle_handler(LifecycleHandler) override {}
    void send() {
        require(running && bool(audio),"paced PCM uses the active capture adapter");
        const graph_core::TestSignalSweep sweep{unsigned(settings.tones),std::uint32_t(sample_rate),settings.minimum_hz,
            settings.maximum_hz,settings.amplitude,settings.period_seconds,settings.sweep_depth};
        require(generator.render(sweep,frame.samples)==graph_core::frames::Status::ok,"render deterministic PCM interval");
        require(test_signal_sample_time_ns(frame.sample_position,sample_rate,0,frame.timestamp_ns),"exact fixture sample time");
        frame.discontinuity=frame.sequence++==0;
        audio(frame);
        frame.sample_position+=history_hop;
    }
};
bool wait_for(const std::function<bool()>& predicate,int timeout=3000){
    QElapsedTimer timer;timer.start();while(!predicate() && timer.elapsed()<timeout){QCoreApplication::processEvents();QThread::msleep(1);}return predicate();
}
struct Signature {
    std::uint64_t ordinal=0,filled=0,producer=0,generation=0,sequence=0;
    std::size_t rows=0,discontinuities=0;
    std::uint64_t delivery_revision=0,delivery_epoch=0;
    std::size_t revision_boundaries=0,boundary_skipped_rows=0;
    FrameStamp stamp;
    std::size_t markers=0;
    QJsonObject last_marker;
    bool continuity_reported=false;
    bool nonzero=false,changed=false;
    std::array<float,50> latest{};
};
void print(const char* label,const Signature& s){
    std::printf("%s rows=%zu ordinal=%llu filled=%llu producer=%llu generation=%llu sequence=%llu discontinuities=%zu nonzero=%d changed=%d\n",label,s.rows,
        (unsigned long long)s.ordinal,(unsigned long long)s.filled,(unsigned long long)s.producer,
        (unsigned long long)s.generation,(unsigned long long)s.sequence,s.discontinuities,int(s.nonzero),int(s.changed));
}
}
namespace {
struct ColdHistory {
    DeliveredNumericFrame frame;
    std::uint64_t ordinal=0,filled=0;
    NumericView view() const {return std::get<NumericView>(pipeline::frame_view(frame.frame).payload);}
};
struct RetainedHistory {
    std::uint64_t ordinal=0,rows=0,producer=0,generation=0;
    std::vector<std::uint32_t> bits;
};
bool valid_row(const DeliveredNumericHistoryRow& row,const NumericView& numeric) {
    return numeric.contract->semantic==Semantic::MelEnergy && numeric.actual==std::array<std::size_t,2>{50,1}
        && numeric.planes.size()==1 && row.capacity==400
        && row.filled_count==std::min(row.accepted_row_ordinal,std::uint64_t{400});
}
bool at_expected_hop(const FrameStamp& prior,const FrameStamp& next,std::uint64_t rows) {
    if(!prior.has_sample_interval || !next.has_sample_interval || next.sample_count!=window_size ||
        rows>std::uint64_t(INT64_MAX)/history_hop)return false;
    const auto elapsed=std::int64_t(rows*history_hop);
    return prior.sample_begin<=INT64_MAX-elapsed && prior.timestamp_ticks<=INT64_MAX-elapsed &&
        next.sample_begin==prior.sample_begin+elapsed && next.timestamp_ticks==prior.timestamp_ticks+elapsed;
}
bool revision_boundary(const DeliveredNumericHistoryRow& row,const FrameStamp& stamp,Signature& signature) {
    if(row.compact.delivery.epoch!=signature.delivery_epoch || row.compact.delivery.graph_revision!=signature.delivery_revision+1
        || row.accepted_row_ordinal<=signature.ordinal || stamp.sequence<=signature.sequence || stamp.discontinuity
        || stamp.sequence-signature.sequence!=row.accepted_row_ordinal-signature.ordinal
        || !at_expected_hop(signature.stamp,stamp,row.accepted_row_ordinal-signature.ordinal))return false;
    ++signature.revision_boundaries;
    signature.boundary_skipped_rows+=row.accepted_row_ordinal-signature.ordinal-1;
    return true;
}
bool contiguous_row(const DeliveredNumericHistoryRow& row,const FrameStamp& stamp,Signature& signature) {
    if(!signature.ordinal)return row.accepted_row_ordinal==1 && stamp.sequence==1 && stamp.has_sample_interval && stamp.sample_count==window_size;
    if(stamp.producer_epoch!=signature.producer || stamp.generation!=signature.generation)return false;
    if(row.compact.delivery.epoch!=signature.delivery_epoch || row.compact.delivery.graph_revision!=signature.delivery_revision)
        return revision_boundary(row,stamp,signature);
    return row.accepted_row_ordinal==signature.ordinal+1 && stamp.sequence==signature.sequence+1 && !stamp.discontinuity &&
        at_expected_hop(signature.stamp,stamp,1);
}
QString decimal(std::uint64_t value) {return QString::number(qulonglong(value));}
QJsonObject stamp_receipt(const FrameStamp& stamp) {
    return {{"producer",decimal(stamp.producer_epoch)},{"generation",decimal(stamp.generation)},
        {"sequence",decimal(stamp.sequence)},{"source_sequence",decimal(stamp.source_sequence)},
        {"discontinuity",stamp.discontinuity},{"available",stamp.available},
        {"stamp_revision",decimal(stamp.graph_revision)},{"stamp_epoch",decimal(stamp.epoch)},
        {"timestamp_ticks",QString::number(qlonglong(stamp.timestamp_ticks))},
        {"has_sample_interval",stamp.has_sample_interval},{"sample_begin",QString::number(qlonglong(stamp.sample_begin))},
        {"sample_count",decimal(stamp.sample_count)}};
}
QJsonObject signature_receipt(const Signature& signature) {
    return {{"ordinal",decimal(signature.ordinal)},{"filled",decimal(signature.filled)},
        {"rows",decimal(signature.rows)},{"discontinuities",decimal(signature.discontinuities)},
        {"delivery_revision",decimal(signature.delivery_revision)},{"delivery_epoch",decimal(signature.delivery_epoch)},
        {"revision_boundaries",decimal(signature.revision_boundaries)},{"boundary_skipped_rows",decimal(signature.boundary_skipped_rows)},
        {"markers",decimal(signature.markers)},{"last_marker",signature.last_marker},{"stamp",stamp_receipt(signature.stamp)}};
}
QJsonObject row_receipt(const DeliveredNumericHistoryRow& row) {
    return {{"ordinal",decimal(row.accepted_row_ordinal)},{"filled",decimal(row.filled_count)},{"capacity",decimal(row.capacity)},
        {"delivery_revision",decimal(row.compact.delivery.graph_revision)}, {"delivery_epoch",decimal(row.compact.delivery.epoch)},
        {"event",int(row.event)},{"status",int(row.compact.status)}};
}
bool record_values(const NumericView& numeric,Signature& signature) {
    std::array<float,50> values{};bool valid=true;
    for(std::size_t band=0;band<values.size();++band){
        if(load_element(numeric,{0,band,0},values[band])!=Status::ok || !std::isfinite(values[band]))valid=false;
        signature.nonzero|=values[band]>0;
    }
    if(signature.rows && values!=signature.latest)signature.changed=true;
    signature.latest=values;
    return valid;
}
void record_identity(const DeliveredNumericHistoryRow& row,const FrameStamp& stamp,Signature& signature) {
    signature.ordinal=row.accepted_row_ordinal;signature.filled=row.filled_count;
    signature.discontinuities+=stamp.discontinuity;
    signature.producer=stamp.producer_epoch;signature.generation=stamp.generation;signature.sequence=stamp.sequence;
    ++signature.rows;
    signature.delivery_revision=row.compact.delivery.graph_revision;signature.delivery_epoch=row.compact.delivery.epoch;
    signature.stamp=stamp;signature.stamp.stream_id={};
}
std::array<float,50> history_row(const NumericView& view,std::size_t index) {
    std::array<float,50> result{};
    for(std::size_t band=0;band<result.size();++band)
        require(load_element(view,{0,index,band},result[band])==Status::ok,"read cold History row");
    return result;
}
void capture_retained_row(const NumericView& view,std::size_t filled,std::size_t row,std::vector<std::uint32_t>& bits) {
    const auto values=history_row(view,view.actual[0]-filled+row);
    for(std::size_t band=0;band<values.size();++band)bits[row*50+band]=std::bit_cast<std::uint32_t>(values[band]);
}
void verify_retained_row(const NumericView& view,std::size_t filled,std::size_t row,const RetainedHistory& expected) {
    const auto values=history_row(view,view.actual[0]-filled+row);
    for(std::size_t band=0;band<values.size();++band){
        const auto actual=std::bit_cast<std::uint32_t>(values[band]);const auto original=expected.bits[row*50+band];
        if(actual==original)continue;
        std::fprintf(stderr,"History retained bits ordinal=%llu row=%zu band=%zu expected=%08x actual=%08x\n",
            static_cast<unsigned long long>(expected.ordinal-expected.rows+row+1),row,band,unsigned(original),unsigned(actual));
        require(false,"compatible Apply lost a queued or delivered DSP History row");
    }
}
class HistoryProviderScenario {
    domain::NumericProcessingGraph graph=numeric_test_graph();
    const EndpointIdentity producer{"main",7,pipeline::PortDirection::Output,0};
    const EndpointIdentity consumer{"main",8,pipeline::PortDirection::Input,0};
    const EndpointIdentity count{"main",7,pipeline::PortDirection::Output,1};
    const EndpointIdentity scalar{"main",12,pipeline::PortDirection::Input,0};
    Signature source,sink;
    std::uint64_t count_value=0,scalar_value=0;
    std::size_t generic_history=0,generic_errors=0;
    bool bad=false,accepted=false,rejected=false,preview_open=true;
    std::uint64_t hot_count=0;
    std::atomic_uint64_t projected_copies{0},failed_projection_copies{0};
    QJsonArray checkpoints,first_anomalies;
    QElapsedTimer timeline;
    const char* phase="initial";
    PacedHistorySource* capture=nullptr;
    // Destroy the engine and its callbacks before the state they reference.
    NumericEngine engine{[this](auto kind){
        require(kind==AudioSourceKind::TestSignal,"fixture drives only the declared TestSignal source");
        return std::make_unique<PacedHistorySource>(capture);
    },nullptr,{},4*1024*1024,DefaultComputeWorkers,
        {nullptr,this,{},after_projection,[](void* self) noexcept {return static_cast<HistoryProviderScenario*>(self)->preview_open;}}};
    void send_when_ready() {
        const auto scheduler=engine.scheduler_diagnostics();
        require(scheduler.value("pcm_dropped_samples").toString().toULongLong()==0,"paced capture has no dropped PCM");
        // A coalesced packet descriptor can hold several capture intervals.
        if(capture && capture->is_running() && !scheduler.value("admission_closed").toBool() &&
            scheduler.value("pcm_pending_packets").toString().toULongLong()==0)capture->send();
    }
    template<class Predicate> void advance_until(Predicate ready,const char* message,int timeout=3000) {
        require(wait_for([&]{if(ready())return true;send_when_ready();return false;},timeout),message);
    }
    static void after_projection(void* user,std::size_t,graph_core::frames::Status status) noexcept {
        auto& scenario=*static_cast<HistoryProviderScenario*>(user);
        scenario.projected_copies.fetch_add(1,std::memory_order_relaxed);
        if(status!=graph_core::frames::Status::ok)scenario.failed_projection_copies.fetch_add(1,std::memory_order_relaxed);
    }
    QJsonObject receipt() {
        const auto snapshot=engine.snapshot();const auto& sampled=snapshot.diagnostics;
        return {{"phase",QString::fromLatin1(phase)},{"revision",decimal(snapshot.graph_revision)},{"epoch",decimal(snapshot.epoch)},
            {"elapsed_ns",QString::number(timeline.nsecsElapsed())},
            {"scheduler_now",scheduler_receipt()},{"sampled_capture",sampled.value("pcm_packet_queues")},
            {"sampled_delivery",sampled.value("queues")},{"sampled_revision",sampled.value("prepared_stage_graph_revision")},
            {"sampled_ready_tasks",sampled.value("ready_tasks")},
            {"projection_copies",decimal(projected_copies.load(std::memory_order_relaxed))},
            {"failed_projection_copies",decimal(failed_projection_copies.load(std::memory_order_relaxed))},
            {"producer",signature_receipt(source)},{"consumer",signature_receipt(sink)},
            {"hot_count",decimal(hot_count)},{"count",decimal(count_value)},{"scalar_count",decimal(scalar_value)}};
    }
    QJsonObject scheduler_receipt() {
        const auto current=engine.scheduler_diagnostics();QJsonObject selected;
        for(const auto* key:{"admission_closed","pcm_dropped_samples","pcm_pending_packets","pcm_settled_packets",
            "active_ingress","accepted","terminal","failed","stale","dropped_packets","dropped_samples"})
            selected.insert(QString::fromLatin1(key),current.value(QString::fromLatin1(key)));
        return selected;
    }
    void checkpoint(const char* label,const ColdHistory* cold=nullptr) {
        phase=label;
        auto entry=receipt();
        if(cold){
            const auto stamp=pipeline::frame_view(cold->frame.frame).stamp;
            entry.insert("cold",QJsonObject{{"ordinal",decimal(cold->ordinal)},{"filled",decimal(cold->filled)},
                {"delivery_revision",decimal(cold->frame.delivery.graph_revision)},{"stamp",stamp_receipt(stamp)}});
        }
        checkpoints.append(entry);
    }
    void history_anomaly(const DeliveredNumericHistoryRow& row,Signature& prior,const char* reason,const FrameStamp* stamp=nullptr) {
        bad=true;
        if(prior.continuity_reported)return;
        prior.continuity_reported=true;
        auto next=row_receipt(row);
        if(stamp)next.insert("stamp",stamp_receipt(*stamp));
        first_anomalies.append(QJsonObject{{"node",row.compact.context->endpoint.node},{"reason",QString::fromLatin1(reason)},
            {"runtime",receipt()},{"next",next}});
    }
    void report_failure() {
        const QJsonObject result{{"checkpoints",checkpoints},{"first_anomalies",first_anomalies},{"failure",receipt()}};
        const auto json=QJsonDocument(result).toJson(QJsonDocument::Compact);
        std::fflush(stdout);
        std::fprintf(stderr,"HISTORY_PROVIDER_TIMELINE %s\n",json.constData());
    }
    Signature* signature(const EndpointIdentity& endpoint) {
        return endpoint==producer?&source:endpoint==consumer?&sink:nullptr;
    }
    void receive_history(DeliveredNumericHistoryRow row) {
        if(!row.compact.context)return;
        auto* current=signature(row.compact.context->endpoint);if(!current)return;
        if(row.event!=NumericHistoryEvent::Row){++current->markers;current->last_marker=row_receipt(row);return;}
        if(row.compact.status!=Status::ok || !row.compact.frame){history_anomaly(row,*current,"invalid row status");return;}
        const auto frame=pipeline::frame_view(row.compact.frame);const auto* numeric=std::get_if<NumericView>(&frame.payload);
        if(!numeric || !valid_row(row,*numeric)){history_anomaly(row,*current,"invalid row geometry",&frame.stamp);return;}
        if(!contiguous_row(row,frame.stamp,*current))history_anomaly(row,*current,"row continuity",&frame.stamp);
        if(!record_values(*numeric,*current))history_anomaly(row,*current,"invalid row values",&frame.stamp);
        record_identity(row,frame.stamp,*current);
    }
    void receive_frame(DeliveredNumericFrame delivered) {
        if(!delivered.context)return;
        const auto& endpoint=delivered.context->endpoint;
        if(endpoint==producer || endpoint==consumer){++generic_history;generic_errors+=delivered.status!=Status::ok;return;}
        if(!delivered.frame || delivered.status!=Status::ok || (endpoint!=count && endpoint!=scalar))return;
        const auto frame=pipeline::frame_view(delivered.frame);const auto* numeric=std::get_if<NumericView>(&frame.payload);
        std::uint64_t value=0;
        if(!numeric || numeric->contract->dtype!=DType::UInt64 || numeric->contract->shape.rank!=Rank::Scalar
            || load_element(*numeric,{0,0,0},value)!=Status::ok || value>400){bad=true;return;}
        (endpoint==count?count_value:scalar_value)=value;
    }
    void bind_delivery() {
        require(engine.subscribe_numeric_frames({producer,consumer,count,scalar}),"subscribe actual History and count endpoints");
        engine.set_numeric_history_handler([this](DeliveredNumericHistoryRow row){receive_history(std::move(row));});
        engine.set_numeric_frame_handler([this](DeliveredNumericFrame frame){receive_frame(std::move(frame));});
        engine.set_reply_handler([this](const EngineReply& reply){accepted=reply.accepted;rejected=!reply.accepted;});
        require(engine.subscribe_numeric_tap({count},[this](const auto& output){
            if(!output.frame || output.status!=SessionStatus::ok)return;
            const auto number=output.frame.number(0,0);
            if(number && std::holds_alternative<std::uint64_t>(*number))hot_count=std::get<std::uint64_t>(*number);
        },{})!=0,"observe committed History occupancy independently of GUI delivery");
    }
    void submit(EngineCommand command) {
        accepted=rejected=false;engine.submit(std::move(command));
        require(wait_for([this]{return accepted||rejected;})&&accepted,"engine command rejected");
    }
    void apply() {
        EngineCommand command;command.kind=EngineCommand::ApplyGraph;command.processing=make_graph_submission(graph);
        submit(std::move(command));
    }
    ColdHistory query(const char* message) {
        ColdHistory result;
        require(desktop_frame_fixture::query_until_ready(engine,consumer,result.frame,&result.ordinal,&result.filled)==Status::ok,message);
        return result;
    }
    void hold_preview() {
        preview_open=false;
    }
    void release_preview() {
        preview_open=true;engine.set_numeric_preview_cadence_hz(120);
    }
    void start() {
        bind_delivery();apply();
        advance_until([this]{return sink.filled>=20 && count_value>=20 && scalar_value>=20;},"History/count absent at actual provider consumer");
        require(!bad && source.nonzero && sink.nonzero && sink.changed,"invalid or constant actual compact History delivery");
        print("producer7.Output0",source);print("consumer8.Input0",sink);
    }
    void idle_snapshot(const ColdHistory& after,const ColdHistory& before,const std::array<float,50>& oldest) {
        const auto view=after.view();
        require(view.contract->semantic==Semantic::History && view.actual[1]==50 && view.actual[0]==400
            && after.filled>before.filled+10 && after.ordinal>before.ordinal+10,"actual History accumulator stops without GUI delivery");
        const auto first=history_row(view,view.actual[0]-after.filled);
        const auto newest=history_row(view,view.actual[0]-1);
        require(first==oldest,"earlier History row overwritten before ring full");
        require(newest!=first,"History rows do not distinguish earlier/latest Mel values");
        std::printf("idle consumer snapshot before=%llu/%llu after=%zu/%llu dimensions=[%zu][%zu]\n",
            (unsigned long long)before.filled,(unsigned long long)before.ordinal,view.actual[0],
            (unsigned long long)after.ordinal,view.actual[0],view.actual[1]);
    }
    std::uint64_t grow_without_delivery() {
        hold_preview();
        const auto delivered=sink.ordinal;
        auto before=query("consumer History snapshot unavailable");
        require(before.view().actual[0]==400,"cold snapshot must expose fixed capacity");
        before.frame={};
        auto initial=query("snapshot first row");
        const auto oldest=history_row(initial.view(),initial.view().actual[0]-initial.filled);
        const auto initial_ordinal=initial.ordinal;initial.frame={};
        before.ordinal=initial_ordinal;
        advance_until([&]{return hot_count>initial_ordinal+10;},"processed History grows by over ten rows while GUI delivery is gated");
        const auto after=query("consumer History snapshot after idle unavailable");
        require(sink.ordinal==delivered,"held preview unexpectedly delivered History rows");
        idle_snapshot(after,before,oldest);
        release_preview();
        return after.ordinal;
    }
    void resume_delivery(std::uint64_t ordinal) {
        advance_until([this,ordinal]{return sink.ordinal>=ordinal+3;},"compact History delivery stalled");
        print("growing consumer8.Input0",sink);
        std::printf("count7.Output1=%llu scalar12.Input0=%llu regularHistoryFrames=%zu errors=%zu older rows preserved\n",
            (unsigned long long)count_value,(unsigned long long)scalar_value,generic_history,generic_errors);
        require(!bad,"invalid compact History/count delivery before compatible Apply");
    }
    ColdHistory queued_snapshot(std::uint64_t delivered) {
        advance_until([&]{return hot_count>=delivered+3;},"actual History worker creates old-revision presentation backlog",1500);
        auto snapshot=query("pre-Apply cold History unavailable");
        require(snapshot.ordinal>=delivered+2,"fixture did not queue old-revision History rows");
        return snapshot;
    }
    RetainedHistory capture_before_apply() {
        // Retire actual queued presentation rows while retaining the DSP rows.
        hold_preview();
        RetainedHistory result;result.producer=sink.producer;result.generation=sink.generation;
        const auto snapshot=queued_snapshot(sink.ordinal);
        checkpoint("before Apply with preview held",&snapshot);
        result.ordinal=snapshot.ordinal;result.rows=snapshot.filled;result.bits.resize(result.rows*50);
        const auto view=snapshot.view();
        for(std::size_t row=0;row<result.rows;++row)capture_retained_row(view,result.rows,row,result.bits);
        return result;
    }
    void verify_delivery_boundary(const RetainedHistory& before) {
        require(!bad,"invalid compact History delivery during compatible Apply");
        require(source.producer==before.producer && sink.producer==before.producer
            && source.generation==before.generation && sink.generation==before.generation,"compatible Apply changes source incarnation");
        require(source.revision_boundaries==1 && sink.revision_boundaries==1
            && source.boundary_skipped_rows>=2 && sink.boundary_skipped_rows>=2,"old-revision row fence was not exercised");
    }
    std::uint64_t verify_retained(const RetainedHistory& before) {
        const auto after=query("post-Apply cold History unavailable");const auto view=after.view();
        checkpoint("retained snapshot after compatible Apply",&after);
        require(view.actual[0]==400 && after.filled>before.rows && after.ordinal>=before.ordinal+6,"compatible Apply clears accumulated History");
        for(std::size_t row=0;row<before.rows;++row)verify_retained_row(view,after.filled,row,before);
        std::printf("compatible Apply retained all%llu rows; old queued presentation rows fenced source%zu/sink%zu; within-revision ordinals contiguous\n",
            (unsigned long long)before.rows,source.boundary_skipped_rows,sink.boundary_skipped_rows);
        return after.ordinal;
    }
    std::uint64_t compatible_apply() {
        const auto before=capture_before_apply();
        for(auto& node:graph.nodes)if(node.id==8)node.enabled=false;
        phase="compatible Apply in progress";
        apply();
        checkpoint("compatible Apply reply before preview release");
        release_preview();
        advance_until([this,&before]{return sink.ordinal>=before.ordinal+6 && count_value>=before.ordinal+6
            && scalar_value>=before.ordinal+6;},"compatible Apply resets or stalls History/count");
        verify_delivery_boundary(before);
        return verify_retained(before);
    }
    void continuous_delivery(std::uint64_t ordinal) {
        phase="continuous delivery after retained snapshot";
        ColdHistory after;
        const auto status=desktop_frame_fixture::await_ready([&]{
            if(source.ordinal<ordinal+3 || sink.ordinal<ordinal+3){send_when_ready();return Status::would_block;}
            return desktop_frame_fixture::query(engine,consumer,after.frame,&after.ordinal,&after.filled);
        });
        require(status==Status::ok,"continuous compact delivery and cold History progress");
        checkpoint("continuous cold snapshot",&after);
        require(after.ordinal>ordinal,"core history paused after compatible Apply");
        require(!bad,"invalid continuous History/count delivery");
        const auto scheduler=engine.scheduler_diagnostics();
        require(scheduler.value("pcm_dropped_samples").toString().toULongLong()==0 &&
            scheduler.value("dropped_packets").toString().toULongLong()==0,"no capture or Core PCM loss in any fixture phase");
        require(source.discontinuities==1 && sink.discontinuities==1,"each endpoint marks only its initial source boundary");
        std::printf("hot regularHistoryFrames=%zu errors=%zu\n",generic_history,generic_errors);
        require(generic_history==0,"hot regular History frames interleave compact row events on the same endpoint");
    }
public:
    void run() {
        timeline.start();
        try {start();resume_delivery(grow_without_delivery());continuous_delivery(compatible_apply());}
        catch(...) {report_failure();throw;}
    }
};
}
int main(int argc,char** argv) {
    QCoreApplication application(argc,argv);
    try {HistoryProviderScenario scenario;scenario.run();std::puts("actual History provider failures=0");return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"actual History provider FAIL: %s\n",error.what());return 1;}
}
