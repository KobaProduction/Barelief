// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../support/frame_access.h"
#include <application/editor_session.h>
#include <pipeline/graph_editor_access.h>
#include "editor_ui_test_fixture.h"
#include "isolated_gui_platform.h"
#include "rhythm_capture_fixture.h"
#include <core_app/core_application.h>
#include <QElapsedTimer>
#include <QEvent>
#include <core/telemetry.h>
#include <QThread>
#include <core_app/numeric_default_graph.h>
#include <core_app/numeric_essentia_adapted_graph.h>
#include <core_app/numeric_full_comparison.h>
#include <core_app/rhythm_comparison_view.h>
#include <core_app/graph_panel.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <control/numeric_desktop_host.h>
#include <desktop/numeric_project_document.h>
#include <barelief/classic_spectrogram_view.h>
#include <barelief/classic_spectrogram_colors.h>
#include <barelief/quick/quick_ui.h>
#include <barelief/quick/scene_host.h>
#include <barelief/render_preparation_policy.h>
#include <barelief/ui_text.h>
#include <QAction>
#include <QGraphicsView>
#include <QTreeWidget>
#include <QPlainTextEdit>
#include <QLabel>
#include <QPointer>
#include <QQuickItem>
#include <QScopedValueRollback>
#include <QSplitter>
#include <QWindow>
#include <DockAreaWidget.h>
#include <FloatingDockContainer.h>
#include <QImage>
#include <QPaintEvent>
#include <QPixmap>
#include <QHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRawFont>
#include <QDir>
#include <QTemporaryDir>
#include <QStatusBar>
#include <QtTest/QSignalSpy>
#include <QtNodes/DataFlowGraphicsScene>
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}

void verify_value_states() {
    using namespace signal_contracts;
    alignas(16) std::array<std::byte,1024> payload{},metadata{};
    std::array<BufferSlot,1> payload_slots{},metadata_slots{};
    BufferPool payload_pool(payload,payload_slots,1024),metadata_pool(metadata,metadata_slots,1024);
    const std::array<std::uint32_t,1> channels{0};
    NumericContract contract;contract.dtype=DType::Float64;contract.channel_order=channels;
    const std::array<PlaneLayout,1> planes{PlaneLayout{0,{8,8}}};
    double scalar=0;
    NumericView numeric{&contract,std::as_bytes(std::span(&scalar,1)),planes,{1,1}};
    DataFrameView input;input.payload=numeric;input.stamp.sequence=42;input.stamp.producer_epoch=9;
    pipeline::DeliveredNumericFrame delivery;delivery.status=pipeline::SessionStatus::ok;
    require(retain_frame(input,{1,32,1024,1024,128,128},payload_pool,metadata_pool,delivery.frame)==Status::ok,"Retain comparison scalar fixture");
    core_app::RhythmComparisonOutput output;output.semantic="bpm";output.unit="BPM";
    auto result=core_app::rhythm_comparison_value(delivery,output,123);
    require(result.status=="No result" && result.text=="0" && result.stamp.sequence==42,"Zero BPM must be no result with exact lineage");
    output.semantic="confidence";
    result=core_app::rhythm_comparison_value(delivery,output,124);
    require(result.status=="Available" && result.text=="0","Raw zero confidence is available and unnormalized");
    delivery.status=pipeline::SessionStatus::unavailable;
    result=core_app::rhythm_comparison_value(delivery,output,125);
    require(result.status=="Unavailable" && result.text.isEmpty() && result.preview.empty(),"Unavailable must discard stale scalar");
    delivery.status=pipeline::SessionStatus::malformed;
    require(core_app::rhythm_comparison_value(delivery,output,126).status=="Output error","Errors must remain distinct from no result");
    delivery.frame={};contract.shape={Rank::Vector,{Axis::Declared,Axis::None},{ExtentBounds{0,4},ExtentBounds{1,1}}};
    const std::array<double,4> empty_backing{};
    numeric.contract=&contract;numeric.actual={0,1};numeric.storage=std::as_bytes(std::span(empty_backing));input.payload=numeric;
    delivery.status=pipeline::SessionStatus::ok;
    require(retain_frame(input,{1,32,1024,1024,128,128},payload_pool,metadata_pool,delivery.frame)==Status::ok,"Retain empty event fixture");
    output.semantic="beats";
    require(core_app::rhythm_comparison_value(delivery,output,127).status=="Available empty","An available empty event list must remain distinct from no result and unavailable");
}
core_app::RhythmComparisonValue snapshot_result(std::uint64_t sequence,const QString& status) {
    core_app::RhythmComparisonValue result;result.status=status;result.text=status;result.received_ms=qint64(sequence);
    result.delivery={4,1};result.stamp.epoch=1;result.stamp.producer_epoch=2;result.stamp.generation=3;
    result.stamp.graph_revision=4;result.stamp.sequence=sequence;result.stamp.source_sequence=5;
    return result;
}
core_app::RhythmComparisonWindow snapshot_anchor(const core_app::RhythmComparisonValue& result,std::size_t frames) {
    auto stamp=result.stamp;stamp.timestamp_ticks=7200;
    return {stamp,result.delivery,1,2,2.1,frames};
}
void verify_snapshot_pairing() {
    using core_app::RhythmComparisonSnapshotPairing;
    const pipeline::EndpointIdentity anchor{"snapshot-fixture",2,pipeline::PortDirection::Output,0};
    const RhythmComparisonSnapshotPairing::Location location{0,0};
    RhythmComparisonSnapshotPairing pairing;pairing.add(location,anchor);
    auto first=snapshot_result(12,"Available");pairing.stage(location,first);
    require(!pairing.take(location),"An unpaired result must not replace the visible snapshot");
    pairing.observe(anchor,snapshot_anchor(first,10));auto published=pairing.take(location);
    require(published && published->window && published->stamp.timestamp_ticks!=published->window->stamp.timestamp_ticks,"Pairing must use full provenance while allowing different history-origin timestamps");
    auto between=snapshot_result(13,"Available empty");pairing.observe(anchor,snapshot_anchor(between,0));pairing.stage(location,between);
    require(!pairing.take(location) && published->stamp.sequence==12,"Between-refresh empty data must preserve the prior snapshot and freshness");
    auto empty=snapshot_result(24,"Available empty");pairing.stage(location,empty);pairing.observe(anchor,snapshot_anchor(empty,22));
    auto refreshed=pairing.take(location);
    require(refreshed && refreshed->status=="Available empty" && refreshed->window->frames==22 && pairing.unmatched(location)>0,"A genuinely empty refreshed result must publish its current paired geometry");
    auto mismatched=snapshot_result(36,"Available");pairing.stage(location,mismatched);mismatched.stamp.source_sequence=6;
    pairing.observe(anchor,snapshot_anchor(mismatched,30));require(!pairing.take(location),"Pairing must include source_sequence");
    pairing.clear();pairing.stage(location,first);
    require(!pairing.take(location),"Lifecycle clear must invalidate cached anchors even if provider counters are reused");
}
void verify_snapshot_source_fence() {
    using Fence=core_app::RhythmComparisonSourceFence;
    Fence fence;auto first=snapshot_result(12,"Available");first.stamp.discontinuity=true;
    require(fence.observe(first.stamp)==Fence::Event::Accept,"The first branch frame establishes the source identity");
    auto sibling=first;sibling.stamp.sequence=1;sibling.stamp.source_sequence=2;
    require(fence.observe(sibling.stamp)==Fence::Event::Accept,"An asynchronously delivered sibling must retain its own output sequence");
    auto next=snapshot_result(24,"Available");next.stamp.discontinuity=true;next.stamp.source_sequence=6;
    require(fence.observe(next.stamp)==Fence::Event::Accept,"A delivery gap on one route must preserve other methods");
    require(fence.observe(first.stamp)==Fence::Event::Accept,"A late sibling marker within this source epoch must reach its own route");
    next.stamp.producer_epoch=4;require(fence.observe(next.stamp)==Fence::Event::Reset,"New producer epoch must reset pending windows");
    require(fence.observe(first.stamp)==Fence::Event::Stale,"Old source epochs must not republish after reset");
    require(fence.observe(next.stamp)==Fence::Event::Accept,"Other outputs in the new source epoch must not reset it again");
    fence.clear();require(fence.observe(next.stamp)==Fence::Event::Accept,"Explicit lifecycle clear must discard cached source markers");
}
void verify_snapshot_pair_ordering() {
    core_app::RhythmComparisonSnapshotPairing pairing;
    const pipeline::EndpointIdentity anchor{"snapshot-order",2,pipeline::PortDirection::Output,0};
    const core_app::RhythmComparisonSnapshotPairing::Location location{0,0};pairing.add(location,anchor);
    auto first=snapshot_result(12,"Available");pairing.observe(anchor,snapshot_anchor(first,10));pairing.stage(location,first);
    require(bool(pairing.take(location)),"Anchor-first delivery must accept the later matching result");
    auto lost=snapshot_result(24,"Available");pairing.stage(location,lost);
    require(!pairing.take(location),"A coalesced-away anchor must leave the prior visible result intact");
    auto latest=snapshot_result(36,"Available");pairing.stage(location,latest);pairing.observe(anchor,snapshot_anchor(latest,30));
    auto published=pairing.take(location);
    require(published && published->stamp.sequence==36 && pairing.unmatched(location)>0,"A later complete pair must recover without fabricating the missed window");
    pairing.observe(anchor,snapshot_anchor(first,10));pairing.stage(location,first);
    require(!pairing.take(location) && published->stamp.sequence==36,"Late older anchor/result deliveries must not republish a stale window");
}

