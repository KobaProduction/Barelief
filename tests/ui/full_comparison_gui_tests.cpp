// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../support/frame_access.h"
#include <pipeline/graph_editor_access.h>
#include "editor_ui_test_fixture.h"
#include "isolated_gui_platform.h"
#include "../support/synthetic_capture.h"
#include <core_app/core_application.h>
#include <core_app/numeric_full_comparison.h>
#include <core_app/rhythm_comparison_view.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <control/numeric_desktop_host.h>
#include <barelief/ui_text.h>
#include <QAction>
#include <QTreeWidget>
#include <QPlainTextEdit>
#include <QImage>
#include <QRawFont>
#include <QDir>
#include <QTemporaryDir>
#include <QStatusBar>
#include <QtTest/QSignalSpy>
#include <array>
#include <cstdio>
#include <stdexcept>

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
    require(fence.observe(first.stamp)==Fence::Event::Reset,"First observed discontinuous frame must invalidate pending windows");
    for(int sibling=0;sibling<585;++sibling)require(fence.observe(first.stamp)==Fence::Event::Accept,"Sibling deliveries must not repeat the same source reset");
    auto next=snapshot_result(13,"Available");require(fence.observe(next.stamp)==Fence::Event::Accept,"Continuous following frame must retain snapshots");
    require(fence.observe(first.stamp)==Fence::Event::Stale,"A late old discontinuity must not erase a newer window");
    next.stamp.producer_epoch=4;require(fence.observe(next.stamp)==Fence::Event::Reset,"New producer epoch must reset pending windows");
    require(fence.observe(first.stamp)==Fence::Event::Stale,"Old source epochs must not republish after reset");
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

void verify_catalog_rows(core_app::RhythmComparisonView& view) {
    const auto catalog=full_comparison::make();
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
void verify_method_receipts(core_app::RhythmComparisonView& view) {
    const bool complete=editor_ui_test_fixture::wait_until([&]{return pending_methods(view).isEmpty();},10000);
    if(!complete)std::fprintf(stderr,"Methods without actual GUI output receipt: %s\n",qPrintable(pending_methods(view).join(", ")));
    require(complete,"Every catalog method must receive an actual output/status publication");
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

core_app::RhythmComparisonView* activate_comparison(CoreApplication& app,MainWindow& window) {
    require(editor_ui_test_fixture::wait_until([&]{return app.presenter().client().snapshot().graph_revision>0 && !app.presenter().graph_request_pending();},10000),"Startup ready");
    auto* action=window.findChild<QAction*>("example-full-comparison");require(action && action->isEnabled(),"FullComparison menu action missing");
    auto& host=dynamic_cast<pipeline::NumericDesktopHost&>(app.presenter().client());
    auto* engine=host.local_engine();QSignalSpy applied(&app.presenter(),&GuiPresenter::graph_apply_finished);action->trigger();
    const bool completed=editor_ui_test_fixture::wait_until([&]{return !applied.isEmpty();},20000);
    if(!completed)report_apply_timeout(app,window);
    require(completed,"FullComparison Apply must finish");
    if(!applied.last()[1].toBool())std::fprintf(stderr,"FullComparison rejected: %s\n",qPrintable(applied.last()[2].toString()));
    require(applied.last()[1].toBool(),"FullComparison graph must prepare in GUI profile");
    require(host.local_engine()==engine,"Comparison must reuse the existing processing engine");
    auto* view=dynamic_cast<core_app::RhythmComparisonView*>(window.findChild<QDialog*>("fullComparisonView"));
    require(view && view->isVisible(),"FullComparison view missing");return view;
}

void verify_live_view(CoreApplication& app) {
    auto* window=editor_ui_test_fixture::main_window(require);auto* view=activate_comparison(app,*window);
    verify_catalog_rows(*view);
    auto* tree=view->findChild<QTreeWidget*>("rhythmComparisonMethods");
    verify_method_receipts(*view);
    require(editor_ui_test_fixture::wait_until([&]{return view->observer_received();},10000),"Compact observer must receive a real512-row-capacity96-columnUInt8 history row");
    std::printf("GUI catalog receipts: methods=%zu comparison_demand=%zu compact_observer=512x96/UInt8 actual_row\n",view->method_count(),view->demanded_endpoint_count());
    const auto directory=qEnvironmentVariable("BARELIEF_COMPARISON_RENDER_DIR");
    if(!directory.isEmpty())require(QDir().mkpath(directory),"Create isolated renderer evidence directory");
    for(const auto& theme:{QStringLiteral("light"),QStringLiteral("dark")})render_theme(*view,theme,directory);
    const auto rows=tree->topLevelItemCount();view->hide();QCoreApplication::processEvents();view->show();
    require(tree->topLevelItemCount()==rows,"Visibility must preserve every method row");
    view->clear_values();verify_catalog_rows(*view);view->close();QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
}
}

int main() {
    if(!test_fixture::isolated_gui_platform())return 2;
    try {
        QTemporaryDir directory;require(directory.isValid(),"Isolated comparison project directory");
        auto path=directory.filePath("project.json").toLocal8Bit();char name[]="full_comparison_gui_tests",option[]="--config";
        char* argv[]={name,option,path.data(),nullptr};int argc=3;
        CoreApplication app(argc,argv,test_fixture::synthetic_capture_factory(true));
        require(test_fixture::isolated_gui_platform(),"Comparison smoke requires the isolated offscreen platform");
        verify_value_states();verify_snapshot_pairing();verify_snapshot_source_fence();verify_snapshot_pair_ordering();verify_selected_editor_profile(app);verify_live_view(app);return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
