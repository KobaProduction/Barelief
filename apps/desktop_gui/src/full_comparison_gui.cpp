// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_gui.h"
#include <core_app/numeric_full_comparison.h>
#include <core_app/numeric_snapshot_extent.h>
#include <core_app/rhythm_comparison_view.h>
#include <core_app/gui_presenter.h>
#include <core_app/main_window.h>
#include <barelief/ui_text.h>
#include <core/telemetry.h>
#include <QAction>
#include <QMenu>
#include <QStatusBar>

namespace {
pipeline::EndpointIdentity endpoint(const std::string& graph,rhythm_frontend::Port port) {
    return {graph,port.node,pipeline::PortDirection::Output,port.port};
}
core_app::RhythmComparisonOutput output_view(const std::string& graph,const full_comparison::Output& output) {
    return {QString::fromStdString(output.key),QString::fromStdString(output.semantic),
        QString::fromStdString(output.policy),QString::fromStdString(output.time_basis),QString::fromStdString(output.unit),
        endpoint(graph,output.port),output.scalar_index,endpoint(graph,output.snapshot),endpoint(graph,output.gate),output.event_offset_seconds};
}
core_app::RhythmComparisonMethod method_view(const std::string& graph,const full_comparison::Method& method) {
    core_app::RhythmComparisonMethod result{QString::fromStdString(method.family),QString::fromStdString(method.variant),
        QString::fromStdString(method.label),QString::fromStdString(method.confidence_meaning),QString::fromStdString(method.configuration),{},method.tempo_supported};
    for(const auto& output:method.outputs)result.outputs.push_back(output_view(graph,output));
    return result;
}
QString configuration_text(const full_comparison::Config& config) {
    const auto& frontend=config.frontend;
    return QStringLiteral("source_rate=%1 Hz; analysis_rate=%2 Hz; FFT=%3; hop=%4; window=%5; periodic=%6; snapshot_refresh=%7 s; observer=%8; frontend_rate=%9 Hz")
        .arg(config.source_rate).arg(double(frontend.sample_rate)/frontend.hop_samples).arg(frontend.fft_size).arg(frontend.hop_samples)
        .arg(QString::fromStdString(frontend.window_function)).arg(frontend.periodic).arg(frontend.grid_refresh_seconds).arg(config.observer).arg(frontend.sample_rate);
}
bool snapshot_shape(const pipeline::SessionFrameDescription& shape) {
    if(shape.shape!=pipeline::SessionFrameShape::Vector && shape.shape!=pipeline::SessionFrameShape::Matrix)return false;
    const auto& axis=shape.axes[0];
    return axis.mode==pipeline::SessionCoordinateMode::ExplicitFloat64LE && axis.unit==pipeline::SessionNumericUnit::Seconds;
}
std::optional<core_app::RhythmComparisonWindow> snapshot_window(const pipeline::DeliveredNumericFrame& frame,
    const rhythm_frontend::Profile& profile) {
    if(frame.status!=pipeline::SessionStatus::ok)return {};
    auto stamp=frame.frame.stamp();if(!stamp.available)return {};
    const auto shape=frame.frame.description();
    if(!shape || !snapshot_shape(*shape))return {};
    rhythm_frontend::SnapshotExtent extent;
    if(!rhythm_frontend::snapshot_extent(shape->axes[0].explicit_coordinates,shape->extents[0],profile,extent))return {};
    stamp.stream_id={};
    return core_app::RhythmComparisonWindow{stamp,frame.delivery,extent.origin_seconds,extent.frame_grid_end_seconds,extent.processed_until_seconds,extent.frames};
}
core_app::RhythmComparisonCatalog catalog_view(const full_comparison::Composition& composition,const std::string& graph) {
    const auto& config=composition.configuration;
    core_app::RhythmComparisonCatalog result;
    result.configuration=configuration_text(config);result.observer=endpoint(graph,composition.observer.history);
    result.snapshot_window=[profile=config.frontend](const auto& frame){return snapshot_window(frame,profile);};
    for(const auto& method:composition.methods)result.methods.push_back(method_view(graph,method));
    return result;
}
void open_comparison(GuiPresenter& presenter,MainWindow* parent,const FullComparisonLoader& load) {
    BARELIEF_PROFILE_FUNCTION();
    if(presenter.graph_request_pending()){
        parent->statusBar()->showMessage(ui::text("Wait for the current scheme update"),5000);
        return;
    }
    full_comparison::Config config;
    config.librosa.power_of_two_acf=true;
    config.librosa.reuse_pulse_windows=true;
    auto composition=full_comparison::make(config);
    const auto graph=presenter.graph_id().toStdString();
    auto catalog=catalog_view(composition,graph);
    load(full_comparison::finish_example(std::move(composition)),[&presenter,parent,catalog=std::move(catalog)]() mutable {
        parent->show_rhythm_comparison(new core_app::RhythmComparisonView(std::move(catalog),presenter,parent));
    });
}
}
void add_full_comparison_action(QMenu* menu,QAction* anchor,GuiPresenter& presenter,MainWindow* parent,
    FullComparisonLoader load) {
    auto* action=new QAction(menu);action->setObjectName("example-full-comparison");
    ui::bind(action,"text","FullComparison");menu->insertAction(anchor,action);
    QObject::connect(action,&QAction::triggered,parent,[&presenter,parent,load=std::move(load)]{open_comparison(presenter,parent,load);});
}