void verify_catalog_rows(core_app::RhythmComparisonView& view,const full_comparison::Composition& catalog) {
    auto* tree=view.findChild<QTreeWidget*>("rhythmComparisonMethods");
    require(tree && std::size_t(tree->topLevelItemCount())==catalog.methods.size(),"Every FullComparison method must have a persistent row");
    for(std::size_t i=0;i<catalog.methods.size();++i) {
        auto* row=tree->topLevelItem(int(i));const auto& method=catalog.methods[i];
        require(row->text(0)==QString::fromStdString(method.family),"Method family differs from shared catalog");
        require(std::size_t(row->childCount())==method.outputs.size(),"Every method output needs its own status/details row");
    }
    require(view.method_count()==catalog.methods.size(),"View catalog lost methods");
}
void verify_selected_editor_profile(CoreApplication& app) {
    const auto graph=full_comparison::make().graph.finish();
    const auto registry=app.presenter().state().delegate_model_registry;
    QString error;
    auto* current=dynamic_cast<NumericEditorGraphModel*>(app.presenter().state().data_flow_graph.get());
    require(current && current->admission_limits(),"Selected engine admission profile missing");
    NumericEditorGraphModel selected(registry);selected.set_admission_limits(current->admission_limits());
    require(selected.set_numeric_graph(pipeline::editor_graph(graph),&error),qPrintable("Selected profile import: "+error));
    application::editor_graph::NumericProcessingGraph exported;
    require(selected.export_numeric_graph(exported,&error),qPrintable("Selected profile export: "+error));
    require(exported.nodes.size()==graph.nodes.size() && exported.edges.size()==graph.edges.size(),"Editor profile propagation must retain the complete composition");
}
void report_apply_timeout(CoreApplication& app,MainWindow& window) {
    const auto snapshot=app.presenter().client().snapshot();
    std::fprintf(stderr,"FullComparison timeout: pending=%d epoch=%llu graph_revision=%llu apply_status='%s' status_bar='%s'\n",
        app.presenter().graph_request_pending(),static_cast<unsigned long long>(snapshot.epoch),static_cast<unsigned long long>(snapshot.graph_revision),
        qPrintable(app.presenter().apply_status()),qPrintable(window.statusBar()->currentMessage()));
}
QStringList pending_methods(core_app::RhythmComparisonView& view) {
    QStringList pending;auto* tree=view.findChild<QTreeWidget*>("rhythmComparisonMethods");
    for(std::size_t i=0;i<view.method_count();++i)
        if(!view.method_received(i))pending.push_back(tree->topLevelItem(int(i))->text(1));
    return pending;
}
void report_pending_stage_counts(const core_app::RhythmComparisonView& view,const full_comparison::Composition& catalog,
                                 const pipeline::NumericEngine& engine) {
    std::set<domain::NodeId> pending;
    for(std::size_t i=0;i<catalog.methods.size();++i){
        if(view.method_received(i))continue;
        for(const auto& output:catalog.methods[i].outputs)
            for(const auto port:{output.port,output.gate,output.snapshot})if(port.node>=0)pending.insert(port.node);
    }
    const auto stages=engine.snapshot().diagnostics.value("node_stats").toArray();
    for(const auto& value:stages){
        const auto stage=value.toObject();
        if(!pending.contains(stage.value("node").toInt(-1)))continue;
        std::fprintf(stderr,"FULL_COMPARISON_MISSING_STAGE %s\n",QJsonDocument(stage).toJson(QJsonDocument::Compact).constData());
    }
}
std::size_t method_receipts(const core_app::RhythmComparisonView& view) {
    std::size_t count=0;
    for(std::size_t i=0;i<view.method_count();++i)count+=view.method_received(i);
    return count;
}
std::set<domain::NodeId> receipt_stages(const full_comparison::Composition& catalog) {
    std::set<domain::NodeId> nodes{catalog.analysis_frame.node};
    for(const auto& method:catalog.methods)for(const auto& output:method.outputs)nodes.insert(output.port.node);
    return nodes;
}
std::uint64_t produced_at(const pipeline::NumericEngine& engine,const std::set<domain::NodeId>& nodes) {
    std::uint64_t result=0;
    const auto stages=engine.snapshot().diagnostics.value("node_stats").toArray();
    for(const auto value:stages){
        const auto stage=value.toObject();
        if(nodes.contains(stage.value("node").toInt()))result+=rhythm_capture_fixture::counter(stage,"produced");
    }
    return result;
}
bool packet_delivered(const pipeline::NumericEngine& engine,std::uint64_t target) {
    const auto scheduler=engine.scheduler_diagnostics();
    if(rhythm_capture_fixture::counter(scheduler,"pcm_settled_packets")!=target ||
       rhythm_capture_fixture::counter(scheduler,"pcm_pending_packets"))return false;
    const auto queues=engine.snapshot().diagnostics.value("queues").toObject();
    return !rhythm_capture_fixture::counter(queues,"preview_frames") &&
           !rhythm_capture_fixture::counter(queues,"preview_rows");
}
void trace_processing_rate(const pipeline::NumericEngine& engine,unsigned packet) {
    if(qEnvironmentVariableIntValue("BARELIEF_APP_GUI_DIAGNOSTICS")!=1)return;
    const auto info=engine.snapshot().diagnostics;
    const auto scheduler=engine.scheduler_diagnostics();
    std::fprintf(stderr,"FULL_COMPARISON_RATE packet=%u measured=%d hz=%.1f node=%d basis=%s interval=%.3f pcm_dropped=%llu\n",
        packet,int(info.value("processing_measured").toBool()),info.value("processing_hz").toDouble(),
        info.value("processing_rate_node").toInt(-1),qPrintable(info.value("processing_rate_basis").toString()),
        info.value("measurement_seconds").toDouble(),
        static_cast<unsigned long long>(rhythm_capture_fixture::counter(scheduler,"pcm_dropped_samples")));
}
void feed_comparison_packets(const pipeline::NumericEngine& engine,const rhythm_capture_fixture::PacketBudget& budget,
                             std::uint64_t settled,unsigned packets) {
    for(unsigned index=1;index<=packets;++index) {
        budget->store(1);
        const bool delivered=editor_ui_test_fixture::wait_until([&]{return !budget->load() && packet_delivered(engine,settled+index);},10000);
        budget->store(0);
        require(delivered,"Each finite PCM packet must settle and its GUI previews must drain");
        trace_processing_rate(engine,index);
        QCoreApplication::processEvents();
    }
}
struct MethodDeliveryTrace {
    struct Receipt {std::size_t count=0,owning=0;std::uint64_t sequence=0;int status=0;};
    std::map<std::pair<int,unsigned>,Receipt> receipts;
    QObject lifetime;
    explicit MethodDeliveryTrace(const GuiPresenter& presenter) {
        if(qEnvironmentVariableIntValue("BARELIEF_APP_GUI_DIAGNOSTICS")!=1)return;
        QObject::connect(&presenter,&GuiPresenter::numeric_frame_ready,&lifetime,[this](const auto& frame){observe(frame);});
    }
    void observe(const pipeline::DeliveredNumericFrame& frame) {
        if(!frame.context)return;
        auto& receipt=receipts[{frame.context->endpoint.node,frame.context->endpoint.port}];
        ++receipt.count;receipt.status=int(frame.status);
        if(frame.frame){++receipt.owning;receipt.sequence=frame.frame.stamp().sequence;}
    }
    void report(const core_app::RhythmComparisonView& view,const full_comparison::Composition& catalog) const {
        for(std::size_t i=0;i<catalog.methods.size();++i) {
            if(view.method_received(i))continue;
            for(const auto& output:catalog.methods[i].outputs) {
                const auto found=receipts.find({output.port.node,output.port.port});
                const auto stats=found==receipts.end()?Receipt{}:found->second;
                std::fprintf(stderr,"FULL_COMPARISON_MISSING_DELIVERY node=%d port=%u offered=%zu owning=%zu sequence=%llu status=%d\n",
                    output.port.node,unsigned(output.port.port),stats.count,stats.owning,
                    static_cast<unsigned long long>(stats.sequence),stats.status);
            }
        }
    }
};
void verify_method_receipts(core_app::RhythmComparisonView& view,const pipeline::NumericEngine& engine,
                            const full_comparison::Composition& catalog,const rhythm_capture_fixture::PacketBudget& budget,
                            const GuiPresenter& presenter) {
    // At 36 kHz, frames 12 and 24 need 10696 and 17896 analysis samples.
    // The C13 worker receipt covers the second refresh at native packet 7
    // (28672 samples), including native packet rounding and Speex startup.
    constexpr unsigned warmup_packets=7;
    const MethodDeliveryTrace delivery_trace(presenter);
    const auto nodes=receipt_stages(catalog);
    auto settled=rhythm_capture_fixture::counter(engine.scheduler_diagnostics(),"pcm_settled_packets");
    const auto expected=settled+warmup_packets;
    auto received=method_receipts(view);auto produced=produced_at(engine,nodes);
    bool complete=false;
    QElapsedTimer progress,sampling;progress.start();sampling.start();
    bool gui_turn=false;
    QTimer event_probe;event_probe.setSingleShot(true);
    QObject::connect(&event_probe,&QTimer::timeout,&view,[&]{gui_turn=true;});
    event_probe.start(0);
    feed_comparison_packets(engine,budget,settled,warmup_packets);
    require(gui_turn,"FullComparison must process GUI events while receiving PCM");
    progress.restart();
    // C15's roughly 0.7-second worker scenarios averaged 23 seconds with
    // startup. This finite CPU phase uses progress and a separate watchdog.
    editor_ui_test_fixture::wait_until([&]{
        const auto scheduler=engine.scheduler_diagnostics();
        const auto pcm=rhythm_capture_fixture::counter(scheduler,"pcm_settled_packets");
        const auto methods=method_receipts(view);
        if(pcm>settled || methods>received){settled=pcm;received=methods;progress.restart();}
        if(sampling.elapsed()>=100){
            const auto total=produced_at(engine,nodes);sampling.restart();
            if(total>produced){produced=total;progress.restart();}
        }
        complete=methods==view.method_count() && pcm==expected && !budget->load() &&
            !rhythm_capture_fixture::counter(scheduler,"pcm_pending_packets");
        return complete || progress.elapsed()>=15000 || rhythm_capture_fixture::counter(scheduler,"failed") ||
            rhythm_capture_fixture::counter(scheduler,"pcm_dropped_samples");
    },60000);
    budget->store(0);
    if(!complete)std::fprintf(stderr,"Methods without actual GUI output receipt: %s\n",qPrintable(pending_methods(view).join(", ")));
    if(!complete){
        std::fprintf(stderr,"Finite PCM phase settled=%llu expected=%llu stage_outputs=%llu no_progress_ms=%lld\n",
            static_cast<unsigned long long>(settled),static_cast<unsigned long long>(expected),
            static_cast<unsigned long long>(produced),static_cast<long long>(progress.elapsed()));
        rhythm_capture_fixture::report_delivery(engine);
        report_pending_stage_counts(view,catalog,engine);
        delivery_trace.report(view,catalog);
    }
    require(complete,"Every catalog method must receive an actual output/status publication");
    const auto scheduler=engine.scheduler_diagnostics();
    require(!rhythm_capture_fixture::counter(scheduler,"pcm_dropped_samples") && !rhythm_capture_fixture::counter(scheduler,"failed"),
        "Paced GUI acceptance receives a continuous real PCM prefix and no failed work");
}

