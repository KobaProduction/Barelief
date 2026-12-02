#include "../support/desktop_frame_fixture.h"
#include <pipeline/graph_editor_access.h>
#include "../support/numeric_delivery_access.h"
#include "../support/frame_access.h"
#include "isolated_gui_platform.h"
#include "numeric_gui_fixture.h"
#include <core_app/core_application.h>
#include <core_app/main_window.h>
#include <core_app/graph_panel.h>
#include <core_app/numeric_default_graph.h>
#include <core_app/numeric_view_adapter.h>
#include "numeric_render_fixture.h"
#include <barelief/spectrograms/spectrogram_graph.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/numeric_node_operations.h>
#include <desktop/numeric_project_document.h>
#include <pipeline/audio_source.h>
#include <QAbstractButton>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace pipeline;
using namespace signal_contracts;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
bool wait_for(const std::function<bool()>& predicate){QElapsedTimer timer;timer.start();gui_fixture::phase_trace::Scope trace("numeric_desktop.wait",2500);while(!trace.predicate(predicate)&&timer.elapsed()<2500){trace.events();QThread::msleep(1);}return trace.predicate(predicate);}
constexpr std::uint32_t ProbeSampleRate=48000,ProbeChannels=1;
struct Probe {
    AudioSourceKind kind;
    IAudioSource::AudioHandler audio;
    IAudioSource::StatusHandler status;
    QJsonObject settings;
    AudioSourceDiagnostics negotiated;
    int starts=0,stops=0;
};
class Source final:public IAudioSource {
    std::shared_ptr<Probe> probe;
public:
    explicit Source(std::shared_ptr<Probe> p):probe(std::move(p)){}
    void configure(const QJsonObject& settings)override{probe->settings=settings;}
    void start() override {
        ++probe->starts;
        probe->negotiated={};
        const auto channels=probe->settings.value("channel_count").toInt(-1);
        const auto rate=probe->settings.value("sample_rate").toInt(-1);
        if(probe->starts<=2)std::fprintf(stderr,"Probe start kind=%d rate_request=%d lane_request=%d audio_cb=%d status_cb=%d\n",
            int(probe->kind),rate,channels,int(bool(probe->audio)),int(bool(probe->status)));
        // A zero channel request opens the selected endpoint in its native
        // format. An explicit request must match the endpoint's capability.
        if(channels!=0 && (channels!=int(ProbeChannels) || rate!=int(ProbeSampleRate))){
            probe->status(false,QStringLiteral("Probe capture refused the requested format"));
            return;
        }
        probe->negotiated.sample_rate=probe->negotiated.native_sample_rate=ProbeSampleRate;
        probe->negotiated.delivered_channels=probe->negotiated.native_channels=ProbeChannels;
        probe->status(true,{});
    }
    void stop()override{++probe->stops;}
    bool is_running()const override{return probe->negotiated.delivered_channels && probe->starts>probe->stops;}
    AudioSourceDiagnostics diagnostics() const override{return probe->negotiated;}
    AudioSourceKind source()const override{return probe->kind;}
    void set_audio_handler(AudioHandler handler)override{probe->audio=std::move(handler);}
    void set_status_handler(StatusHandler handler)override{probe->status=std::move(handler);}
    void set_lifecycle_handler(LifecycleHandler)override{}
};
QJsonObject encode(const domain::NumericProcessingGraph& graph){QByteArray bytes;require(bool(desktop::encode_numeric_graph(graph,bytes)),"canonical graph encode");return QJsonDocument::fromJson(bytes).object();}
struct ScopeExit {std::function<void()> cleanup;~ScopeExit(){try{cleanup();}catch(...){}}};
void report_stalled_capture(CoreApplication& app,const char* scenario) {
    const auto snapshot=app.presenter().client().snapshot();
    const auto capture=snapshot.statuses.value("capture");
    const auto queues=QJsonDocument(snapshot.diagnostics.value("pcm_packet_queues").toArray()).toJson(QJsonDocument::Compact);
    std::fprintf(stderr,"%s: graph_revision=%llu pending_apply=%d capture=%d error=%s queues=%s\n",scenario,
        static_cast<unsigned long long>(snapshot.graph_revision),int(app.presenter().graph_request_pending()),
        int(capture.state),qPrintable(capture.error),queues.constData());
}
static void vector_preview_cases(const auto& send,const auto& clock,auto* chart,CoreApplication& app,const auto& context,const DeliveryStamp& delivery) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.FIFO.cases");
    send(.1f);send(.2f);send(.3f);
    clock();require(wait_for([&]{return chart->peak_value()==.3f;}),"Preview did not select newest queued vector");
    clock();require(wait_for([&]{return chart->peak_value()==.3f;}),"Idle preview replayed stale queued vector");
    clock();require(wait_for([&]{return chart->peak_value()==.3f;}),"Idle preview lost newest vector");
    send(.4f);send(.5f);send(.6f);send(.7f);
    clock();require(wait_for([&]{return chart->peak_value()==.7f;}),"Preview overflow replayed stale pending vector");
    send(.8f,true);clock();require(wait_for([&]{return chart->peak_value()==.8f;}),"FIFO discontinuity replayed an older pending vector");
    send(.9f);auto& presenter=app.presenter();emit presenter.numeric_frame_ready({context,delivery,{},pipeline::SessionStatus::unavailable});
    clock();require(wait_for([&]{return chart->value_count()==0;}),"FIFO terminal marker retained stale queued samples");
    // A late older service revision cannot resurrect data after the terminal.
    require(delivery.epoch>0,"FIFO service epoch fixture");send(.95f,false,true);
    clock();require(wait_for([&]{return chart->value_count()==0;}),"FIFO old delivery escaped its service fence");
}