void render_theme(core_app::RhythmComparisonView& view,const QString& theme,const QString& directory) {
    const auto font=QRawFont::fromFont(view.font());
    require(font.isValid() && font.supportsCharacter('B') && font.supportsCharacter(U'\u0414'),"Actual offscreen renderer requires readable Latin and Cyrillic font glyphs");
    require(ui::Theme::instance().set(theme),"Set central theme");QCoreApplication::processEvents();
    require(editor_ui_test_fixture::wait_until([&]{return view.observer_received();},10000),"Render requires an actual512x96 UInt8 compact observer delivery with producer lineage");
    auto* tree=view.findChild<QTreeWidget*>("rhythmComparisonMethods");tree->expandItem(tree->topLevelItem(0));
    if(tree->topLevelItem(0)->childCount())tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    QImage image(view.size()*view.devicePixelRatioF(),QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(view.devicePixelRatioF());image.fill(Qt::transparent);view.render(&image);
    require(!image.isNull() && image.pixelColor(2,2).alpha()>0,"Actual offscreen render must paint the comparison view");
    require(tree->palette().color(QPalette::Base)==view.palette().color(QPalette::Base),"Standard comparison controls must inherit central theme");
    if(!directory.isEmpty())require(image.save(QDir(directory).filePath("full-comparison-"+theme+".png")),"Save comparison renderer image");
}

class SwitchTrace {
    QElapsedTimer clock_;
    QTimer pulse_;
    qint64 last_turn_=0,max_gap_=0;
public:
    SwitchTrace() {
        if(qEnvironmentVariableIntValue("BARELIEF_APP_GUI_DIAGNOSTICS")!=1)return;
        clock_.start();
        pulse_.setTimerType(Qt::PreciseTimer);
        QObject::connect(&pulse_,&QTimer::timeout,&pulse_,[this]{
            const auto now=clock_.elapsed();
            max_gap_=std::max(max_gap_,now-last_turn_);
            last_turn_=now;
        });
        pulse_.start(20);
    }
    bool enabled() const {return clock_.isValid();}
    void mark(const char* phase) const {
        if(enabled())std::fprintf(stderr,"FULL_COMPARISON_SWITCH phase=%s elapsed_ms=%lld max_gui_gap_ms=%lld\n",
            phase,static_cast<long long>(clock_.elapsed()),static_cast<long long>(max_gap_));
    }
};
QtNodes::DataFlowGraphicsScene* comparison_editor_scene(MainWindow& window) {
    auto* scene=window.findChild<QtNodes::DataFlowGraphicsScene*>();
    require(scene,"Comparison editor scene missing");
    return scene;
}
void verify_materialized_canvas(QtNodes::DataFlowGraphicsScene& scene) {
    auto& graph=static_cast<QtNodes::DataFlowGraphModel&>(scene.graphModel());
    for(auto id:graph.allNodeIds()){
        require(scene.nodeGraphicsObject(id),"Every imported node must get a canvas item");
        for(const auto edge:graph.allConnectionIds(id))if(edge.outNodeId==id)
            require(scene.connectionGraphicsObject(edge),"Every imported connection must get a canvas item");
    }
}
void verify_desktop_acf_padding(const GuiPresenter& presenter) {
    const auto& graph=presenter.applied_numeric_graph();
    require(bool(graph),"Applied graph is required to verify desktop ACF settings");
    const auto id=librosa_rhythm::endpoints().acf.node;
    const auto node=std::find_if(graph->nodes.begin(),graph->nodes.end(),[id](const auto& entry){return entry.id==id;});
    require(node!=graph->nodes.end(),"Desktop Librosa autocorrelation node missing");
    const auto* transform=std::get_if<application::editor_graph::TransformProcessingParameters>(&node->parameters);
    require(transform,"Desktop Librosa autocorrelation parameters missing");
    const auto padding=std::find_if(transform->values.begin(),transform->values.end(),[](const auto& parameter){return parameter.key=="acf_fft_length";});
    require(padding!=transform->values.end(),"Desktop preset must store its linear ACF padding");
    const auto* mode=std::get_if<application::editor_numeric::NumericLiteral>(&padding->value);
    require(mode && std::visit([](auto value){return value==0;},*mode),
        "Desktop preset must explicitly use power-of-two padding for linear ACF");
}
bool graph_tab_above_editor(MainWindow& window,const WorkspaceDock& dock) {
    const auto* flow=window.workspaceDock("dataFlowDock");
    const auto* anchor=window.workspaceDock("spectrogramDock");
    if(!flow || !anchor || !dock.sharesHost(flow) || dock.isFloating() || flow->isFloating())return false;
    const auto* graph_area=dock.dockAreaWidget();
    const auto* editor_area=flow->dockAreaWidget();
    if(!graph_area || !editor_area || graph_area!=anchor->dockAreaWidget())return false;
    const auto* split=qobject_cast<const QSplitter*>(editor_area->parentWidget());
    return split && split->orientation()==Qt::Vertical && split->count()==2 &&
        split->widget(0)==graph_area && split->widget(1)==editor_area;
}
core_app::RhythmComparisonView* activate_comparison(CoreApplication& app,MainWindow& window) {
    window.show();
    require(editor_ui_test_fixture::wait_until([&]{return app.presenter().client().snapshot().graph_revision>0 && !app.presenter().graph_request_pending();},10000),"Startup ready");
    auto* action=window.findChild<QAction*>("example-full-comparison");require(action && action->isEnabled(),"FullComparison menu action missing");
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    auto* engine=host.local_engine();
    require(engine,"FullComparison requires a local engine");
    const bool tracing=qEnvironmentVariableIntValue("BARELIEF_APP_GUI_DIAGNOSTICS")==1;
    if(tracing)require(editor_ui_test_fixture::wait_until([&]{
        return rhythm_capture_fixture::counter(engine->scheduler_diagnostics(),"terminal")>0;
    },10000),"Startup generator must process before measuring preset switch");
    QSignalSpy applied(&app.presenter(),&GuiPresenter::graph_apply_finished);
    SwitchTrace trace;
    auto* scene=comparison_editor_scene(window);
    bool gui_turn_during_canvas=false;
    QTimer canvas_probe;
    QObject::connect(&canvas_probe,&QTimer::timeout,&window,[&]{
        const auto nodes=scene->graphModel().allNodeIds();
        gui_turn_during_canvas=nodes.contains(10002) &&
            std::any_of(nodes.begin(),nodes.end(),[scene](auto id){return !scene->nodeGraphicsObject(id);});
        if(gui_turn_during_canvas)canvas_probe.stop();
    });
    canvas_probe.start(1);
    action->trigger();
    trace.mark("menu_handler_returned");
    const bool completed=editor_ui_test_fixture::wait_until([&]{return !applied.isEmpty();},20000);
    trace.mark("applied");
    if(!completed)report_apply_timeout(app,window);
    require(completed,"FullComparison Apply must finish");
    require(gui_turn_during_canvas,"The GUI must service an event while the new graph still lacks canvas objects");
    if(!applied.last()[1].toBool())std::fprintf(stderr,"FullComparison rejected: %s\n",qPrintable(applied.last()[2].toString()));
    require(applied.last()[1].toBool(),"FullComparison graph must prepare in GUI profile");
    verify_desktop_acf_padding(app.presenter());
    require(host.local_engine()==engine,"Comparison must reuse the existing processing engine");
    auto* dock=window.workspaceDock("fullComparisonDock");
    auto* flow=window.workspaceDock("dataFlowDock");
    require(dock && graph_tab_above_editor(window,*dock),
        "FullComparison must be a graph tab above Data Flow");
    auto* view=dynamic_cast<core_app::RhythmComparisonView*>(dock->widget());
    require(view && view->isVisible() && !view->isWindow(),"Embedded FullComparison view missing");
    const auto* model=app._ctx.data_flow_graph.get();
    const bool layout_ready=editor_ui_test_fixture::wait_until([&]{return scene->nodeGraphicsObject(10002) &&
        model->nodeData(10002,QtNodes::NodeRole::Position).toPointF()!=QPointF{};},12000);
    if(!layout_ready)std::fprintf(stderr,"Canvas probe: items=%lld node=%d visible=%d\n",
        static_cast<long long>(scene->items().size()),int(scene->nodeGraphicsObject(10002)!=nullptr),int(flow->widget()->isVisible()));
    require(layout_ready,"FullComparison editor layout must settle before finite PCM");
    trace.mark("editor_layout_ready");
    verify_materialized_canvas(*scene);
    return view;
}

void verify_busy_preset_actions(CoreApplication& app,MainWindow& window) {
    auto& presenter=app.presenter();
    require(editor_ui_test_fixture::wait_until([&]{
        return presenter.client().snapshot().graph_revision>0 && !presenter.graph_request_pending();
    },10000),"Startup must settle before requesting an overlapping preset");
    presenter.apply_pipeline_graph({});
    require(presenter.graph_request_pending(),"A real Apply request must be pending before triggering a preset");
    auto* status=window.statusBar();
    for(const auto* name:{"example-compact-spectrogram","example-full-comparison"}){
        auto* action=window.findChild<QAction*>(name);
        require(action && action->isEnabled(),"Preset menu action must be available during Apply");
        status->clearMessage();
        action->trigger();
        require(status->currentMessage()==ui::text("Wait for the current scheme update"),
            "A preset triggered during Apply must report why it could not start");
        require(presenter.graph_request_pending(),"Preset feedback must leave the current Apply pending");
    }
    status->clearMessage();
}

WorkspaceDock* compact_graph_tab(MainWindow& window) {
    const auto docks=window.workspaceDocks();
    const auto chart=std::ranges::find_if(docks,[](const auto* dock){
        return dock->property("graphNode").toInt()==8 &&
            dock->property("graphKind").toString()=="CompactSpectrogramView";
    });
    return chart==docks.end()?nullptr:*chart;
}
void verify_compact_primary_tab(const WorkspaceDock& compact) {
    const auto* area=compact.dockAreaWidget();
    require(area && area->currentDockWidget()==&compact,"The built-in Compact preset must select node 8 as its graph tab");
    const auto peers=area->dockWidgets();
    for(const int node:{9,12})require(std::ranges::any_of(peers,[node](const auto* dock){
        return !dock->isClosed() && dock->property("graphNode").toInt()==node;
    }),"The built-in Compact preset must leave its Surface and Classic graph tabs open");
}
void verify_compact_retry(CoreApplication& app,MainWindow& window) {
    auto& presenter=app.presenter();
    require(!presenter.graph_request_pending(),"Earlier Apply must finish before retrying Compact");
    const auto revision=presenter.client().snapshot().graph_revision;
    auto* action=window.findChild<QAction*>("example-compact-spectrogram");
    require(action && action->isEnabled(),"Compact spectrogram menu action must allow a retry");
    QSignalSpy applied(&presenter,&GuiPresenter::graph_apply_finished);
    action->trigger();
    require(editor_ui_test_fixture::wait_until([&]{
        return !applied.isEmpty() && !presenter.graph_request_pending();
    },12000),"Compact retry must complete after Apply is no longer pending");
    require(applied.size()==1 && applied.first()[1].toBool(),"Compact retry must be accepted exactly once");
    const auto snapshot=presenter.client().snapshot();
    const auto graph=pipeline::read_editor_graph(snapshot.processing);
    require(snapshot.graph_revision>revision && graph && std::ranges::any_of(graph->nodes,[](const auto& node){
        return node.id==8 && node.kind=="CompactSpectrogramView";
    }),"Compact retry must install the Compact view in the active scheme");
    auto* compact=compact_graph_tab(window);
    require(compact && graph_tab_above_editor(window,*compact),"Compact must open above Data Flow after the retry");
    verify_compact_primary_tab(*compact);
}

core_app::RhythmComparisonView* activate_comparison_from_floating(CoreApplication& app,MainWindow& window) {
    window.show();
    auto* flow=window.workspaceDock("dataFlowDock");
    auto* chart=compact_graph_tab(window);
    require(flow && chart && !chart->isClosed() && graph_tab_above_editor(window,*chart),
        "Startup Compact chart must be a graph tab before manually detaching");
    chart->setFloating(true);
    flow->setFloating(true);
    const QPointer<ads::CFloatingDockContainer> chart_host=chart->floatingDockContainer(),flow_host=flow->floatingDockContainer();
    require(chart->isFloating() && flow->isFloating() && chart_host && flow_host && chart_host!=flow_host,
        "Compact chart and Data Flow must start the preset switch in separate floating hosts");
    QObject observation;
    bool new_float=false;
    QObject::connect(window.workspace(),&ads::CDockManager::floatingWidgetCreated,&observation,
        [&new_float](ads::CFloatingDockContainer*){new_float=true;});
    auto* view=activate_comparison(app,window);
    require(editor_ui_test_fixture::wait_until([&]{
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        return chart_host.isNull() && flow_host.isNull();
    }),
        "FullComparison must retire both previous floating hosts");
    auto* target=window.workspaceDock("fullComparisonDock");
    require(!new_float && target && !target->isClosed() && graph_tab_above_editor(window,*target),
        "FullComparison must open once as a main graph tab without creating a floating host");
    return view;
}

domain::NodeId verify_live_view(CoreApplication& app,const rhythm_capture_fixture::PacketBudget& budget) {
    auto* window=editor_ui_test_fixture::main_window(require);
    verify_busy_preset_actions(app,*window);
    auto* view=activate_comparison_from_floating(app,*window);
    const auto catalog=full_comparison::make();verify_catalog_rows(*view,catalog);
    auto* tree=view->findChild<QTreeWidget*>("rhythmComparisonMethods");
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    require(host.local_engine(),"FullComparison requires the local processing engine");
    verify_method_receipts(*view,*host.local_engine(),catalog,budget,app.presenter());
    require(editor_ui_test_fixture::wait_until([&]{return view->observer_received();},10000),"Compact observer must receive a real512-row-capacity96-columnUInt8 history row");
    std::printf("GUI catalog receipts: methods=%zu comparison_demand=%zu compact_observer=512x96/UInt8 actual_row\n",view->method_count(),view->demanded_endpoint_count());
    const auto directory=qEnvironmentVariable("BARELIEF_COMPARISON_RENDER_DIR");
    if(!directory.isEmpty())require(QDir().mkpath(directory),"Create isolated renderer evidence directory");
    for(const auto& theme:{QStringLiteral("light"),QStringLiteral("dark")})render_theme(*view,theme,directory);
    const auto rows=tree->topLevelItemCount();view->hide();QCoreApplication::processEvents();view->show();
    require(tree->topLevelItemCount()==rows,"Visibility must preserve every method row");
    view->clear_values();verify_catalog_rows(*view,catalog);window->workspaceDock("fullComparisonDock")->toggleView(false);
    return catalog.analysis_frame.node;
}
}

static void hidden_gui_keeps_computing(CoreApplication& app,domain::NodeId marker,const rhythm_capture_fixture::PacketBudget& budget) {
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    auto* window=editor_ui_test_fixture::main_window(require);auto* engine=host.local_engine();
    const auto revision=host.snapshot().graph_revision;
    window->hide();QCoreApplication::processEvents();
    const auto initial=engine->scheduler_diagnostics();
    const auto before=rhythm_capture_fixture::counter(initial,"terminal");
    const auto pcm_before=rhythm_capture_fixture::counter(initial,"pcm_settled_packets");
    const std::set markers{marker};const auto frames_before=produced_at(*engine,markers);
    QElapsedTimer deadline;deadline.start();
    budget->store(1);
    const auto progressed=[&](const QJsonObject& diagnostics){return rhythm_capture_fixture::counter(diagnostics,"terminal")>before &&
        rhythm_capture_fixture::counter(diagnostics,"pcm_settled_packets")>pcm_before && produced_at(*engine,markers)>frames_before;};
    while(!progressed(engine->scheduler_diagnostics()) && deadline.elapsed()<10000)QThread::msleep(5);
    const auto final=engine->scheduler_diagnostics();const auto after=rhythm_capture_fixture::counter(final,"terminal");
    budget->store(0);
    if(!progressed(final))rhythm_capture_fixture::report_delivery(*engine);
    require(progressed(final) && !rhythm_capture_fixture::counter(final,"pcm_dropped_samples") && engine->snapshot().graph_revision==revision,
        "hidden and paused GUI cannot stop actual PCM or committed graph processing");
    std::printf("HIDDEN_GUI_DSP terminal_before=%llu terminal_after=%llu gui_event_turns=0 compute_workers=%u\n",static_cast<unsigned long long>(before),static_cast<unsigned long long>(after),host.snapshot().compute_workers);
    window->show();
}
namespace {
constexpr int compact_view_node=11008;

void write_streaming_project(const QString& path,bool open_compact_chart=false) {
    desktop::NumericDraftPresentation presentation;
    const int workers=qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_WORKERS");
    QJsonObject ui{{"autosave_enabled",false},{"show_data_flow",true},{"show_spectrogram",true}};
    if(workers>=1 && workers<=16)ui.insert("compute_workers",workers);
    const auto graph=numeric_compact_spectrogram_graph();
    if(open_compact_chart){
        const auto id=QString::fromStdString(graph.graph_id);
        const auto key=QString::fromLatin1(QJsonDocument(QJsonArray{"local",id,8}).toJson(QJsonDocument::Compact).toHex());
        const QJsonObject view{{"device","local"},{"graph",id},{"node",8},{"kind","CompactSpectrogramView"},{"open",true}};
        ui["graph_views"]=QJsonObject{{key,view}};
    }
    presentation.application_settings={{"ui",ui}};
    desktop::NumericProjectDocument project;
    require(bool(desktop::create_numeric_project(graph,presentation,project)),"Create initial live capture project");
    require(bool(desktop::save_numeric_project(project,path)),"Write initial live capture project");
}
void report_stream_pressure(const char* phase,const QJsonObject& scheduler) {
    using rhythm_capture_fixture::counter;
    const auto history=scheduler.value("history_read_pin").toObject();
    std::printf("FULL_COMPARISON_STREAM_PRESSURE phase=%s history_pins=%llu history_pin_ms=%.3f history_pin_max_ms=%.3f "
                "ready=%llu route_waiters=%llu not_accepted=%llu dispatch_passes=%llu\n",
        phase,static_cast<unsigned long long>(counter(history,"count")),double(counter(history,"total_ns"))/1e6,
        double(counter(history,"max_ns"))/1e6,static_cast<unsigned long long>(counter(scheduler,"ready")),
        static_cast<unsigned long long>(counter(scheduler,"waiting_result_routes")),
        static_cast<unsigned long long>(counter(scheduler,"not_accepted")),
        static_cast<unsigned long long>(counter(scheduler,"dispatcher_passes")));
}
void report_stream_input(const char* phase,const rhythm_capture_fixture::StreamProgress& input,const QJsonObject& info) {
    const auto queues=QJsonDocument(info.value("pcm_packet_queues").toArray()).toJson(QJsonDocument::Compact);
    std::printf("FULL_COMPARISON_STREAM_INPUT phase=%s late_callbacks=%llu long_callbacks=%llu max_callback_ms=%.3f packet_queues=%s\n",
        phase,static_cast<unsigned long long>(input.late_callbacks.load()),
        static_cast<unsigned long long>(input.long_callbacks.load()),double(input.max_callback_ns.load())/1e6,queues.constData());
}
bool report_stream_sample(const pipeline::NumericEngine& engine,const char* phase,const rhythm_capture_fixture::StreamProgress& input) {
    using rhythm_capture_fixture::counter;
    const auto state=engine.snapshot();const auto scheduler=engine.scheduler_diagnostics();
    const auto& info=state.diagnostics;
    const bool measured=info.value("processing_measured").toBool();
    const auto previous=info.value("processing_last_measurement").toObject();
    const auto window=info.value("processing_rate_window").toObject();
    std::printf("FULL_COMPARISON_STREAM phase=%s revision=%llu sent=%llu settled=%llu pending=%llu pcm_dropped=%llu measured=%d node=%d hz=%.1f previous_age=%.2f previous_hz=%.1f window_hz=%.2f window_seconds=%.2f\n",
        phase,static_cast<unsigned long long>(state.graph_revision),static_cast<unsigned long long>(input.load()),
        static_cast<unsigned long long>(counter(scheduler,"pcm_settled_packets")),
        static_cast<unsigned long long>(counter(scheduler,"pcm_pending_packets")),
        static_cast<unsigned long long>(counter(scheduler,"pcm_dropped_samples")),int(measured),
        info.value("processing_rate_node").toInt(-1),info.value("processing_hz").toDouble(),
        previous.value("age_seconds").toDouble(-1.),previous.value("processing_hz").toDouble(),
        window.value("processing_hz").toDouble(),window.value("measurement_seconds").toDouble());
    report_stream_pressure(phase,scheduler);
    report_stream_input(phase,input,info);
    return measured;
}
void report_stream_hotspots(const pipeline::NumericEngine& engine) {
    using rhythm_capture_fixture::counter;
    const auto diagnostics=engine.snapshot().diagnostics;
    const auto stages=diagnostics.value("node_stats").toArray();
    const auto prepared=diagnostics.value("prepared_stages").toArray();
    QHash<int,QString> kinds;
    for(const auto& stage:prepared){
        const auto entry=stage.toObject();kinds.insert(entry.value("node").toInt(),entry.value("kind").toString());
    }
    std::vector<QJsonObject> ranked;
    for(const auto& stage:stages)ranked.push_back(stage.toObject());
    std::sort(ranked.begin(),ranked.end(),[](const auto& a,const auto& b){return counter(a,"self_nanoseconds")>counter(b,"self_nanoseconds");});
    for(auto& stage:ranked | std::views::take(8)){
        stage.insert("kind",kinds.value(stage.value("node").toInt()));
        std::printf("FULL_COMPARISON_STREAM_STAGE %s\n",QJsonDocument(stage).toJson(QJsonDocument::Compact).constData());
    }
    rhythm_capture_fixture::report_delivery(engine);
}
struct MatchedStampReceipt {
    struct Observation {
        std::uint64_t producer=0,generation=0,sequence=0,source_sequence=0,ordinal=0,sample_count=0;
        std::int64_t timestamp=0,sample_begin=0;
        bool has_interval=false,discontinuity=false;

        QJsonObject json() const {
            const auto number=[](std::uint64_t value){return QString::number(qulonglong(value));};
            return {{"producer_epoch",number(producer)},{"generation",number(generation)},
                {"sequence",number(sequence)},{"source_sequence",number(source_sequence)},
                {"ordinal",number(ordinal)},{"timestamp_ticks",QString::number(qlonglong(timestamp))},
                {"sample_begin",QString::number(qlonglong(sample_begin))},{"sample_count",number(sample_count)},
                {"has_sample_interval",has_interval},{"discontinuity",discontinuity}};
        }
    };
    Observation first,last;
    std::uint64_t count=0,fence_mismatches=0,invalid=0,source_sequence_regressions=0,observed_discontinuities=0;
    std::uint64_t local_sequence_decreases=0,repeated_sequences=0,row_ordinal_decreases=0,row_ordinal_gaps=0,incarnations=0;