static signal_contracts::Status fill_workflow_history(CoreApplication& app,const EndpointIdentity& history,const auto& feed,const auto& probes,DeliveredNumericFrame& full,std::uint64_t& ordinal,std::uint64_t& filled) {
    signal_contracts::Status status=signal_contracts::Status::unavailable;int blocks=0;
    while(blocks<1400 && !(status==signal_contracts::Status::ok && filled==400 && ordinal>400)) {
        full={};feed(probes[0],100);blocks+=100;
        status=desktop_frame_fixture::query_until_ready(app.pipeline(),history,full,&ordinal,&filled);
    }
    std::printf("History fill: PCM blocks=%d ordinal=%llu filled=%llu status=%d\n",blocks,
        (unsigned long long)ordinal,(unsigned long long)filled,int(status));
    return status;
}
static void full_history_workflow(CoreApplication& app,const EndpointIdentity& history,auto& historyDisplay,SpectrogramGraph& surface,const auto& feed,const auto& probes) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.full_history");
        // PCM block count is not analysis row count: at 120 analyses/s and
        // 48 kHz each History row spans 400 samples, not one 256-sample block.
        DeliveredNumericFrame full;std::uint64_t fullOrdinal=0,fullFilled=0;
        const auto status=fill_workflow_history(app,history,feed,probes,full,fullOrdinal,fullFilled);
        gui_fixture::phase_trace::frame("numeric_desktop.full_history",7,full,status);
        if(fullFilled!=400 || fullOrdinal<=400)report_stalled_capture(app,"History fill");
        require(status==signal_contracts::Status::ok && fullFilled==400 && fullOrdinal>400,"History never reaches full fixed capacity");
        require(historyDisplay.accept_history_snapshot(full,fullOrdinal,fullFilled)==pipeline::SessionStatus::ok && historyDisplay.render(history,0,render_fixture::Target{nullptr,&surface,nullptr,true})==pipeline::SessionStatus::ok,"full History renderer failed");
        const auto fullView=std::get<NumericView>(pipeline::frame_view(full.frame).payload);
        require(fullView.contract->coordinates[0].unit==NumericUnit::Seconds && fullView.contract->coordinates[1].unit==NumericUnit::Hertz && fullView.coordinates.axes[0].size()==400*8 && fullView.coordinates.axes[1].size()==50*8,"factory pipeline lost explicit physical History coordinates");
        const auto physicalAxes=surface.projected_axis_metadata();
        require(physicalAxes.time_coordinates && physicalAxes.column_coordinates && physicalAxes.age(0)==0,"real full pipeline does not expose seconds and Hertz to the surface");
        for(size_t band=0;band<50;++band){
            const auto frequency=pipeline::decode_coordinate(fullView.coordinates.axes[1].subspan(band*8,8));
            const auto expected=700.*std::expm1(std::log1p(24000./700.)*double(band+1)/51.);
            require(std::abs(frequency-expected)<1e-8 && physicalAxes.column(double(band))==frequency,"History/surface frequency is not the runtime Mel filter-bank centre");
        }
        const auto firstTime=pipeline::decode_coordinate(fullView.coordinates.axes[0].first(8));
        const auto lastTime=pipeline::decode_coordinate(fullView.coordinates.axes[0].subspan(399*8,8));
        require(lastTime>firstTime && std::abs(physicalAxes.age(399)-(lastTime-firstTime))<1e-12,"surface delay does not match real retained source timestamps");
        const auto matrixOwner=surface.projection_storage_identity();float amplitude=0;
        require(surface.projected_history_sample(399,18,amplitude),"rendered amplitude before axis change");
        surface.set_axis_display_modes("positions","positions");
        require(!surface.projected_axis_metadata().column_coordinates && surface.projected_axis_metadata().column(18)==18 && surface.projected_axis_metadata().age(399)==399,"actual pipeline axis selectors do not select positions/frames");
        surface.set_axis_display_modes("coordinates","coordinates");float restoredAmplitude=0;
        require(surface.projected_axis_metadata()==physicalAxes && surface.projection_storage_identity()==matrixOwner && surface.projected_history_sample(399,18,restoredAmplitude) && restoredAmplitude==amplitude,"axis selectors changed producer data, sample storage or physical coordinate values");
        const auto fullRevision=surface.history_projection_revision();full={};
        feed(probes[0],24);
        DeliveredNumericFrame rolling;std::uint64_t rollingOrdinal=0,rollingFilled=0;
        require(desktop_frame_fixture::query_until_ready(app.pipeline(),history,rolling,&rollingOrdinal,&rollingFilled)==signal_contracts::Status::ok && rollingOrdinal>fullOrdinal && rollingFilled==400,"History stopped replacing rows after capacity");
        require(historyDisplay.accept_history_snapshot(rolling,rollingOrdinal,rollingFilled)==pipeline::SessionStatus::ok && historyDisplay.render(history,0,render_fixture::Target{nullptr,&surface,nullptr,true})==pipeline::SessionStatus::ok,"rolling History render failed");
        require(surface.projected_history_frames()==400 && surface.history_projection_revision()>fullRevision,"full graph froze after History filled");rolling={};
}