    void check_order(const Observation& current) noexcept {
        if(current.producer!=last.producer || current.generation!=last.generation){++incarnations;return;}
        if(current.source_sequence<last.source_sequence)++source_sequence_regressions;
        // A PCM gap can reset downstream history within the same producer
        // incarnation. Preview coalescing can hide the boundary marker.
        if(current.sequence<last.sequence)++local_sequence_decreases;
        if(current.sequence==last.sequence)++repeated_sequences;
        if(current.ordinal<last.ordinal)++row_ordinal_decreases;
        if(!current.discontinuity && current.ordinal>last.ordinal && current.ordinal-last.ordinal>1)
            row_ordinal_gaps+=current.ordinal-last.ordinal-1;
    }
    void observe(const pipeline::DeliveredNumericFrame& frame,pipeline::DeliveryStamp expected,std::uint64_t ordinal=0) noexcept {
        const auto stamp=frame.frame.stamp();
        if(!stamp.available)return;
        if(frame.delivery!=expected || stamp.graph_revision!=expected.graph_revision || stamp.epoch!=expected.epoch){++fence_mismatches;return;}
        if(!stamp.producer_epoch || !stamp.generation || !stamp.sequence || !stamp.source_sequence){++invalid;return;}
        const Observation current{stamp.producer_epoch,stamp.generation,stamp.sequence,stamp.source_sequence,ordinal,
            stamp.sample_count,stamp.timestamp_ticks,stamp.sample_begin,stamp.has_sample_interval,stamp.discontinuity};
        if(current.discontinuity)++observed_discontinuities;
        if(count)check_order(current);
        else{first=current;++incarnations;}
        last=current;++count;
    }
    void verify(const char* phase,int node,pipeline::DeliveryStamp expected,unsigned cycle=0) const {
        const auto number=[](std::uint64_t value){return QString::number(qulonglong(value));};
        QJsonObject report{{"phase",QString::fromLatin1(phase)},{"node",node},{"port",0},
            {"revision",number(expected.graph_revision)},{"epoch",number(expected.epoch)},
            {"observed",number(count)},{"fence_mismatches",number(fence_mismatches)},{"invalid",number(invalid)},
            {"source_sequence_regressions",number(source_sequence_regressions)},
            {"observed_discontinuities",number(observed_discontinuities)},
            {"local_sequence_decreases",number(local_sequence_decreases)},{"repeated_sequences",number(repeated_sequences)},
            {"row_ordinal_decreases",number(row_ordinal_decreases)},{"row_ordinal_gaps",number(row_ordinal_gaps)},
            {"incarnations",number(incarnations)},
            {"first",first.json()},{"last",last.json()}};
        if(cycle)report["cycle"]=int(cycle);
        std::printf("FULL_COMPARISON_SYNC_RECEIPT %s\n",QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
        require(!fence_mismatches && !invalid && !source_sequence_regressions,
            "Matched GUI stamps must preserve the applied fence, lineage, and source sequence order");
        require(count>0,"Matched GUI stamp receipt must include an available frame");
    }
};
struct MatchedReturnReceipt final : QObject {
    static std::uint64_t now() noexcept {
        return rhythm_capture_fixture::wall_ns(rhythm_capture_fixture::StreamClock::now());
    }
    explicit MatchedReturnReceipt(const GuiPresenter& presenter) {
        connect(&presenter,&GuiPresenter::graph_apply_finished,this,[this](quint64 request,bool accepted,const QString&){
            if(action_started_ns && accepted && !apply_accepted_ns){apply_request=request;apply_accepted_ns=now();}
        });
        connect(&presenter,&GuiPresenter::numeric_history_ready,this,&MatchedReturnReceipt::observe_row);
    }
    void observe_row(const pipeline::DeliveredNumericHistoryRow& row) noexcept {
        const auto& frame=row.compact;
        if((first_compact_row_ns && !sync) || !delivery.graph_revision ||
           row.event!=pipeline::NumericHistoryEvent::Row || !row.filled_count || row.silenced ||
           !frame.context || frame.context->endpoint.node!=8 || frame.context->endpoint.port!=0 ||
           !frame.frame || frame.status!=pipeline::SessionStatus::ok)return;
        if(sync)sync->observe(frame,delivery,row.accepted_row_ordinal);
        if(first_compact_row_ns || frame.delivery!=delivery)return;
        const auto stamp=frame.frame.stamp();
        if(!stamp.available)return;
        first_compact_row_ns=now();first_compact_row_ordinal=row.accepted_row_ordinal;
        first_compact_row_source_sequence=stamp.source_sequence;
    }
    pipeline::DeliveryStamp delivery;
    MatchedStampReceipt* sync=nullptr;
    std::uint64_t action_started_ns=0,action_returned_ns=0,apply_request=0,apply_accepted_ns=0,commit_observed_ns=0,
        capture_resume_requested_ns=0,settled_minimum_observed_ns=0,canvas_retirement_observed_ns=0,
        canvas_interactive_observed_ns=0,preset_primary_observed_ns=0,validated_paint_observed_ns=0;
    std::uint64_t first_compact_row_ns=0,first_compact_row_ordinal=0,first_compact_row_source_sequence=0;
};
struct MatchedReturnCapture {
    std::uint64_t sample_limit=0;
    std::function<void()> before_resume;
};
void resume_matched_compact_capture(CoreApplication& app,const pipeline::NumericEngine& engine,
                                    std::uint64_t revision,rhythm_capture_fixture::StreamSchedule& schedule,
                                    MatchedReturnReceipt* receipt,const MatchedReturnCapture& capture) {
    require(editor_ui_test_fixture::wait_until([&]{
        const auto snapshot=engine.snapshot();
        if(snapshot.graph_revision<=revision || app.presenter().graph_request_pending())return false;
        if(receipt){receipt->delivery={snapshot.graph_revision,snapshot.epoch};receipt->commit_observed_ns=receipt->now();}
        return true;
    },12000),"Compact graph must commit before its matched capture phase");
    if(capture.before_resume)capture.before_resume();
    if(receipt)receipt->capture_resume_requested_ns=receipt->now();
    schedule.start(rhythm_capture_fixture::StreamPace::Realtime,capture.sample_limit);
}
void verify_return_to_compact(CoreApplication& app,MainWindow& window,const pipeline::NumericEngine& engine,
                              rhythm_capture_fixture::StreamSchedule* schedule=nullptr,MatchedReturnReceipt* receipt=nullptr,
                              const MatchedReturnCapture& capture={}) {
    auto* action=window.findChild<QAction*>("example-compact-spectrogram");
    require(action && action->isEnabled(),"Compact spectrogram menu action missing");
    const auto revision=engine.snapshot().graph_revision;
    auto* flow=window.workspaceDock("dataFlowDock");
    auto* scene=comparison_editor_scene(window);
    auto* canvas=scene->views().constFirst();
    constexpr QtNodes::NodeId previous_node=10002;
    QObject observer;
    bool retiring_canvas=false;
    QObject::connect(window.data_flow_editor(),&SchemeEditorWidget::preset_presentation_requested,&observer,[&]{
        retiring_canvas=!scene->graphModel().nodeExists(previous_node) && scene->nodeGraphicsObject(previous_node) &&
            !canvas->isInteractive() && !canvas->updatesEnabled();
        if(receipt && retiring_canvas && !receipt->canvas_retirement_observed_ns)receipt->canvas_retirement_observed_ns=receipt->now();
    });
    SwitchTrace trace;
    if(receipt)receipt->action_started_ns=receipt->now();
    action->trigger();
    if(receipt)receipt->action_returned_ns=receipt->now();
    trace.mark("compact_menu_handler_returned");
    require(scene->graphModel().nodeExists(previous_node) && engine.snapshot().graph_revision==revision,
        "Preparing the preset must leave the comparison draft and active graph available during audio discovery");
    if(schedule)resume_matched_compact_capture(app,engine,revision,*schedule,receipt,capture);
    require(editor_ui_test_fixture::wait_until([&]{return engine.snapshot().graph_revision>revision &&
        !app.presenter().graph_request_pending() && rhythm_capture_fixture::counter(engine.scheduler_diagnostics(),"pcm_settled_packets")>=8;},12000),
        "Compact pipeline must resume audio after switching away from FullComparison");
    if(receipt)receipt->settled_minimum_observed_ns=receipt->now();
    trace.mark("compact_pcm_resumed");
    require(retiring_canvas,"Switching to Compact must defer removal of the hidden comparison canvas");
    require(editor_ui_test_fixture::wait_until([&] {
        return canvas->isInteractive();
    },12000),"Compact canvas must finish rebuilding after the preset switch");
    if(receipt)receipt->canvas_interactive_observed_ns=receipt->now();
    require(!scene->nodeGraphicsObject(previous_node),"A retired node must leave the rebuilt canvas");
    verify_materialized_canvas(*scene);
    auto* comparison=window.workspaceDock("fullComparisonDock");
    require(flow && !flow->isFloating() && (!comparison || comparison->isClosed()),
        "Switching away must retain the docked editor and close the previous comparison");
}
enum class StreamDisplay {Visible,NoPaint,Hidden};
std::optional<StreamDisplay> stream_display(QByteArrayView argument) {
    if(argument=="--streaming" || argument=="--native-streaming")return StreamDisplay::Visible;
    if(argument=="--streaming-no-paint" || argument=="--native-streaming-no-paint")return StreamDisplay::NoPaint;
    if(argument=="--streaming-hidden")return StreamDisplay::Hidden;
    return {};
}
const char* display_name(StreamDisplay display) {
    if(display==StreamDisplay::NoPaint)return "no_paint";
    return display==StreamDisplay::Hidden?"hidden":"visible";
}
class StreamObservation final:public QObject {
public:
    std::uint64_t frames=0,rows=0,paints=0,plot_paints=0;
    StreamObservation(GuiPresenter& presenter,core_app::RhythmComparisonView& view) {
        auto* methods=view.findChild<QTreeWidget*>("rhythmComparisonMethods");
        auto* plot=view.findChild<QWidget*>("rhythmComparisonPlot");
        require(methods && plot,"Performance observation requires both comparison views");
        methods->viewport()->installEventFilter(this);plot->installEventFilter(this);
        connect(&presenter,&GuiPresenter::numeric_frame_ready,this,[this]{++frames;});
        connect(&presenter,&GuiPresenter::numeric_history_ready,this,[this]{++rows;});
    }
    void report(const rhythm_capture_fixture::StreamProgress& input) const {
        std::printf("FULL_COMPARISON_DISPLAY frames=%llu rows=%llu paints=%llu plot_paints=%llu late_callbacks=%llu long_callbacks=%llu max_callback_ms=%.3f\n",
            static_cast<unsigned long long>(frames),static_cast<unsigned long long>(rows),static_cast<unsigned long long>(paints),
            static_cast<unsigned long long>(plot_paints),
            static_cast<unsigned long long>(input.late_callbacks.load()),static_cast<unsigned long long>(input.long_callbacks.load()),
            double(input.max_callback_ns.load())/1e6);
    }
protected:
    bool eventFilter(QObject* object,QEvent* event) override {
        if(event->type()==QEvent::Paint){
            ++paints;
            if(object->objectName()=="rhythmComparisonPlot")++plot_paints;
        }
        return false;
    }
};
std::size_t capture_callback_samples(bool streaming) {
    const auto maximum=full_comparison::Config{}.packet_samples;
    const auto requested=qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_CALLBACK_SAMPLES");
    return streaming && requested>0 && std::uint32_t(requested)<=maximum?std::size_t(requested):maximum;
}
void verify_processing_rate_label(CoreApplication& app,QWidget& window) {
    const auto* label=window.findChild<QLabel*>("pipelineProcessingRate");
    require(label,"Data Flow provides a processing rate label");
    require(editor_ui_test_fixture::wait_until([&]{
        const auto info=app.presenter().client().snapshot().diagnostics;
        const auto recent=info.value("processing_rate_window").toObject();
        const auto raw=info.value("processing_hz").toDouble();
        if(raw<=0. || recent.value("measurement_seconds").toDouble()<=info.value("measurement_seconds").toDouble())return false;
        const auto average=QString::number(recent.value("processing_hz").toDouble(),'f',1);
        const auto interval=QString::number(info.value("measurement_seconds").toDouble(),'f',2);
        const auto measured=ui::text("Latest interval: %1 Hz (%2 s)").arg(QString::number(raw,'f',1),interval);
        return label->text()==ui::text("Processing: %1 Hz").arg(average) && label->toolTip().contains(measured);
    },2500),"Data Flow shows the rolling measure with the latest interval in its tooltip");
}
// Reuse the renderer's plot geometry to exclude axes and the color legend.
struct CompactPaintGeometry : ClassicSpectrogramWidget {
    using ClassicSpectrogramWidget::plot_rect;
};
QRect compact_plot_interior(const ClassicSpectrogramWidget& spectrum) {
    const auto plot=&CompactPaintGeometry::plot_rect;
    return (spectrum.*plot)(0).toAlignedRect().adjusted(2,2,-2,-2).intersected(spectrum.rect());
}
constexpr int compact_signal_pixels=8;
bool contains_spectrogram_signal(const QImage& image) {
    static const auto colors=classicSpectrogramColors();
    static const std::set<QRgb> signal_colors(colors.begin()+1,colors.end());
    int matches=0;
    for(int y=0;y<image.height();++y){
        for(int x=0;x<image.width();++x){
            if(signal_colors.contains(image.pixel(x,y)) && ++matches==compact_signal_pixels)return true;
        }
    }
    return false;
}
class CompactPaintObservation final:public QObject {
public:
    explicit CompactPaintObservation(ClassicSpectrogramWidget& spectrum):spectrum_(&spectrum) {
        spectrum.installEventFilter(this);
        connect(&spectrum,&ClassicSpectrogramWidget::raster_ready,this,[this]{awaiting_paint_=true;painted_=false;});
    }
    bool observes(const ClassicSpectrogramWidget& spectrum) const {return spectrum_.data()==&spectrum;}
    bool rendered_history() {
        if(!spectrum_ || !spectrum_->isVisible() || !std::exchange(painted_,false))return false;
        // Grab only the owned widget. This paint composites its current raster;
        // asynchronously prepared replacements are published on a later GUI turn.
        return contains_spectrogram_signal(spectrum_->grab(compact_plot_interior(*spectrum_)).toImage());
    }
protected:
    bool eventFilter(QObject*,QEvent* event) override {
        if(spectrum_ && awaiting_paint_ && event->type()==QEvent::Paint &&
            static_cast<QPaintEvent*>(event)->region().intersects(compact_plot_interior(*spectrum_))){
            awaiting_paint_=false;
            painted_=true;
        }
        return false;
    }
private:
    QPointer<ClassicSpectrogramWidget> spectrum_;
    bool awaiting_paint_=false,painted_=false;
};
QString active_compact_dock_name(CoreApplication& app) {
    const auto snapshot=app.presenter().client().snapshot();
    const auto id=snapshot.processing.id();
    const QJsonArray identity{app.presenter().device_id(),QString::fromUtf8(id.data(),qsizetype(id.size())),8};
    return "nodeView_"+QString::fromLatin1(QJsonDocument(identity).toJson(QJsonDocument::Compact).toHex());
}
void verify_native_window_exposure(const MainWindow& window) {
    const auto* handle=window.windowHandle();
    require(handle && handle->isExposed() && !window.isActiveWindow(),
        "The owned native main window must be exposed without activation");
}
ClassicSpectrogramWidget* compact_spectrum(const WorkspaceDock& dock) {
    auto* panel=qobject_cast<GraphPanel*>(dock.widget());
    return panel && panel->display_mode()=="compact2d"?panel->compact_view():nullptr;
}
void observe_committed_compact(CoreApplication& app,MainWindow& window,std::optional<CompactPaintObservation>& observation) {
    const auto* dock=window.workspaceDock(active_compact_dock_name(app));
    auto* spectrum=dock?compact_spectrum(*dock):nullptr;
    require(spectrum,"The committed Compact graph must have its renderer before fixed capture resumes");
    verify_compact_primary_tab(*dock);
    observation.emplace(*spectrum);
}
void verify_native_compact_tab(CoreApplication& app,MainWindow& window,MatchedReturnReceipt* receipt=nullptr,
                               CompactPaintObservation* early_observation=nullptr) {
    const auto name=active_compact_dock_name(app);
    WorkspaceDock* dock=nullptr;
    require(editor_ui_test_fixture::wait_until([&]{dock=window.workspaceDock(name);return dock && !dock->isClosed();},4000),
        "Compact preset must open its spectrogram tab");
    require(graph_tab_above_editor(window,*dock),"The compact spectrogram must be a graph tab above Data Flow");
    verify_compact_primary_tab(*dock);
    if(receipt)receipt->preset_primary_observed_ns=receipt->now();
    auto* spectrum=compact_spectrum(*dock);
    require(spectrum,"The active compact node must expose its spectrogram renderer");
    std::optional<CompactPaintObservation> late_observation;
    if(!early_observation)late_observation.emplace(*spectrum);
    auto& observation=early_observation?*early_observation:*late_observation;
    require(observation.observes(*spectrum),"Compact paint must come from the committed renderer");
    require(editor_ui_test_fixture::wait_until([&]{return observation.rendered_history();},5000),
        "Native compact spectrogram must render nonzero history pixels inside the plot after a window paint");
    if(receipt)receipt->validated_paint_observed_ns=receipt->now();
    verify_native_window_exposure(window);
    std::printf("FULL_COMPARISON_NATIVE_COMPACT values=%zu rendered_signal_pixels_at_least=%d\n",
        spectrum->value_count(),compact_signal_pixels);
}
std::optional<presentation::PlotHost> return_sidebar_host(StreamDisplay display) {
    using presentation::PlotHost;
    if(display!=StreamDisplay::Visible)return {};
    const auto host=qgetenv("BARELIEF_STREAM_TEST_RETURN_SIDEBAR_HOST");
    if(host.isEmpty())return {};
    if(host=="native")return PlotHost::NativeWindow;
    require(host=="texture","Return sidebar host must be native or texture");
    return PlotHost::TextureWidget;
}
void verify_return_sidebar_host(CoreApplication& app,MainWindow& window,presentation::PlotHost expected) {
    const auto name=active_compact_dock_name(app);
    const bool native=expected==presentation::PlotHost::NativeWindow;
    require(editor_ui_test_fixture::wait_until([&]{
        const auto* dock=window.workspaceDock(name);
        const auto* pane=dock?dock->widget()->findChild<QWidget*>("numericGraphSettings"):nullptr;
        const auto* scene=pane?pane->findChild<ui::quick::SceneHost*>(Qt::FindDirectChildrenOnly):nullptr;
        return scene && scene->isVisible() && scene->nativeWindow()==native && scene->status()==QQuickWidget::Ready &&
            scene->rootObject() && scene->rootObject()->findChild<QObject*>("graphRename");
    }),"The returned Compact graph must display its Ready settings and rename control in the requested host");
    std::printf("FULL_COMPARISON_RETURN_SIDEBAR host=%s scope=return-created-graph-panel-sidebars compact_node=8 ready=1\n",
        native?"native":"texture");
}
void verify_native_stream_display(const MainWindow& window,const StreamObservation& observation,StreamDisplay display) {
    verify_native_window_exposure(window);
    if(display==StreamDisplay::Visible)
        require(observation.plot_paints>0,"The native comparison plot must paint during stream processing");
}
using rhythm_capture_fixture::IngressRange;
using rhythm_capture_fixture::StreamPace;
using rhythm_capture_fixture::StreamProgress;
using rhythm_capture_fixture::StreamSchedule;

std::uint64_t whole_callbacks(std::uint64_t samples,std::size_t callback_samples) {
    return (samples+callback_samples-1)/callback_samples;
}
struct MatchedGeometry {
    std::size_t callback_samples;
    std::uint64_t history_frames,essentia_mature_snapshots,warmup_end,active_end;
    std::uint32_t rate;
};
struct FixedReturn {
    static constexpr std::size_t sample_rate=48000,callback_samples=480;
    static constexpr std::uint64_t callbacks=256,samples=callbacks*callback_samples;
    std::uint64_t previous_last_source=0;
    pipeline::DeliveryStamp previous_delivery;
    unsigned cycle=0;
};
MatchedGeometry matched_geometry(std::size_t callback_samples) {
    const full_comparison::Config config;
    const auto& frontend=config.frontend;
    // The 12-second Librosa history covers the shorter configured comparison families.
    // Add one grid refresh after a full history and reserve a second FFT span for resampling startup.
    const auto history=rhythm_frontend::frames_for_seconds(config.librosa.history_seconds,frontend);
    const auto refresh=rhythm_frontend::grid_refresh_frames(frontend);
    const auto essentia=rhythm_frontend::frames_for_seconds(essentia_adapted::Options{}.context_seconds,frontend);
    const auto frontend_samples=std::uint64_t(history+refresh)*frontend.hop_samples+2ULL*frontend.fft_size;
    const auto warmup=whole_callbacks(frontend_samples*config.source_rate,frontend.sample_rate);
    const auto first=whole_callbacks(warmup,callback_samples)*callback_samples;
    const auto count=whole_callbacks(96ULL*config.packet_samples,callback_samples);
    return {callback_samples,history,essentia/refresh+1,first,first+count*callback_samples,config.source_rate};
}
QJsonObject pacing_distribution(const rhythm_capture_fixture::PaceDistribution& distribution) {
    QJsonArray counts;
    for(const auto count:distribution.counts)counts.append(double(count));
    return {{"counts",counts},{"total_ns",double(distribution.total_ns)},{"max_ns",double(distribution.max_ns)}};
}
QJsonObject matched_pacing(const rhythm_capture_fixture::PaceTiming& timing) {
    using rhythm_capture_fixture::DeadlineWait;
    using rhythm_capture_fixture::PaceDistribution;
    QJsonArray upper_us;
    for(const auto bound:PaceDistribution::upper_us)upper_us.append(double(bound));
    return {{"upper_us",upper_us},{"start_gaps",pacing_distribution(timing.start_gaps)},
        {"wake_lateness",pacing_distribution(timing.wake_lateness)},
        {"wake_to_start",pacing_distribution(timing.wake_to_start)},
        {"deadline_lateness",pacing_distribution(timing.deadline_lateness)},
        {"callback_work",pacing_distribution(timing.callback_work)},
        {"skipped_deadlines",double(timing.skipped_deadlines)},
        {"late_start_rebases",double(timing.late_start_rebases)},
        {"callback_rebases",double(timing.callback_rebases)},
        {"callback_overruns",double(timing.callback_overruns)},
        {"win_high_resolution_waits",double(timing.waits[std::size_t(DeadlineWait::HighResolution)])},
        {"standard_waits",double(timing.waits[std::size_t(DeadlineWait::Standard)])},
        {"already_due",double(timing.waits[std::size_t(DeadlineWait::AlreadyDue)])}};
}
QJsonObject matched_range(const IngressRange& range) {
    const auto number=[](std::uint64_t value){return QString::number(qulonglong(value));};
    return {{"source",number(range.source)},{"first_callback",number(range.first_callback)},
        {"next_callback",number(range.next_callback)},{"first_sample",number(range.first_sample)},
        {"next_sample",number(range.next_sample)},{"sample_rate",double(range.sample_rate)},
        {"first_ingress_wall_ns",number(range.started_ns)},{"last_ingress_wall_ns",number(range.finished_ns)},
        {"pacing",matched_pacing(range.pacing)}};
}
void report_matched_phase(const pipeline::NumericEngine& engine,const char* name,
                          const std::vector<IngressRange>& ranges,unsigned cycle=0) {
    using rhythm_capture_fixture::counter;
    QJsonArray sources;
    for(const auto& range:ranges)sources.append(matched_range(range));
    const auto diagnostics=engine.scheduler_diagnostics();
    QJsonObject phase{{"phase",QString::fromLatin1(name)},{"revision",QString::number(qulonglong(engine.snapshot().graph_revision))},
        {"sources",sources},{"pcm_lost_samples",QString::number(qulonglong(counter(diagnostics,"pcm_dropped_samples")))},
        {"pending_pcm_packets",diagnostics.value("pcm_pending_packets")}};
    if(cycle)phase["cycle"]=int(cycle);
    std::printf("FULL_COMPARISON_MATCHED_PHASE %s\n",QJsonDocument(phase).toJson(QJsonDocument::Compact).constData());
}
void report_matched_return(const MatchedReturnReceipt& receipt,const std::vector<IngressRange>& ranges,unsigned cycle) {
    const auto number=[](std::uint64_t value){return QString::number(qulonglong(value));};
    QJsonArray sources;
    for(const auto& range:ranges)sources.append(QJsonObject{{"source_instance",number(range.source)},
        {"first_callback",number(range.first_callback)},{"first_sample",number(range.first_sample)},
        {"first_offer_wrapper_ns",number(range.started_ns)}});
    QJsonObject result{{"revision",number(receipt.delivery.graph_revision)},{"epoch",number(receipt.delivery.epoch)},
        {"action_started_ns",number(receipt.action_started_ns)},{"action_returned_ns",number(receipt.action_returned_ns)},
        {"apply_request",number(receipt.apply_request)},{"apply_accepted_ns",number(receipt.apply_accepted_ns)},
        {"commit_observed_ns",number(receipt.commit_observed_ns)},{"capture_resume_requested_ns",number(receipt.capture_resume_requested_ns)},
        {"sources",sources},{"settled_minimum_observed_ns",number(receipt.settled_minimum_observed_ns)},
        {"first_compact_row_ns",number(receipt.first_compact_row_ns)},{"first_compact_row_ordinal",number(receipt.first_compact_row_ordinal)},
        {"first_compact_row_source_sequence",number(receipt.first_compact_row_source_sequence)},
        {"canvas_retirement_observed_ns",number(receipt.canvas_retirement_observed_ns)},
        {"canvas_interactive_observed_ns",number(receipt.canvas_interactive_observed_ns)},
        {"preset_primary_observed_ns",number(receipt.preset_primary_observed_ns)},
        {"validated_paint_observed_ns",number(receipt.validated_paint_observed_ns)}};
    if(cycle)result["cycle"]=int(cycle);
    std::printf("FULL_COMPARISON_RETURN_RECEIPT %s\n",QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
}
bool wait_pcm_admitted(const pipeline::NumericEngine& engine) {
    return editor_ui_test_fixture::wait_until([&]{
        return !rhythm_capture_fixture::counter(engine.scheduler_diagnostics(),"pcm_pending_packets");
    },12000);
}
bool wait_matched_core_drain(const pipeline::NumericEngine& engine) {
    return editor_ui_test_fixture::wait_until([&]{
        const auto diagnostics=engine.scheduler_diagnostics();
        return !rhythm_capture_fixture::counter(diagnostics,"pcm_pending_packets") &&
               !rhythm_capture_fixture::counter(diagnostics,"active_ingress");
    },12000);
}
bool wait_matched_preview_drain(const pipeline::NumericEngine& engine) {
    return editor_ui_test_fixture::wait_until([&]{
        const auto queues=engine.snapshot().diagnostics.value("queues").toObject();
        return queues.value("preview_frames").toInt(-1)==0 && queues.value("preview_rows").toInt(-1)==0;
    },5000);
}
void require_matched_range(const std::vector<IngressRange>& ranges,const MatchedGeometry& geometry,
                           std::uint64_t first,std::uint64_t end) {
    require(ranges.size()==1,"Matched FullComparison requires exactly one emitting source");
    const auto& range=ranges.front();
    require(range.sample_rate==geometry.rate && range.first_sample==first && range.next_sample==end &&
        range.first_callback==first/geometry.callback_samples && range.next_callback==end/geometry.callback_samples,
        "Matched phase source and callback interval differs from the requested interval");
}
void verify_fixed_return_ranges(FixedReturn& fixed,const std::vector<IngressRange>& ranges,pipeline::DeliveryStamp delivery) {
    require(pipeline::delivery_precedes(fixed.previous_delivery,delivery),"Each fixed return must advance the Compact delivery fence");
    require(ranges.size()==2,"Fixed Compact return must receive exactly two capture sources");
    require(ranges[0].source!=ranges[1].source,"Fixed Compact return needs two distinct source instances");
    for(const auto& range:ranges){
        require(range.source>fixed.previous_last_source,"Fixed Compact return must use fresh source instances");
        require(range.sample_rate==FixedReturn::sample_rate && range.first_sample==0 &&
            range.next_sample==FixedReturn::samples && range.first_callback==0 && range.next_callback==FixedReturn::callbacks,
            "Fixed Compact return must offer exactly 256 callbacks of 480 samples at 48 kHz on each source");
    }
    fixed.previous_last_source=std::max(ranges[0].source,ranges[1].source);
    fixed.previous_delivery=delivery;
}
std::uint64_t stage_publications(const QJsonArray& stages,domain::NodeId node) {
    for(const auto value:stages){
        const auto stage=value.toObject();
        if(stage.value("node").toInt(-1)==node)return rhythm_capture_fixture::counter(stage,"produced");
    }
    return 0;
}
bool matched_history_ready(const pipeline::NumericEngine& engine,const MatchedGeometry& geometry) {
    using rhythm_capture_fixture::counter;
    const auto diagnostics=engine.snapshot().diagnostics;
    const auto queues=diagnostics.value("pcm_packet_queues").toArray();
    if(queues.size()!=1)return false;
    const auto source=queues.first().toObject();
    const auto stages=diagnostics.value("node_stats").toArray();
    return source.value("node").toInt(-1)==1 && counter(source,"accepted_samples")==geometry.warmup_end &&
        counter(source,"discontinuities")==1 && stage_publications(stages,rhythm_frontend::endpoints().unwindowed_pcm.node)>=geometry.history_frames &&
        stage_publications(stages,21070)>=geometry.essentia_mature_snapshots;
}
class MatchedPulseReceipt final:public QObject {
public:
    MatchedPulseReceipt(const GuiPresenter& presenter,pipeline::DeliveryStamp revision,std::uint64_t frames,
                        MatchedStampReceipt* sync=nullptr) {
        connect(&presenter,&GuiPresenter::numeric_frame_ready,this,[this,revision,frames,sync](const auto& frame){
            if((!sync && frame.delivery!=revision) || !frame.context || !frame.frame || frame.status!=pipeline::SessionStatus::ok)return;
            const auto& endpoint=frame.context->endpoint;
            if(endpoint.node!=12014 || endpoint.port!=0 || !frame.frame.stamp().available)return;
            const auto description=frame.frame.description();
            if(!description || description->shape!=pipeline::SessionFrameShape::Vector || description->extents[0]!=frames)return;
            if(sync)sync->observe(frame,revision);
            if(frame.delivery==revision)full_sequence=frame.frame.stamp().sequence;
        });
    }
    std::uint64_t full_sequence=0;
};
std::uint64_t warm_matched_comparison(const GuiPresenter& presenter,const pipeline::NumericEngine& engine,
                                      StreamSchedule& schedule,const MatchedGeometry& geometry,unsigned cycle) {
    using rhythm_capture_fixture::counter;
    require(!counter(engine.scheduler_diagnostics(),"pcm_settled_packets"),
        "Matched FullComparison source must start with capture held");
    const auto state=engine.snapshot();
    MatchedPulseReceipt pulse(presenter,{state.graph_revision,state.epoch},geometry.history_frames);
    schedule.start(StreamPace::Warmup,geometry.warmup_end);
    require(editor_ui_test_fixture::wait_until([&]{return schedule.reached_limit();},60000),
        "Matched warmup must reach the exact source position");
    const auto ranges=schedule.hold();
    require_matched_range(ranges,geometry,0,geometry.warmup_end);
    require(wait_matched_core_drain(engine) && editor_ui_test_fixture::wait_until([&]{
        return pulse.full_sequence && matched_history_ready(engine,geometry);
    },15000),"Matched warmup must deliver a full Librosa pulse and mature Essentia PCM snapshots from contiguous input");
    std::printf("FULL_COMPARISON_MATCHED_HISTORY pulse_frames=%llu pulse_sequence=%llu minimum_essentia_snapshots=%llu\n",
        static_cast<unsigned long long>(geometry.history_frames),static_cast<unsigned long long>(pulse.full_sequence),
        static_cast<unsigned long long>(geometry.essentia_mature_snapshots));
    report_matched_phase(engine,"warmup",ranges,cycle);
    require(!counter(engine.scheduler_diagnostics(),"pcm_dropped_samples"),"Matched warmup must preserve PCM continuity");
    return ranges.front().source;
}
void report_return_tracy_clock(std::string_view marker) noexcept {
#if BARELIEF_DEV_TELEMETRY
    const bool connected=core::telemetry::active();
    const auto before=MatchedReturnReceipt::now();
    if(connected)TracyCMessage(marker.data(),marker.size());
    const auto after=MatchedReturnReceipt::now();
    std::printf("FULL_COMPARISON_TRACY_CLOCK %.*s connected=%d before_ns=%llu after_ns=%llu\n",
        int(marker.size()),marker.data(),int(connected),
        static_cast<unsigned long long>(before),static_cast<unsigned long long>(after));
#else
    (void)marker;
#endif
}
void report_matched_return_clock(bool begin,unsigned cycle) {
    if(!cycle){
        report_return_tracy_clock(begin?"barelief.matched_return.begin":"barelief.matched_return.end");
        return;
    }
    const auto marker=QByteArray("barelief.matched_return.cycle_")+QByteArray::number(cycle)+(begin?".begin":".end");
    report_return_tracy_clock(std::string_view(marker.constData(),std::size_t(marker.size())));
}
void finish_matched_comparison(CoreApplication& app,MainWindow& window,const pipeline::NumericEngine& engine,
                               StreamSchedule& schedule,StreamDisplay display,const StreamObservation& observation,
                               pipeline::DeliveryStamp compare_fence,FixedReturn* fixed) {
    require(observation.frames && observation.rows,"Matched active interval must receive comparison frames and compact history rows");
    verify_native_stream_display(window,observation,display);
    if(display==StreamDisplay::NoPaint){
        require(!observation.paints,"Matched no-paint phase must keep painting disabled");
        window.setUpdatesEnabled(true);
    }
    const bool report_return=fixed || qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_RETURN_RECEIPT")==1;
    MatchedStampReceipt sync;
    std::optional<MatchedReturnReceipt> receipt;
    if(report_return || compare_fence.graph_revision)receipt.emplace(app.presenter());
    if(compare_fence.graph_revision)receipt->sync=&sync;
    auto* observation_receipt=receipt?&*receipt:nullptr;
    const bool trace_clock=core::telemetry::enabled() && qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_RETURN_TRACY_CLOCK")==1;
    const auto sidebar=return_sidebar_host(display);
    std::optional<QScopedValueRollback<std::optional<presentation::PlotHost>>> sidebar_override;
    if(sidebar==presentation::PlotHost::TextureWidget)
        sidebar_override.emplace(presentation::RenderPreparationPolicy::sidebar_host,sidebar);
    MatchedReturnCapture capture;
    std::optional<CompactPaintObservation> early_paint;
    if(fixed)capture={FixedReturn::samples,[&]{observe_committed_compact(app,window,early_paint);}};
    const auto cycle=fixed?fixed->cycle:0;
    if(trace_clock)report_matched_return_clock(true,cycle);
    verify_return_to_compact(app,window,engine,&schedule,observation_receipt,capture);
    verify_native_compact_tab(app,window,observation_receipt,early_paint?&*early_paint:nullptr);
    if(fixed)require(editor_ui_test_fixture::wait_until([&]{return schedule.reached_limit(2);},12000),
        "Both Compact return sources must reach the fixed sample limit independently of paint");
    const auto ranges=schedule.hold();
    if(trace_clock)report_matched_return_clock(false,cycle);
    if(fixed)verify_fixed_return_ranges(*fixed,ranges,receipt->delivery);
    require(wait_pcm_admitted(engine),"Return PCM must settle before its phase counters are taken");
    report_matched_phase(engine,"return",ranges,cycle);
    if(report_return)report_matched_return(*receipt,ranges,cycle);
    if(compare_fence.graph_revision){
        require(pipeline::delivery_precedes(compare_fence,receipt->delivery),"Compact Apply must advance the observed FullComparison delivery fence");
        sync.verify("return",8,receipt->delivery,cycle);
    }
    if(sidebar)verify_return_sidebar_host(app,window,*sidebar);
}
void verify_matched_compare_active(CoreApplication& app,MainWindow& window,const pipeline::NumericEngine& engine,
                                   core_app::RhythmComparisonView& view,const StreamProgress& stream,
                                   const MatchedGeometry& geometry,StreamDisplay display,FixedReturn* fixed) {
    auto& schedule=*stream.schedule;
    const auto cycle=fixed?fixed->cycle:0;
    const auto source=warm_matched_comparison(app.presenter(),engine,schedule,geometry,cycle);
    require(wait_matched_preview_drain(engine),"Warm comparison preview queues must drain before the active phase");
    // These are GUI receipt deltas after the queue snapshot, without matching individual stamps to input callbacks.
    StreamObservation observation(app.presenter(),view);
    MatchedStampReceipt sync;
    pipeline::DeliveryStamp compare_fence;
    std::optional<MatchedPulseReceipt> pulse;
    if(fixed || qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_SYNC_RECEIPT")==1){
        const auto state=engine.snapshot();compare_fence={state.graph_revision,state.epoch};
        require(compare_fence.graph_revision>0,"Matched receipt requires a committed FullComparison graph");
        pulse.emplace(app.presenter(),compare_fence,geometry.history_frames,&sync);
    }
    QTimer sample;
    QObject::connect(&sample,&QTimer::timeout,&window,[&]{report_stream_sample(engine,"active",stream);});
    report_stream_sample(engine,"switched",stream);
    sample.start(500);
    schedule.start(StreamPace::Bounded,geometry.active_end);
    require(editor_ui_test_fixture::wait_until([&]{return schedule.reached_limit();},45000),
        "Matched active phase must reach the exact end callback");
    const auto ranges=schedule.hold();
    sample.stop();
    report_stream_sample(engine,"complete",stream);
    observation.report(stream);
    require_matched_range(ranges,geometry,geometry.warmup_end,geometry.active_end);
    require(ranges.front().source==source,"Matched active phase must continue the warmed producer");
    require(wait_pcm_admitted(engine),"Active PCM must settle before its loss counters are taken");
    report_matched_phase(engine,"active",ranges,cycle);
    report_stream_hotspots(engine);
    if(pulse){pulse.reset();sync.verify("active",12014,compare_fence,cycle);}
    finish_matched_comparison(app,window,engine,schedule,display,observation,compare_fence,fixed);
}
void verify_native_matched_switch(CoreApplication& app,const StreamProgress& stream,
                                  StreamDisplay display,std::size_t callback_samples) {
    using rhythm_capture_fixture::counter;
    auto* window=editor_ui_test_fixture::main_window(require);
    window->setAttribute(Qt::WA_ShowWithoutActivating);
    window->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
    window->show();
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    auto* engine=host.local_engine();require(engine,"Matched capture requires the local processing engine");
    require(editor_ui_test_fixture::wait_until([&]{return counter(engine->scheduler_diagnostics(),"pcm_settled_packets")>=8 &&
        !app.presenter().graph_request_pending();},12000),"Initial Compact graph must process PCM before matched capture holds");
    auto& schedule=*stream.schedule;
    const auto startup=schedule.hold();
    require(wait_pcm_admitted(*engine),"Startup PCM must settle before switching presets");
    report_matched_phase(*engine,"startup",startup);
    const auto geometry=matched_geometry(callback_samples);
    std::printf("FULL_COMPARISON_STREAM_MODE display=%s workers=%u callback_samples=%zu matched_history_frames=%llu active_sample_begin=%llu active_sample_end=%llu\n",
        display_name(display),host.snapshot().compute_workers,callback_samples,static_cast<unsigned long long>(geometry.history_frames),
        static_cast<unsigned long long>(geometry.warmup_end),static_cast<unsigned long long>(geometry.active_end));
    const bool repeat=display==StreamDisplay::Visible && qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_FIXED_RETURN")==1;
    FixedReturn fixed;
    if(repeat)require(callback_samples==FixedReturn::callback_samples && geometry.rate==FixedReturn::sample_rate,
        "Fixed Compact return requires 480-sample callbacks and 48 kHz capture");
    const unsigned cycles=repeat?2:1;
    for(unsigned cycle=1;cycle<=cycles;++cycle){
        fixed.cycle=cycle;
        auto* view=activate_comparison(app,*window);
        if(display==StreamDisplay::NoPaint)window->setUpdatesEnabled(false);
        verify_matched_compare_active(app,*window,*engine,*view,stream,geometry,display,repeat?&fixed:nullptr);
    }
}
rhythm_capture_fixture::StreamPackets streaming_progress(bool streaming,bool native) {
    if(!streaming)return {};
    auto progress=std::make_shared<StreamProgress>();
    if(native && qEnvironmentVariableIntValue("BARELIEF_STREAM_TEST_MATCHED_PHASE")==1)
        progress->schedule=std::make_shared<StreamSchedule>();
    return progress;
}
void verify_streaming_switch(CoreApplication& app,const rhythm_capture_fixture::StreamPackets& stream,
                             StreamDisplay display,std::size_t callback_samples,bool native) {
    using rhythm_capture_fixture::counter;
    auto* window=editor_ui_test_fixture::main_window(require);
    if(native){
        window->setAttribute(Qt::WA_ShowWithoutActivating);
        window->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
    }
    window->show();
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    auto* engine=host.local_engine();require(engine,"Continuous capture requires a local processing engine");
    require(editor_ui_test_fixture::wait_until([&]{return counter(engine->scheduler_diagnostics(),"pcm_settled_packets")>=8 &&
        !app.presenter().graph_request_pending();},12000),"The prior graph must process continuous capture before switching");
    const auto before=stream->load();
    const auto revision=engine->snapshot().graph_revision;
    std::printf("FULL_COMPARISON_STREAM_MODE display=%s workers=%u callback_samples=%zu\n",
        display_name(display),host.snapshot().compute_workers,callback_samples);
    report_stream_sample(*engine,"before_switch",*stream);
    auto* view=activate_comparison(app,*window);
    if(display==StreamDisplay::Hidden)window->hide();
    if(display==StreamDisplay::NoPaint)window->setUpdatesEnabled(false);
    StreamObservation observation(app.presenter(),*view);
    const auto switched=stream->load();
    report_stream_sample(*engine,"switched",*stream);
    require(switched>before && engine->snapshot().graph_revision>revision,"A new graph must apply during active PCM capture");
    QTimer sample;
    bool measured=false,measurement_lost=false;
    QObject::connect(&sample,&QTimer::timeout,window,[&]{
        const bool current=report_stream_sample(*engine,"active",*stream);
        measurement_lost|=measured && !current;
        measured|=current;
    });
    sample.start(500);
    const auto settled=counter(engine->scheduler_diagnostics(),"pcm_settled_packets");
    const std::size_t observe_samples=96*full_comparison::Config{}.packet_samples;
    const auto observe_callbacks=(observe_samples+callback_samples-1)/callback_samples;
    require(editor_ui_test_fixture::wait_until([&]{return stream->load()>=switched+observe_callbacks && measured &&
        (display==StreamDisplay::Hidden || (view->observer_received() && observation.rows)) &&
        counter(engine->scheduler_diagnostics(),"pcm_settled_packets")>=settled+8;},12000),
        "New graph must continue processing PCM and deliver spectrum history when the window is visible");
    sample.stop();
    require(!measurement_lost,"Committed publication rate must stay measurable once this revision establishes a reference");
    report_stream_sample(*engine,"complete",*stream);
    report_stream_hotspots(*engine);
    observation.report(*stream);
    if(native)verify_native_stream_display(*window,observation,display);
    if(display==StreamDisplay::NoPaint){
        require(view->isVisible() && observation.frames && !observation.paints,
            "Paint isolation must retain active comparison subscriptions");
        window->setUpdatesEnabled(true);
    }
    if(display==StreamDisplay::Visible){
        verify_processing_rate_label(app,*window);
        verify_return_to_compact(app,*window,*engine);
        if(native)verify_native_compact_tab(app,*window);
    }
}

void write_cold_project(const QString& path) {
    auto composition=full_comparison::make();
    const auto history=composition.observer.history;
    composition.graph.chain(compact_view_node,"CompactSpectrogramView",history.node,{},history.port);
    const auto graph=composition.graph.finish();
    const auto graph_id=QString::fromStdString(graph.graph_id);
    const auto key=QString::fromLatin1(QJsonDocument(QJsonArray{"local",graph_id,compact_view_node}).toJson(QJsonDocument::Compact).toHex());
    const QJsonObject view{{"device","local"},{"graph",graph_id},{"node",compact_view_node},{"kind","CompactSpectrogramView"},{"open",true}};
    const QJsonObject ui{{"autosave_enabled",false},{"show_data_flow",true},{"show_spectrogram",true},{"graph_views",QJsonObject{{key,view}}}};
    desktop::NumericDraftPresentation presentation;
    presentation.application_settings={{"ui",ui}};
    desktop::NumericProjectDocument project;
    require(bool(desktop::create_numeric_project(graph,presentation,project)),"Create saved FullComparison project");
    require(bool(desktop::save_numeric_project(project,path)),"Write saved FullComparison project");
}
void check_cold_tabs(MainWindow& window) {
    auto* flow=window.workspaceDock("dataFlowDock");
    const auto docks=window.workspaceDocks();
    const auto compact=std::find_if(docks.begin(),docks.end(),[](const auto* dock){
        return dock->property("graphNode").toInt()==compact_view_node;
    });
    require(flow && !flow->isClosed() && compact!=docks.end(),"Cold project must restore the editor and compact spectrogram");
    auto* chart=*compact;
    require(!chart->isClosed() && graph_tab_above_editor(window,*chart),
        "Cold FullComparison must open the spectrogram as a tab in the main window");
}
void verify_cold_start(CoreApplication& app,pipeline::NumericEngine& engine,const rhythm_capture_fixture::PacketBudget& budget,
                       const QElapsedTimer& startup) {
    auto* window=editor_ui_test_fixture::main_window(require);
    auto* scene=comparison_editor_scene(*window);
    const auto nodes=scene->graphModel().allNodeIds();
    require(nodes.contains(10002) && std::any_of(nodes.begin(),nodes.end(),[scene](auto id){return !scene->nodeGraphicsObject(id);}),
        "The cold editor must install the model before building its canvas");
    window->show();
    std::printf("FULL_COMPARISON_COLD phase=window_ready elapsed_ms=%lld\n",static_cast<long long>(startup.elapsed()));
    check_cold_tabs(*window);
    const bool applied=editor_ui_test_fixture::wait_until([&]{
        return app.presenter().client().snapshot().graph_revision>0 && !app.presenter().graph_request_pending();
    },30000);
    if(!applied)report_apply_timeout(app,*window);
    require(applied,"Cold FullComparison graph must apply");
    std::printf("FULL_COMPARISON_COLD phase=applied elapsed_ms=%lld\n",static_cast<long long>(startup.elapsed()));
    int rows=0;
    qint64 first_row=-1;
    QObject probe;
    QObject::connect(&app.presenter(),&GuiPresenter::numeric_history_ready,&probe,[&](const pipeline::DeliveredNumericHistoryRow& row){
        if(row.event!=pipeline::NumericHistoryEvent::Row || row.capacity!=512 || !row.compact.frame ||
           !row.compact.frame.stamp().available)return;
        if(rows++==0)first_row=startup.elapsed();
    });
    const auto settled=rhythm_capture_fixture::counter(engine.scheduler_diagnostics(),"pcm_settled_packets");
    feed_comparison_packets(engine,budget,settled,3);
    require(editor_ui_test_fixture::wait_until([&]{return rows>0;},10000),"The cold spectrogram must receive actual 512-row history data");
    std::printf("FULL_COMPARISON_COLD phase=history_ready elapsed_ms=%lld rows=%d\n",static_cast<long long>(first_row),rows);
}
bool comparison_platform(bool native) {
    if(!native)return test_fixture::isolated_gui_platform();
#ifdef Q_OS_WIN
    if(!QCoreApplication::instance())return qEnvironmentVariable("QT_QPA_PLATFORM")=="windows";
    return QGuiApplication::platformName()=="windows";
#else
    return false;
#endif
}
desktop::DisplayModeApi prepare_native_comparison_graphics(bool native) {
    if(!native)return {};
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    ui::quick::configure();
    presentation::RenderPreparationPolicy::plot_host=presentation::PlotHost::NativeWindow;
    presentation::RenderPreparationPolicy::piano_host=presentation::PlotHost::NativeWindow;
    desktop::DisplayModeApi passive;
    passive.query=[](std::wstring_view)->std::optional<desktop::DisplayModeSnapshot>{return {};};
    return passive;
}
}
int main(int argc,char** argv) {
    const auto argument=argc==2?QByteArrayView(argv[1]):QByteArrayView{};
    const bool native=argument=="--native-streaming" || argument=="--native-streaming-no-paint";
    if(!comparison_platform(native))return 2;
    try {
        const bool cold=argument=="--cold";
        const auto display=stream_display(argument);
        if(qEnvironmentVariableIntValue("BARELIEF_TELEMETRY")==1)core::telemetry::set_enabled(true);
        QTemporaryDir directory;require(directory.isValid(),"Isolated comparison project directory");
        if(cold)write_cold_project(directory.filePath("project.json"));
        else write_streaming_project(directory.filePath("project.json"),!display.has_value());
        auto path=directory.filePath("project.json").toLocal8Bit();char name[]="full_comparison_gui_tests",option[]="--config";
        char* app_argv[]={name,option,path.data(),nullptr};int app_argc=3;
        const auto capture=std::make_shared<std::atomic<pipeline::NumericEngine*>>(nullptr);
        const auto budget=std::make_shared<std::atomic_uint>(0);
        const auto stream=streaming_progress(display.has_value(),native);
        const auto callback_samples=capture_callback_samples(display.has_value());
        QElapsedTimer startup;startup.start();
        CoreApplication app(app_argc,app_argv,rhythm_capture_fixture::factory(capture,callback_samples,budget,stream),
                            prepare_native_comparison_graphics(native));
        app._ctx.file_configs.ui.autosave_enabled=false;
        auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());capture->store(host.local_engine());
        require(comparison_platform(native),"Comparison smoke requires its explicitly selected platform");
        if(display){
            if(stream->schedule)verify_native_matched_switch(app,*stream,*display,callback_samples);
            else verify_streaming_switch(app,stream,*display,callback_samples,native);
            return 0;
        }
        if(cold){
            auto* engine=host.local_engine();require(engine,"Cold FullComparison requires the local processing engine");
            verify_cold_start(app,*engine,budget,startup);return 0;
        }
        verify_value_states();verify_snapshot_pairing();verify_snapshot_source_fence();verify_snapshot_pair_ordering();verify_selected_editor_profile(app);
        const auto marker=verify_live_view(app,budget);
        hidden_gui_keeps_computing(app,marker,budget);
        verify_compact_retry(app,*editor_ui_test_fixture::main_window(require));
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