static void source_replacement_workflow(CoreApplication& app,SchemeEditorWidget* editor,const auto& apply,const auto& probes) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.source_replacement");
        require(editor->load_preset("alternate-capture"),"alternate physical-source preset load");apply();
        require(wait_for([&]{return probes.size()==2;}),"new preset source absent");require(probes[1]->kind==AudioSourceKind::Microphone,"preset reused prior physical source");
        require(probes[0]->stops==1,"source replacement retained old provider");
        const auto retired=probes[0]->status;retired(false,"retired loopback error");probes[1]->status(false,"current test failure");
        require(wait_for([&]{return gui_fixture::phase_trace::snapshot(app).statuses.value("capture").state==State::Failed;}),"source error not exposed");
        require(gui_fixture::phase_trace::snapshot(app).statuses.value("capture").error.contains("current test failure")&&!gui_fixture::phase_trace::snapshot(app).statuses.value("capture").error.contains("retired loopback error"),"retired source error escaped fence");
        require(gui_fixture::phase_trace::snapshot(app).statuses.value("analyzer").state==State::Running,"source failure stopped core");
}

static void observe_workflow_pcm(const DeliveredNumericFrame& frame,std::uint64_t& sourcePcm,std::uint64_t& pcm) {

            if(!frame.context||(frame.context->endpoint.node!=1 && frame.context->endpoint.node!=9)||!frame.frame||!pipeline::frame_view(frame.frame).stamp.available)return;
            const auto view=pipeline::frame_view(frame.frame);const auto* values=std::get_if<NumericView>(&view.payload);
            if(!values)return;double energy=0;
            for(std::size_t i=0;i<values->actual[0];++i){float value=0;
                require(load_element(*values,{0,i,0},value)==signal_contracts::Status::ok&&std::isfinite(value),"invalid source PCM delivery");energy+=double(value)*value;}
            if(energy>0){if(frame.context->endpoint.node==1)++sourcePcm;else ++pcm;}
}

static AudioFrame workflow_pcm_frame(const AudioSourceDiagnostics& format,std::uint64_t sequence) {
    AudioFrame frame;
    frame.sample_rate=format.sample_rate;
    frame.channel_count=format.delivered_channels;
    frame.sequence=sequence;
    frame.generation=1;
    frame.frame_count=256;
    frame.sample_position=(sequence-1)*frame.frame_count;
    frame.timestamp_ns=std::int64_t(frame.sample_position*1000000000ULL/frame.sample_rate);
    frame.samples.resize(frame.frame_count*frame.channel_count);
    for(std::size_t sample=0;sample<frame.frame_count;++sample)for(int tone=0;tone<8;++tone){
        const auto phase=6.283185307179586*double(73+113*tone)*double(frame.sample_position+sample)/frame.sample_rate;
        frame.samples[sample]+=float(.02*std::sin(phase));
    }
    return frame;
}
static void feed_workflow_pcm(pipeline::NumericEngine& engine,const std::shared_ptr<Probe>& probe,int blocks,std::uint64_t& sequence) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.feed",blocks);
    const auto terminal=[&]{return engine.scheduler_diagnostics().value("terminal").toString().toULongLong();};
    const auto before=terminal();
    constexpr int capture_batch=8;
    for(int sent=0;sent<blocks;){
        const auto end=std::min(sent+capture_batch,blocks);
        while(sent<end){probe->audio(workflow_pcm_frame(probe->negotiated,++sequence));++sent;}
        require(wait_for([&]{return terminal()==before+std::uint64_t(sent);}),"paced GUI workflow capture reaches every terminal");
    }
}

static void render_cold_workflow(const NumericView& coldView,DeliveredNumericFrame& cold,const EndpointIdentity& history,presentation::NumericViewAdapter& historyDisplay,SpectrogramGraph& surface) {
        for(size_t row=0;row<400;++row)for(size_t band=0;band<50;++band){float v=1;require(load_element(coldView,{0,row,band},v)==signal_contracts::Status::ok && v==0,"cold History is not fully zero-filled");}
        require(historyDisplay.bind(history)==pipeline::SessionStatus::ok,"bind live History renderer");
        require(historyDisplay.accept_history_snapshot(cold,0,0)==pipeline::SessionStatus::ok && historyDisplay.render(history,0,render_fixture::Target{nullptr,&surface,nullptr,true})==pipeline::SessionStatus::ok,"cold authoritative History rendering failed");
        require(surface.projected_history_frames()==400 && surface.projected_axis_metadata().ages.size()==400 && surface.projected_axis_metadata().age(399)==399,"cold plot does not expose full fixed extent");cold={};

}
static void prepare_cold_history(CoreApplication& app,const EndpointIdentity& history,presentation::NumericViewAdapter& historyDisplay,SpectrogramGraph& surface) {
        DeliveredNumericFrame cold;std::uint64_t coldOrdinal=99,coldFilled=99;
        require(desktop_frame_fixture::query_until_ready(app.pipeline(),history,cold,&coldOrdinal,&coldFilled)==signal_contracts::Status::ok,"cold History query did not complete");
        const auto coldView=std::get<NumericView>(pipeline::frame_view(cold.frame).payload);
        require(coldView.actual[0]==400 && coldView.actual[1]==50 && coldOrdinal==0 && coldFilled==0,"cold History must expose 400 prepared rows without advancing");
        render_cold_workflow(coldView,cold,history,historyDisplay,surface);
}
struct WorkflowHistorySnapshot {
    DeliveredNumericFrame frame;
    std::uint64_t ordinal=0,filled=0;
};
static bool newer_workflow_history(const DeliveredNumericFrame& current,const DeliveredNumericFrame& before) {
    return history_storage_order(current.history_storage_revision,current.delivery,before.history_storage_revision,before.delivery)
        ==HistoryStorageOrder::Newer;
}
static void verify_history_reset_recovery(CoreApplication& app,const std::shared_ptr<Probe>& probe,std::uint64_t& sequence) {
    const EndpointIdentity alias{"main",8,pipeline::PortDirection::Input,0};
    WorkflowHistorySnapshot before,after;
    require(desktop_frame_fixture::query_until_ready(app.pipeline(),alias,before.frame,&before.ordinal,&before.filled)
        ==signal_contracts::Status::ok && before.frame.history_storage_revision && before.ordinal>=400 && before.filled==400,
        "The forwarding view must start with an owned, stamped full History snapshot");
    require(before.frame.history_storage_revision->owner_node==7,"The forwarding view must identify its actual History owner");
    auto* inspector=app._ctx.data_flow_graph->delegateModel<AudioNodeModel>(8);
    require(inspector && inspector->preview_history_snapshot(before.frame,before.ordinal,before.filled),"Install full History in the view inspector");
    presentation::NumericViewAdapter display({1,{400,50,1048576,{true,32768}},{true,32768}});
    SpectrogramGraph surface;
    render_fixture::Target target{nullptr,&surface,nullptr,true};
    require(display.bind(alias)==pipeline::SessionStatus::ok &&
        display.accept_history_snapshot(before.frame,before.ordinal,before.filled)==pipeline::SessionStatus::ok &&
        display.render(alias,0,target)==pipeline::SessionStatus::ok,"Install the same full History in the renderer");
    QObject observer;
    QObject::connect(&app.presenter(),&GuiPresenter::numeric_history_snapshot_ready,&observer,[&](const auto& frame,quint64 ordinal,quint64 filled){
        if(frame.context && frame.context->endpoint==alias && frame.status==pipeline::SessionStatus::ok && frame.frame &&
           newer_workflow_history(frame,before.frame) && filled && ordinal>after.ordinal)after={frame,ordinal,filled};
    });
    app.presenter().set_observer_numeric_endpoints(&observer,{alias});
    ++sequence;
    feed_workflow_pcm(app.pipeline(),probe,16,sequence);
    app.presenter().client().request_numeric_preview_snapshot(alias);
    require(wait_for([&]{return after.ordinal!=0;}),"A physical PCM gap must publish a new owning History in the same graph binding");
    const auto old_stamp=before.frame.frame.stamp(),new_stamp=after.frame.frame.stamp();
    require(after.ordinal<before.ordinal && after.filled<before.filled && old_stamp.producer_epoch==new_stamp.producer_epoch &&
        old_stamp.generation==new_stamp.generation,"A same-source reset must lower occupancy and ordinal in the new storage generation");
    require(display.accept_history_snapshot(after.frame,after.ordinal,after.filled)==pipeline::SessionStatus::ok &&
        display.render(alias,0,target)==pipeline::SessionStatus::ok &&
        inspector->preview_history_snapshot(after.frame,after.ordinal,after.filled),"Renderer and inspector must both adopt the confirmed reset");
    const auto projection=surface.projection_storage_identity();
    require(display.accept_history_snapshot(before.frame,before.ordinal,before.filled)==pipeline::SessionStatus::would_block &&
        !inspector->preview_history_snapshot(before.frame,before.ordinal,before.filled) &&
        display.render(alias,0,target)==pipeline::SessionStatus::ok && surface.projection_storage_identity()==projection,
        "A late owner from before the gap must not replace the new projection or inspector values");
    const auto reset_ordinal=after.ordinal;
    feed_workflow_pcm(app.pipeline(),probe,16,sequence);
    app.presenter().client().request_numeric_preview_snapshot(alias);
    require(wait_for([&]{return after.ordinal>reset_ordinal;}) &&
        display.accept_history_snapshot(after.frame,after.ordinal,after.filled)==pipeline::SessionStatus::ok &&
        inspector->preview_history_snapshot(after.frame,after.ordinal,after.filled),"The restarted History must continue at its next ordinal");
}
struct RebindHold {
    QSemaphore entered,release;
};
static void reselect_while_worker_held(GuiPresenter& presenter,NumericEngine& engine) {
    const auto gate=std::make_shared<RebindHold>();
    require(QMetaObject::invokeMethod(&engine,[gate]{
        gate->entered.release();
        gate->release.tryAcquire(1,5000);
    },Qt::QueuedConnection),"local subscription worker hold queued");
    ScopeExit release{[gate]{gate->release.release();}};
    require(gate->entered.tryAcquire(1,3000),"local subscription worker held before device changes");
    QObject observer;
    bool selected=false;
    QObject::connect(&presenter,&GuiPresenter::workspace_subscription_requested,&observer,[&](bool& ready){
        if(ready && presenter.device_id()==presenter.local_device_id())selected=true;
    });
    presenter.select_device(QStringLiteral("history-rebind-peer"),QStringLiteral("127.0.0.1"),0);
    presenter.select_device(presenter.local_device_id(),{},0);
    require(wait_for([&]{return selected;}),"same GUI selection reconciled before the local worker could apply detach");
}
static void verify_cached_history_rebind(CoreApplication& app,const EndpointIdentity& endpoint) {
    auto& presenter=app.presenter();
    auto& client=presenter.client();
    const auto stamp=presenter.accepted_delivery();
    QObject observer;
    quint64 observed=0,occupancy=0;
    QObject::connect(&presenter,&GuiPresenter::numeric_history_snapshot_ready,&observer,[&](const auto& frame,quint64 ordinal,quint64 filled){
        if(frame.context && frame.context->endpoint==endpoint && frame.frame && stamp==frame.delivery && filled){
            observed=ordinal;occupancy=filled;
        }
    });
    presenter.set_observer_numeric_endpoints(&observer,{endpoint});
    require(wait_for([&]{return observed>0;}),"initial subscribed History arrived before switching");
    const auto expected=observed,filled=occupancy;
    observed=0;occupancy=0;
    reselect_while_worker_held(presenter,app.pipeline());
    require(&presenter.client()==&client,"return selected a new local engine");
    require(wait_for([&]{return observed>0;}) && observed==expected && occupancy==filled,
        "same-set local rebind did not rebootstrap the retained History without new PCM");
}
static void history_workflow(CoreApplication& app,const auto& probes) {
    const EndpointIdentity history{"main",7,pipeline::PortDirection::Output,0};
    presentation::NumericViewAdapter historyDisplay({1,{400,50,1048576,{true,32768}},{true,32768}});SpectrogramGraph surface;
    prepare_cold_history(app,history,historyDisplay,surface);
    std::uint64_t sequence=0;
    const auto feed=[&](const std::shared_ptr<Probe>& probe,int blocks){feed_workflow_pcm(app.pipeline(),probe,blocks,sequence);};
    full_history_workflow(app,history,historyDisplay,surface,feed,probes);
    verify_history_reset_recovery(app,probes[0],sequence);
    verify_cached_history_rebind(app,history);
    std::puts("full/rolling History, physical coordinates and renderer axis selectors PASS");
}
static void runtime_workflow(CoreApplication& app,SchemeEditorWidget* editor,auto& graph,const auto& probes,const auto& apply) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.runtime");
        const EndpointIdentity history{"main",7,pipeline::PortDirection::Output,0};
        presentation::NumericViewAdapter historyDisplay({1,{400,50,1048576,{true,32768}},{true,32768}});SpectrogramGraph surface;
        prepare_cold_history(app,history,historyDisplay,surface);
        std::uint64_t sequence=0,pcm=0,sourcePcm=0;
        // The preset can change dock visibility. Subscribe explicitly to both the
        // physical source and routed sink so delivery evidence is independent of it.
        app.presenter().set_editor_numeric_endpoints({{"main",1,pipeline::PortDirection::Output,0},{"main",9,pipeline::PortDirection::Input,0}});
        const auto observation=QObject::connect(&app.presenter(),&GuiPresenter::numeric_frame_ready,&app,[&](const DeliveredNumericFrame& frame){observe_workflow_pcm(frame,sourcePcm,pcm);
        });
        ScopeExit detachObservation{[&]{QObject::disconnect(observation);}};
        auto feed=[&](const std::shared_ptr<Probe>& probe,int blocks){feed_workflow_pcm(app.pipeline(),probe,blocks,sequence);};
        feed(probes[0],80);
        const bool presented=wait_for([&]{return pcm>0 && sourcePcm>0;});
        if(!presented)report_stalled_capture(app,"Loopback delivery");
        require(presented,"loopback source and routed PCM never delivered to presenter");
        DeliveredNumericFrame before;std::uint64_t ordinal=0,filled=0;
        require(desktop_frame_fixture::query_until_ready(app.pipeline(),history,before,&ordinal,&filled)==signal_contracts::Status::ok&&ordinal>=25,"loopback full graph History absent");
        std::array<float,50> first{};const auto initial=std::get<NumericView>(pipeline::frame_view(before.frame).payload);for(std::size_t band=0;band<50;++band)require(load_element(initial,{0,initial.actual[0]-filled,band},first[band])==signal_contracts::Status::ok,"old History row");before={};
        std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==9;})->enabled=false;require(editor->load_numeric_draft(pipeline::editor_graph(graph)),"compatible sink edit");apply();
        require(probes.size()==1&&probes[0]->stops==0,"compatible edit recreated capture resource");feed(probes[0],32);
        DeliveredNumericFrame after;std::uint64_t next=0,nextFilled=0;require(desktop_frame_fixture::query_until_ready(app.pipeline(),history,after,&next,&nextFilled)==signal_contracts::Status::ok&&next>ordinal,"compatible Apply reset or stalled History");
        const auto retained=std::get<NumericView>(pipeline::frame_view(after.frame).payload);for(std::size_t band=0;band<50;++band){float value=0;require(load_element(retained,{0,retained.actual[0]-nextFilled,band},value)==signal_contracts::Status::ok&&value==first[band],"compatible Apply overwrote earlier rows");}after={};
        source_replacement_workflow(app,editor,apply,probes);
        std::printf("actual preset/Apply/Run/Stop workflow PCM=%llu History=%llu->%llu capture resources retained; source replacement/error fences PASS\n",(unsigned long long)pcm,(unsigned long long)ordinal,(unsigned long long)next);}

static auto workflow_document(const domain::NumericProcessingGraph& graph) {
desktop::NumericDraftPresentation presentation;
        auto alternate=graph;
        std::get<domain::EndpointProcessingParameters>(alternate.nodes.front().parameters).values.push_back({"source",NumericLiteral{std::int64_t{1}}});
        const QJsonArray presets{QJsonObject{{"version",1},{"id","loopback"},{"name","Loopback"},{"graph",encode(graph)}},
            QJsonObject{{"version",1},{"id","alternate-capture"},{"name","Microphone fixture"},{"graph",encode(alternate)}}};
        presentation.application_settings={{"ui",QJsonObject{{"autosave_enabled",false},{"pipeline_auto_apply",false},{"pipeline_presets",presets},{"show_data_flow",true},{"show_raw_samples",true}}}};
        desktop::NumericProjectDocument document;const auto created=desktop::create_numeric_project(graph,presentation,document);
        if(!created)throw std::runtime_error((created.path+": "+created.error).toStdString());
return document;
}

static void send_preview_vector(CoreApplication& app,const std::shared_ptr<NumericDeliveryContext>& context,const DeliveryStamp& delivery,const NumericContract& contract,const FrameLimits& limits,BufferPool& p,BufferPool& m,std::uint64_t& sequence,float level,bool discontinuity,bool olderEpoch) {
    auto& presenter=app.presenter();
        std::array<float,256> values;values.fill(level);const PlaneLayout plane{0,{4,0}};
        FrameStamp stamp;stamp.sequence=++sequence;stamp.producer_epoch=700;stamp.generation=1;stamp.discontinuity=discontinuity;
        DeliveredNumericFrame frame;
        const auto frameDelivery=olderEpoch?DeliveryStamp{delivery.graph_revision,delivery.epoch-1}:delivery;
        require(retain_numeric_delivery(context,frameDelivery,{stamp,NumericView{&contract,std::as_bytes(std::span(values)),std::span(&plane,1),{values.size(),1}}},signal_contracts::Status::ok,limits,p,m,frame)==signal_contracts::Status::ok,"FIFO owning vector frame");
        emit presenter.numeric_frame_ready(frame);
}
void vector_delivery_queue(CoreApplication& app,MainWindow& window,const domain::NumericProcessingGraph& graph){
    gui_fixture::phase_trace::Scope trace("numeric_desktop.FIFO");
    WorkspaceDock* dock=nullptr;
    const auto widgets=QApplication::allWidgets();
    for(auto* widget:widgets)
        if(auto* candidate=qobject_cast<WorkspaceDock*>(widget);
           candidate && candidate->property("graphNode").isValid() && candidate->property("graphNode").toInt()==9)
            dock=candidate;
    require(dock,"FIFO current AudioLineView dock for node 9");
    require(dock->property("numericEndpoint").toMap().value("node").toInt()==9,
            "FIFO dock must observe the injected endpoint");
    auto* panel=qobject_cast<GraphPanel*>(dock->widget());require(panel&&panel->active_chart(),"FIFO actual 2D chart");
    auto* chart=panel->active_chart();
    window.setAttribute(Qt::WA_ShowWithoutActivating);window.setWindowFlag(Qt::WindowDoesNotAcceptFocus);window.show();
    dock->toggleView(true);dock->setAsCurrentTab();
    require(wait_for([&]{return chart->isVisible()&&dock->property("renderExposed").toBool();}),"FIFO chart exposure");
    auto* timer=window.findChild<QTimer*>("numericRenderTimer");require(timer,"FIFO GUI clock");const bool timerWasActive=timer->isActive();timer->stop();
    // Exercise the production presenter -> MainWindow path and its real timer
    // callback. Clock pulses are explicit so event-loop throughput is irrelevant.
    const auto clock=[&]{gui_fixture::phase_trace::Scope pulse("numeric_desktop.timer.timeout");require(QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection),"FIFO GUI clock pulse");};
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& n){return n.id==9;});
    require(node!=graph.nodes.end()&&!node->inputs.empty(),"FIFO vector input contract");
    auto context=std::make_shared<NumericDeliveryContext>();context->endpoint={graph.graph_id,9,pipeline::PortDirection::Input,node->inputs.front().id};context->contract=pipeline::own_session_contract(node->inputs.front().contract);
    const auto contract=std::get<NumericContract>(pipeline::contract_view(context->contract));
    require(contract.dtype==DType::Float32&&contract.shape.rank==Rank::Vector,"FIFO Float32 vector fixture");
    const FrameLimits limits{8,32768,262144,16384,256,8192};
    alignas(64) std::array<std::byte,65536> payload{},metadata{};
    std::array<BufferSlot,16> payloadSlots{},metadataSlots{};
    BufferPool p{payload,payloadSlots,4096},m{metadata,metadataSlots,4096};
    // Pools outlive every queue/adapter owner: finish with unavailable and a
    // GUI pulse before returning from this helper.
    auto& presenter=app.presenter();const auto snapshot=presenter.client().snapshot();const DeliveryStamp delivery{snapshot.graph_revision,snapshot.epoch};
    ScopeExit releaseOwners{[&]{
        gui_fixture::phase_trace::Scope cleanup("numeric_desktop.FIFO.cleanup");
        // Runs before the local pools are destroyed, also on a failed require.
        emit presenter.numeric_frame_ready({context,delivery,{},pipeline::SessionStatus::unavailable});
        QMetaObject::invokeMethod(timer,"timeout",Qt::DirectConnection);
        if(timerWasActive)timer->start();
    }};
    std::uint64_t sequence=0;
    const auto send=[&](float level,bool discontinuity=false,bool olderEpoch=false){
        send_preview_vector(app,context,delivery,contract,limits,p,m,sequence,level,discontinuity,olderEpoch);
    };
    vector_preview_cases(send,clock,chart,app,context,delivery);
}
}
static bool initial_workflow_ready(CoreApplication& app,const std::vector<std::shared_ptr<Probe>>& probes) {
    const auto count=probes.size();
    const auto snapshot=gui_fixture::phase_trace::snapshot(app);
    const bool ready=count==1 && snapshot.statuses.value("analyzer").state==State::Running &&
        snapshot.statuses.value("capture").state==State::Running && !app.presenter().graph_request_pending();
    if(gui_fixture::phase_trace::enabled.load(std::memory_order_relaxed)){
        std::fprintf(stderr,"APP_PROBES count=%zu ready=%d\n",count,int(ready));std::fflush(stderr);
    }
    return ready;
}
static void select_probe_capture_device(NumericEditorGraphModel& model) {
    model.set_capture_device_provider([calls=0](int kind,QString*) mutable {
        if(++calls<=3)std::fprintf(stderr,"Probe discovery kind=%d native_rate=%u native_lanes=%u\n",
            kind,unsigned(ProbeSampleRate),unsigned(ProbeChannels));
        return QJsonArray{QJsonObject{{"id","probe-capture"},{"name","Probe capture"},{"is_default",true},
            {"native_sample_rate",int(ProbeSampleRate)},{"native_channels",int(ProbeChannels)}}};
    });
}
static void bind_probe_capture_discovery(GuiPresenter& presenter,NumericEditorGraphModel& model,QObject& lifetime) {
    // CoreApplication refreshes the editor's device provider on this signal.
    // Reinstall the fixture after that binding, including the startup snapshot.
    QObject::connect(&presenter,&GuiPresenter::views_cleared,&lifetime,[&model]{select_probe_capture_device(model);});
    select_probe_capture_device(model);
}
static QJsonObject describe_workflow_source(const application::editor_graph::NumericProcessingGraph& graph) {
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& value){return value.id==1;});
    if(node==graph.nodes.end())return {};
    const auto outputs=application::editor_graph::data_outputs(*node);
    const auto contract=outputs.empty()?application::editor_numeric::DataContract{}:outputs.front().contract.view();
    const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract);
    return {{"kind",QString::fromStdString(node->kind)},{"capture_kind",numeric_editor::capture_source_kind(*node)},
        {"lanes",int(outputs.size())},{"rate",numeric?int(numeric->clock.sample_rate):0}};
}
static void report_probe_format(CoreApplication& app,const Probe& probe,const char* checkpoint) {
    const auto snapshot=app.presenter().client().snapshot();
    const auto capture=snapshot.statuses.value("capture");
    const auto& active=app.presenter().applied_numeric_graph();
    const auto* model=static_cast<const NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());
    const auto draft=QJsonDocument(describe_workflow_source(model->numeric_graph())).toJson(QJsonDocument::Compact);
    const auto applied=active?QJsonDocument(describe_workflow_source(*active)).toJson(QJsonDocument::Compact):QByteArray("null");
    std::fprintf(stderr,"Probe %s graph_revision=%llu capture=%d error=%s pending_apply=%d draft=%s applied=%s\n",
        checkpoint,static_cast<unsigned long long>(snapshot.graph_revision),int(capture.state),qPrintable(capture.error),
        int(app.presenter().graph_request_pending()),draft.constData(),applied.constData());
    std::fprintf(stderr,"Probe %s kind=%d requested=%dHz/%d negotiated=%uHz/%u starts=%d stops=%d\n",
        checkpoint,int(probe.kind),probe.settings.value("sample_rate").toInt(-1),probe.settings.value("channel_count").toInt(-1),
        unsigned(probe.negotiated.sample_rate),unsigned(probe.negotiated.delivered_channels),probe.starts,probe.stops);
}
static void require_probe_format(CoreApplication& app,const Probe& probe,const char* checkpoint) {
    report_probe_format(app,probe,checkpoint);
    const auto& format=probe.negotiated;
    require(probe.kind==AudioSourceKind::SystemOutput && format.sample_rate==ProbeSampleRate &&
        format.delivered_channels==ProbeChannels,"loopback provider must negotiate its declared 48 kHz mono format");
    const auto& graph=app.presenter().applied_numeric_graph();
    require(bool(graph),"loopback applied graph missing");
    const auto source=std::find_if(graph->nodes.begin(),graph->nodes.end(),[](const auto& node){return node.id==1 && node.kind=="AudioSource";});
    require(source!=graph->nodes.end(),"loopback applied source missing");
    const auto outputs=application::editor_graph::data_outputs(*source);
    require(outputs.size()==format.delivered_channels,"applied source and capture adapter disagree on channel count");
    const auto contract=outputs.front().contract.view();
    const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&contract);
    require(numeric && numeric->clock.sample_rate==format.sample_rate,"applied source and capture adapter disagree on sample rate");
}
static int desktop_workflow_instance(CoreApplication& app,std::vector<std::shared_ptr<Probe>>& probes,domain::NumericProcessingGraph& graph,bool historyOnly) {
    gui_fixture::phase_trace::Scope trace("numeric_desktop.instance");
        auto* model=dynamic_cast<NumericEditorGraphModel*>(app._ctx.data_flow_graph.get());require(model,"numeric workflow model");
        MainWindow* window=nullptr;const auto windows=QApplication::topLevelWidgets();for(auto* widget:windows)if(auto* candidate=qobject_cast<MainWindow*>(widget))window=candidate;
        require(window,"actual application window");auto* editor=window->findChild<SchemeEditorWidget*>();require(editor,"actual editor");
        auto* apply_button=window->findChild<QAbstractButton*>("applyPipeline");require(apply_button,"actual Apply button");
        QObject capture_discovery;
        bind_probe_capture_discovery(app.presenter(),*model,capture_discovery);
        // Match the saved draft to the injected capture adapter before the
        // composition root sends its queued startup Apply.
        require(editor->load_numeric_draft(pipeline::editor_graph(graph)),"load startup draft with probe capture format");
        const auto startup_ready=wait_for([&]{return initial_workflow_ready(app,probes);});
        if(!startup_ready && !probes.empty())report_probe_format(app,*probes.front(),"startup pending");
        require(startup_ready,"initial continuous graph");
        require_probe_format(app,*probes[0],"startup");
        if(historyOnly)window->hide();
        else vector_delivery_queue(app,*window,graph);
        const auto initial_revision=gui_fixture::phase_trace::snapshot(app).graph_revision;
        require(editor->load_preset("loopback"),"load canonical loopback preset");
        require(probes.size()==1&&gui_fixture::phase_trace::snapshot(app).graph_revision==initial_revision,"preset load changed working graph");
        QSignalSpy replies(&app.presenter(),&GuiPresenter::graph_apply_finished);
        auto apply=[&]{gui_fixture::phase_trace::Scope request("numeric_desktop.Apply");const auto previous=replies.size();request.mark("click BEGIN");apply_button->click();request.mark("click END");require(wait_for([&]{return replies.size()>previous;})&&replies.last()[1].toBool(),"actual Apply rejected");};
        apply();
        const auto capture_ready=wait_for([&]{return probes.size()==1&&gui_fixture::phase_trace::snapshot(app).statuses.value("capture").state==State::Running;});
        if(!capture_ready && !probes.empty())report_probe_format(app,*probes.back(),"preset pending");
        require(capture_ready,"Apply never reached capture");
        require_probe_format(app,*probes[0],"preset");
        if(historyOnly)history_workflow(app,probes);
        else runtime_workflow(app,editor,graph,probes,apply);
        return 0;
}
int main(int argc,char** argv){
    gui_fixture::phase_trace::Session diagnostic_session;
    if(!test_fixture::isolated_gui_platform())return 2;
    const bool historyOnly=argc==2 && QString::fromLocal8Bit(argv[1])==QStringLiteral("--history");
    if(argc!=1 && !historyOnly)return 2;
    try {
        QTemporaryDir temporary;require(temporary.isValid(),"isolated config directory");
        auto graph=numeric_default_graph();auto document=workflow_document(graph);
        const auto path=temporary.filePath("workflow.json");require(bool(desktop::save_numeric_project(document,path)),"isolated project save");
        auto path_bytes=path.toLocal8Bit();char executable[]="numeric_desktop_workflow_tests",option[]="--config";char* arguments[]{executable,option,path_bytes.data(),nullptr};int count=3;
        std::vector<std::shared_ptr<Probe>> probes;
        gui_fixture::phase_trace::Scope lifetime("numeric_desktop.CoreApplication");
        CoreApplication app(count,arguments,[&](AudioSourceKind kind){auto p=std::make_shared<Probe>();p->kind=kind;probes.push_back(p);return std::make_unique<Source>(p);});
        lifetime.mark("constructed");
        gui_fixture::phase_trace::BeforeApplicationExit before_exit{lifetime};
        return desktop_workflow_instance(app,probes,graph,historyOnly);
    }catch(const std::exception& error){std::fprintf(stderr,"desktop workflow FAIL: %s\n",error.what());return 1;}
}
