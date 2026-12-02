#include <application/editor_contracts.h>
#include "core_app/main_window.h"
#include <core/performance.h>
#include "core_app/graph_panel.h"
#include <core_app/plot_composition.h>
#include "core_app/settings_widget.h"
#include "core_app/scheme_editor/audio_node_model.h"
#include "core_app/scheme_editor/presentation_labels.h"
#include "barelief/surface_settings.h"
#include "barelief/ui_text.h"
#include "barelief/charts/line.h"
#include "barelief/charts/freq.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QScreen>
#include <QHash>
#include <QStatusBar>
#include <algorithm>
#include <utility>
#include <cmath>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/editor_widget.h>
#include <QLabel>
#include <QLayout>
#include <DockAreaWidget.h>
#include <barelief/numeric_metrics_view.h>

Q_DECLARE_LOGGING_CATEGORY(core_app_window)

namespace {
bool scalar_view_kind(std::string_view kind) {
    const auto id=application::editor_graph::node_kind(kind);
    return id && application::editor_graph::is_scalar_view(*id);
}
void refresh_plot_descriptor(GraphPanel* panel,const presentation::PlotDescriptor& descriptor,const QJsonObject& preferences){
    if(!panel)return;
    const auto capabilities=presentation::plot_capabilities(descriptor);
    const bool sameCapabilities=panel->modes()==capabilities.modes && panel->audio_scales()==capabilities.audio_scales;
    const bool samePreferences=panel->property("restoredViewPreferences").toJsonObject()==preferences;
    if(sameCapabilities && samePreferences)return;
    panel->setProperty("restoredViewPreferences",QVariant::fromValue(preferences));
    panel->set_plot_capabilities(capabilities);
    panel->restore_presentation(preferences);
}
QString joined_surface_errors(const QMap<QString,QString>& errors) {
    QString text;
    bool first = true;
    for (const auto& error : errors) {
        if (!first) text += QStringLiteral(" \u00b7 ");
        text += error;
        first = false;
    }
    return text;
}
}

QString MainWindow::ensure_node_view(int node, const QString &kind, const QString &device, const QString &graph,
                                     bool open, int instance, const application::editor_graph::ConfiguredProcessingNode *configured) {
    if (!numeric_editor::is_graph_view(kind)) return {};
    QJsonArray identity{device, graph, node};
    if (instance) identity.append(instance);
    const auto key = QString::fromLatin1(QJsonDocument(identity).toJson(QJsonDocument::Compact).toHex());
    const bool existing = _node_views.contains(key);
    NodeView view{node, device, graph, kind};
    auto *dock = prepare_node_view_dock(key, kind, node, instance, existing);
    view.dock = dock;
    auto preferences = prepare_node_view_preferences(key, kind, instance);
    return install_node_view_renderer(view,key,kind,open,configured,existing,std::move(preferences));
}

QString MainWindow::install_node_view_renderer(NodeView view,const QString& key,const QString& kind,
    bool open,const application::editor_graph::ConfiguredProcessingNode *configured,bool existing,QJsonObject preferences) {
    auto *dock = view.dock;
    if (existing && _node_views[key].kind == kind) {
        const auto descriptor = presentation::plot_descriptor_from_preferences(
            preferences, numeric_editor::plot_descriptor_for_kind(kind));
        refresh_plot_descriptor(qobject_cast<GraphPanel *>(dock->widget()), descriptor, preferences);
        return key;
    }
    return install_new_node_view(std::move(view),key,kind,open,configured,existing,std::move(preferences));
}
QString MainWindow::install_new_node_view(NodeView view,const QString& key,const QString& kind,
    bool open,const application::editor_graph::ConfiguredProcessingNode *configured,bool existing,QJsonObject preferences) {
    auto* dock=view.dock;
    if (existing) {
        delete dock->takeWidget();
        _surface_errors.remove(key);
    }
    auto *panel = create_node_view_panel(view, key, kind, preferences, configured);
    bind_node_view_panel(panel, key);
    dock->setWidget(panel);
    install_graph_name_control(dock);
    _node_views[key] = view;
    initialize_node_view_surface(dock, key);
    if (existing) {
        panel->set_render_visible(graph_subscription_exposed(key));
        schedule_workspace_reconciliation();
        return key;
    }
    place_new_node_view(dock, key, view.device, view.graph, view.node, kind, open, preferences);
    return key;
}
static void retire_incompatible_renderer_preferences(QJsonObject& preferences,const QString& kind,const QStringList& modes) {
    const auto previous = preferences.value("kind").toString();
    if(previous.isEmpty() || previous==kind || numeric_editor::plot_descriptor_for_kind(previous).modes==modes)return;
    preferences.remove("plot_modes");
    preferences.remove("plot_specialization");
    preferences.remove("plot_category_path");
    if(!modes.contains(preferences.value("display_mode").toString()))preferences.remove("display_mode");
}
QJsonObject MainWindow::prepare_node_view_preferences(const QString& key,const QString& kind,int instance) {
    auto preferences = _application.state().file_configs.ui.graph_views.value(key).toObject();
    const auto catalogue = numeric_editor::plot_descriptor_for_kind(kind);
    retire_incompatible_renderer_preferences(preferences,kind,catalogue.modes);
    preferences["kind"] = kind;
    preferences["instance"] = instance;
    auto descriptor = presentation::plot_descriptor_from_preferences(preferences, catalogue);
    if (!preferences.contains("plot_category_path") && descriptor.audio_scales && !catalogue.audio_scales)
        descriptor.category_path = {"Graphs", "Audio", "Signals"};
    const auto explicit_descriptor = presentation::plot_descriptor_preferences(descriptor);
    for (auto it = explicit_descriptor.begin(); it != explicit_descriptor.end(); ++it)
        preferences[it.key()] = it.value();
    _application.state().file_configs.ui.graph_views[key] = preferences;
    // Renderer choice is a view preference, never a numeric semantic type.
    if (kind == "SpectrogramView" && !preferences.contains("display_mode"))
        preferences["display_mode"] = "surface3d";
    return preferences;
}

WorkspaceDock *MainWindow::prepare_node_view_dock(const QString& key,const QString& kind,
                                                    int node,int instance,bool existing) {
    auto *dock = existing ? _node_views[key].dock :
        new WorkspaceDock(AudioNodeModel::default_caption(kind) + " #" + QString::number(node), this);
    dock->setProperty("graphKind", kind);
    dock->setProperty("graphViewKey", key);
    dock->setObjectName("nodeView_" + key);
    dock->setProperty("graphNode", node);
    dock->setProperty("viewInstance", instance);
    if (!existing) setup_graph_dock_controls(dock);
    refresh_graph_title(dock);
    return dock;
}

GraphPanel *MainWindow::create_node_view_panel(NodeView& view,const QString& key,const QString& kind,
    const QJsonObject& preferences,const application::editor_graph::ConfiguredProcessingNode*) {
    view.chart = new LineChartView;
    view.chart->setTitle({});
    view.chart->set_range(-1, 1);
    view.chart->set_auto_resizing(true);
    view.chart->set_auto_gain(true, 1, -1);
    const auto descriptor = presentation::plot_descriptor_from_preferences(
        preferences, numeric_editor::plot_descriptor_for_kind(kind));
    const auto settledExposure=[dock=QPointer<WorkspaceDock>(view.dock)] {
        return settled_graph_exposure(dock.data());
    };
    auto *panel = new GraphPanel(key, view.chart, preferences, view.dock, nullptr,
                                 presentation::plot_capabilities(descriptor),settledExposure);
    panel->set_render_fps(_render_fps);
    view.chart->set_render_fps(_render_fps);
    return panel;
}

void MainWindow::bind_node_view_panel(GraphPanel *panel,const QString& key) {
    connect(panel, &GraphPanel::renderer_changed, this, [this, panel, key] {
        on_node_renderer_changed(panel,key);
    });
    connect(panel, &GraphPanel::channel_requested, this,
            [this, key](int plane) { select_numeric_plane(key, std::size_t(std::max(0, plane))); });
    connect(panel, &GraphPanel::presentation_changed, this, [this](const QString& id,const QJsonObject& updates) {
        update_node_view_preferences(id,updates);
    });
}

void MainWindow::on_node_renderer_changed(GraphPanel *panel,const QString& key) {
    if (auto *surface = panel->active_spectrogram()) {
        if (!surface->property("numericCompositionConnected").toBool()) {
            surface->setProperty("numericCompositionConnected", true);
            connect_surface_status(surface,key);
        }
        surface->set_camera_controls(_application.state().file_configs.ui.camera_controls);
        surface->set_surface_settings(SurfaceSettings::effective(
            _application.state().file_configs.ui.graph_rendering,
            _application.state().file_configs.ui.graph_views.value(key).toObject()));
    }
    schedule_workspace_reconciliation();
    request_view_render(key);
}

void MainWindow::update_node_view_preferences(const QString& key,const QJsonObject& updates) {
    auto preferences = _application.state().file_configs.ui.graph_views[key].toObject();
    const auto before=preferences;
    for (auto it = updates.begin(); it != updates.end(); ++it)
        preferences[it.key()] = it.value();
    if(preferences==before)return;
    _application.state().file_configs.ui.graph_views[key] = preferences;
    // Camera navigation is retained in memory and persisted with Save/close.
    if(updates.size()==1 && updates.contains("camera"))return;
    request_view_render(key);
    _workspace_save_timer.start();
}

void MainWindow::initialize_node_view_surface(WorkspaceDock *dock,const QString& key) {
    auto *panel = qobject_cast<GraphPanel *>(dock->widget());
    auto *surface = panel ? panel->active_spectrogram() : nullptr;
    if (!surface) return;
    surface->setProperty("numericCompositionConnected", true);
    connect_surface_status(surface, key);
    surface->set_camera_controls(_application.state().file_configs.ui.camera_controls);
}

void MainWindow::place_new_node_view(WorkspaceDock *dock,const QString& key,const QString& device,
    const QString& graph,int node,const QString& kind,bool open,QJsonObject preferences) {
    update_graph_exposure(dock, false);
    connect(dock, &WorkspaceDock::visibilityChanged, this, &MainWindow::schedule_workspace_reconciliation);
    place_graph_tab(dock);
    const auto selected_graph = _view_draft ? QString::fromStdString(_view_draft->graph_id) : _application.graph_id();
    dock->toggleView(device == _application.device_id() && graph == selected_graph &&
                     preferences.value("open").toBool(open));
    preferences["device"] = device;
    preferences["graph"] = graph;
    preferences["node"] = node;
    preferences["kind"] = kind;
    preferences["open"] = !dock->isClosed();
    _application.state().file_configs.ui.graph_views[key] = preferences;
    connect(dock, &WorkspaceDock::viewToggled, this,
            [this, key](bool) { record_node_view_visibility(key); });
}

void MainWindow::record_node_view_visibility(const QString& key) {
    if (_restoring_layout) return;
    project_node_open(key,!_node_views[key].dock->isClosed());
    schedule_workspace_reconciliation();
    _workspace_save_timer.start();
}

void MainWindow::restore_node_views(const application::editor_graph::NumericProcessingGraph* supplied) {
    application::editor_graph::NumericProcessingGraph draft;
    if (!supplied) {
        auto *model = dynamic_cast<NumericEditorGraphModel *>(_application.state().data_flow_graph.get());
        if (!model) return;
        draft = model->numeric_graph();
        supplied = &draft;
    }
    const auto preferences = _application.state().file_configs.ui.graph_views;
    for (auto it = preferences.begin(); it != preferences.end(); ++it)
        restore_saved_node_view(it.key(), it.value().toObject(), *supplied);
}
void MainWindow::restore_saved_node_view(const QString& key,const QJsonObject& preferences,
    const application::editor_graph::NumericProcessingGraph& graph) {
    if (preferences.contains("legacy_panel") || !preferences.contains("node") || !preferences.contains("kind"))
        return;
    if (preferences.value("device").toString() != _application.device_id() ||
        preferences.value("graph").toString() != QString::fromStdString(graph.graph_id)) return;
    const auto found = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const auto& node) {
        return node.id == preferences.value("node").toInt() &&
               numeric_editor::is_graph_view(QString::fromStdString(node.kind));
    });
    if (found == graph.nodes.end() || preferences.value("kind").toString() != QString::fromStdString(found->kind)) {
        auto stale = preferences;
        stale["open"] = false;
        _application.state().file_configs.ui.graph_views[key] = stale;
        return;
    }
    const int instance = preferences.value("instance").toInt();
    _next_view_instance = std::max(_next_view_instance, instance + 1);
    ensure_node_view(preferences.value("node").toInt(), QString::fromStdString(found->kind),
                     preferences.value("device").toString(), preferences.value("graph").toString(),
                     false, instance, &*found);
}

void MainWindow::reset_numeric_view_endpoints() {
    for (const auto docks=graph_docks(); auto *dock:docks) dock->setProperty("numericEndpoint",QVariant{});
}
void MainWindow::sync_node_view_graphs(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool applied) {
    restore_node_views(&graph);
    reset_numeric_view_endpoints();
    const auto previous=_active_node_views;
    _active_node_views.clear();
    rebuild_node_view_bindings(graph,runtime_graph,applied);
    complete_node_view_sync(previous);
}
void MainWindow::sync_node_views() {
    BARELIEF_PROFILE_FUNCTION();
    const auto& applied=_application.applied_numeric_graph();
    if(_view_draft && _view_draft_device!=_application.device_id())_view_draft.reset();
    if(!applied && !_view_draft){retire_node_view_session();return;}
    const application::editor_graph::NumericProcessingGraph empty;
    const auto& runtime_graph=applied?*applied:empty;
    if(!_restoring_preset)update_view_draft();
    const auto& graph=_view_draft?*_view_draft:runtime_graph;
    sync_node_view_graphs(graph,runtime_graph,bool(applied));
}

void MainWindow::rebuild_node_view_bindings(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available) {
    BARELIEF_PROFILE_FUNCTION();
    QSet<QString> used;
    QMap<QString, NumericBinding> bindings;
    bind_primary_node_views(graph, runtime_graph, runtime_available, used, bindings);
    refresh_additional_node_views(graph);
    bind_additional_node_views(graph, runtime_graph, runtime_available, bindings);
    hide_unused_fixed_views(used);
    const auto targets = numeric_view_targets();
    sync_metric_bindings(graph, runtime_graph, runtime_available, targets, bindings);
    clear_unbound_view_targets(targets, bindings);
    sync_numeric_bindings(graph, runtime_graph, runtime_available, std::move(bindings));
}

void MainWindow::complete_node_view_sync(const QMap<int,QString>& previous) {
    refresh_graph_navigation(previous);
    if(_restoring_preset)return;
    apply_surface_settings();
    _numeric_render_dirty=true;
    schedule_workspace_reconciliation();
}
void MainWindow::retire_node_view_session() {
    reset_numeric_view_endpoints();
    const auto previous = _active_node_views;
    clear_node_views();
    release_node_view_bindings();
    _metric_bindings.clear();
    _numeric_bindings.clear();
    _view_axis_bindings.clear();
    _active_node_views.clear();
    refresh_graph_navigation(previous);
    schedule_workspace_reconciliation();
}
void MainWindow::release_node_view_bindings() {
    for (const auto& binding : std::as_const(_numeric_bindings)) _numeric_views.unbind(binding.endpoint, binding.plane);
    for (const auto& ports : std::as_const(_metric_bindings))
        for (const auto& binding : ports) _numeric_views.unbind(binding.endpoint, binding.plane);
}

void MainWindow::update_view_draft() {
    if (!_view_draft) return;
    auto *editor = data_flow_editor();
    if (!editor) return;
    application::editor_graph::NumericProcessingGraph current;
    if (editor->numeric_view_draft(current)) _view_draft = std::move(current);
}

bool MainWindow::admits_view_binding(const NumericBinding& binding,const application::editor_graph::ProcessingPort& shown,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available) const {
    if (!runtime_available || runtime_graph.graph_id != binding.endpoint.graph_id) return false;
    const auto node = std::find_if(runtime_graph.nodes.begin(), runtime_graph.nodes.end(), [&](const auto& candidate) {
        return candidate.id == binding.endpoint.node;
    });
    if (node == runtime_graph.nodes.end()) return false;
    const auto& ports = binding.endpoint.direction == pipeline::PortDirection::Input ? node->inputs : node->outputs;
    const auto port = std::find_if(ports.begin(), ports.end(), [&](const auto& candidate) {
        return candidate.id == binding.endpoint.port;
    });
    if(port==ports.end())return false;
    const auto actual=port->contract.view();
    const auto* numeric=std::get_if<application::editor_numeric::NumericContract>(&actual);
    return numeric && presentation::accepts_plot_contract(node->kind,*numeric) &&
        application::editor_numeric::same_contract(actual,shown.contract.view());
}

void MainWindow::bind_primary_node_views(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QSet<QString>& used,QMap<QString,NumericBinding>& bindings) {
    const QMap<QString,QString> fixed_views{{"AudioView","rawSamples"},{"WindowView","windowSignal"},
        {"WindowedView","windowedSignal"},{"WindowFunctionView","windowFunction"},
        {"FFTView","fft"},{"MelView","mel"},{"SpectrogramView","spectrogram"}};
    for (const auto& node : graph.nodes)
        bind_primary_node_view(node,graph,runtime_graph,runtime_available,fixed_views,used,bindings);
}

void MainWindow::bind_primary_node_view(const application::editor_graph::ConfiguredProcessingNode& node,
    const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::NumericProcessingGraph& runtime_graph,
    bool runtime_available,const QMap<QString,QString>& fixed_views,
    QSet<QString>& used,QMap<QString,NumericBinding>& bindings) {
    const auto node_kind = application::editor_graph::node_kind(node.kind);
    if (!node_kind || !application::editor_graph::is_view(*node_kind) || node.inputs.empty()) return;
    application::editor_graph::ResolvedProcessingNode resolved;
    if (!application::editor_graph::resolve_processing_node(node,numeric_editor::limits(),resolved) ||
        resolved.role != application::editor_graph::NodeRole::Sink) return;
    const QString kind = QString::fromStdString(node.kind);
    QString key = fixed_views.value(kind);
    if (key.isEmpty() || used.contains(key))
        key = ensure_node_view(node.id,kind,_application.device_id(),
                               QString::fromStdString(graph.graph_id),false,0,&node);
    used.insert(key);
    _active_node_views[node.id] = key;
    auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
    if (dock) dock->setProperty("graphNode",int(node.id));
    add_primary_binding(node,graph,runtime_graph,runtime_available,key,kind,bindings);
}
void MainWindow::add_primary_binding(const application::editor_graph::ConfiguredProcessingNode& node,
    const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::NumericProcessingGraph& runtime_graph,
    bool runtime_available,const QString& key,const QString& kind,QMap<QString,NumericBinding>& bindings) {
    const auto prefs = _application.state().file_configs.ui.graph_views.value(key).toObject();
    NumericBinding binding{{graph.graph_id,node.id,pipeline::PortDirection::Input,node.inputs.front().id},
        std::size_t(std::max(0,prefs["plane"].toInt())),_application.device_id()};
    if (!scalar_view_kind(node.kind) && admits_view_binding(binding,node.inputs.front(),runtime_graph,runtime_available))
        bindings[key] = binding;
}

void MainWindow::refresh_additional_node_views(const application::editor_graph::NumericProcessingGraph& graph) {
    // Renderer installation can update the live map; retain the original key order.
    const auto views = _node_views;
    for (auto it = views.cbegin(); it != views.cend(); ++it) {
        const auto view = _node_views[it.key()];
        if (view.device != _application.device_id() ||
            view.graph != QString::fromStdString(graph.graph_id)) continue;
        const auto node = std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate) {
            return candidate.id == view.node;
        });
        if (node == graph.nodes.end()) continue;
        ensure_node_view(view.node,QString::fromStdString(node->kind),view.device,view.graph,false,
                         view.dock->property("viewInstance").toInt(),&*node);
    }
}

void MainWindow::bind_additional_node_views(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QMap<QString,NumericBinding>& bindings) {
    for (auto it = _node_views.begin(); it != _node_views.end(); ++it)
        bind_additional_node_view(it.key(),it.value(),graph,runtime_graph,runtime_available,bindings);
}

void MainWindow::bind_additional_node_view(const QString& key,const NodeView& view,
    const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::NumericProcessingGraph& runtime_graph,
    bool runtime_available,QMap<QString,NumericBinding>& bindings) {
    if (view.device != _application.device_id() ||
        view.graph != QString::fromStdString(graph.graph_id)) return;
    const auto node = std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate) {
        return candidate.id == view.node;
    });
    if (node == graph.nodes.end() || !numeric_editor::is_graph_view(QString::fromStdString(node->kind))) {
        view.dock->toggleView(false);
        return;
    }
    if (bindings.contains(key) || scalar_view_kind(node->kind)) return;
    add_additional_binding(key,view,*node,graph,runtime_graph,runtime_available,bindings);
}
void MainWindow::add_additional_binding(const QString& key,const NodeView& view,
    const application::editor_graph::ConfiguredProcessingNode& node,const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QMap<QString,NumericBinding>& bindings) {
    const auto binding = additional_view_binding(key,view,node,graph);
    if (!binding) return;
    const auto& ports = binding->endpoint.direction == pipeline::PortDirection::Input ?
        node.inputs : node.outputs;
    const auto selected = std::find_if(ports.begin(),ports.end(),[&](const auto& port) {
        return port.id == binding->endpoint.port;
    });
    if (admits_view_binding(*binding,*selected,runtime_graph,runtime_available))
        bindings[key] = *binding;
    if (!_active_node_views.contains(node.id)) _active_node_views[node.id] = key;
}

std::optional<MainWindow::NumericBinding> MainWindow::additional_view_binding(const QString& key,
    const NodeView& view,const application::editor_graph::ConfiguredProcessingNode& node,
    const application::editor_graph::NumericProcessingGraph& graph) const {
    application::editor_graph::ResolvedProcessingNode resolved;
    if (!application::editor_graph::resolve_processing_node(node,numeric_editor::limits(),resolved)) return std::nullopt;
    const auto direction = resolved.role == application::editor_graph::NodeRole::Sink ?
        application::editor_graph::PortDirection::Input : application::editor_graph::PortDirection::Output;
    const auto& ports = direction == application::editor_graph::PortDirection::Input ? node.inputs : node.outputs;
    if (ports.empty()) return std::nullopt;
    const auto prefs = _application.state().file_configs.ui.graph_views.value(key).toObject();
    const auto port_id = std::uint16_t(prefs.value("port").toInt(ports.front().id));
    const auto selected = std::find_if(ports.begin(),ports.end(),[&](const auto& port) {
        return port.id == port_id;
    });
    if (selected == ports.end()) return std::nullopt;
    NumericBinding binding{{graph.graph_id,node.id,pipeline::PortDirection(direction),port_id},
        std::size_t(std::max(0,prefs["plane"].toInt())),view.device};
    return binding;
}

void MainWindow::hide_unused_fixed_views(const QSet<QString>& used) {
    for (auto it = _panels.begin(); it != _panels.end(); ++it) {
        if (it.key() == "dataFlow" || used.contains(it.key())) continue;
        it.value()->toggleView(false);
        it.value()->setProperty("graphNode",QVariant{});
    }
}

QSet<QString> MainWindow::numeric_view_targets() const {
    QSet<QString> targets;
    for (auto it = _node_views.cbegin(); it != _node_views.cend(); ++it) targets.insert(it.key());
    for (auto it = _panels.cbegin(); it != _panels.cend(); ++it)
        if (it.key() != "dataFlow") targets.insert(it.key());
    return targets;
}

void MainWindow::configure_metric_view(const QString& key,const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QMap<QString,QList<NumericBinding>>& metric_bindings) {
    auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
    auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
    if (!panel || !panel->metrics_view()) return;
    const auto node = std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate) {
        return candidate.id == dock->property("graphNode").toUInt();
    });
    if (node != graph.nodes.end() && scalar_view_kind(node->kind)) {
        configure_scalar_metric_view(panel,key,*node,graph,runtime_graph,runtime_available,metric_bindings);
        return;
    }
    panel->metrics_view()->set_inputs({});
}

void MainWindow::configure_scalar_metric_view(GraphPanel *panel,const QString& key,
    const application::editor_graph::ConfiguredProcessingNode& node,const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QMap<QString,QList<NumericBinding>>& metric_bindings) {
    QList<NumericMetricsView::Input> inputs;
    const auto presentation = _application.state().data_flow_graph ?
        _application.state().data_flow_graph->delegateModel<AudioNodeModel>(node.id) : nullptr;
    const auto options = presentation ? presentation->presentation().value("scalar_inputs").toObject() : QJsonObject{};
    for (const auto& port : node.inputs) {
        const auto configured = options.value(QString::number(port.id)).toObject();
        if (!configured.value("enabled").toBool(true)) continue;
        const auto name = numeric_editor::presentation_label(configured);
        inputs.push_back({port.id,name});
        NumericBinding binding{{graph.graph_id,node.id,pipeline::PortDirection::Input,port.id},
            0,_application.device_id()};
        if (admits_view_binding(binding,port,runtime_graph,runtime_available))
            metric_bindings[key].push_back(binding);
    }
    panel->metrics_view()->set_inputs(inputs);
    mark_unavailable_metric_inputs(panel,key,inputs,metric_bindings);
}
void MainWindow::mark_unavailable_metric_inputs(GraphPanel *panel,const QString& key,
    const QList<NumericMetricsView::Input>& inputs,QMap<QString,QList<NumericBinding>>& metric_bindings) {
    for (const auto& input : inputs) {
        const auto& ports = metric_bindings[key];
        if (std::none_of(ports.cbegin(),ports.cend(),[&](const auto& binding) {
            return binding.endpoint.port == input.port;
        })) panel->metrics_view()->set_unavailable(input.port);
    }
}

bool MainWindow::has_metric_binding(const NumericBinding& candidate,
    const QMap<QString,QList<NumericBinding>>& bindings) const {
    for (const auto& ports : bindings)
        for (const auto& binding : ports)
            if (binding.endpoint == candidate.endpoint && binding.plane == candidate.plane) return true;
    return false;
}

void MainWindow::release_old_metric_bindings(const QMap<QString,QList<NumericBinding>>& metric_bindings,
    const QMap<QString,NumericBinding>& bindings) {
    for (const auto& ports : std::as_const(_metric_bindings)) {
        for (const auto& old : ports) {
            const bool in_views = std::any_of(bindings.cbegin(),bindings.cend(),[&](const auto& binding) {
                return binding.endpoint == old.endpoint && binding.plane == old.plane;
            });
            if (!has_metric_binding(old,metric_bindings) && !in_views)
                _numeric_views.unbind(old.endpoint,old.plane);
        }
    }
}

void MainWindow::publish_metric_bindings() {
    for (const auto& ports : std::as_const(_metric_bindings))
        for (const auto& binding : ports) _numeric_views.bind(binding.endpoint,binding.plane);
    for (auto it = _metric_bindings.cbegin(); it != _metric_bindings.cend(); ++it) {
        if (it.value().isEmpty()) continue;
        auto *dock = _node_views.contains(it.key()) ? _node_views[it.key()].dock : _panels.value(it.key());
        const auto& binding = it.value().front();
        if (dock) dock->setProperty("numericEndpoint",QVariantMap{
            {"graph",QString::fromStdString(binding.endpoint.graph_id)},{"device",binding.device},
            {"node",int(binding.endpoint.node)},{"direction","input"},
            {"port",int(binding.endpoint.port)},{"plane",qulonglong(binding.plane)}});
    }
}

void MainWindow::sync_metric_bindings(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    const QSet<QString>& targets,const QMap<QString,NumericBinding>& bindings) {
    QMap<QString,QList<NumericBinding>> metric_bindings;
    for (const auto& key : targets)
        configure_metric_view(key,graph,runtime_graph,runtime_available,metric_bindings);
    release_old_metric_bindings(metric_bindings,bindings);
    _metric_bindings = std::move(metric_bindings);
    publish_metric_bindings();
}

void MainWindow::clear_unbound_view_targets(const QSet<QString>& targets,
    const QMap<QString,NumericBinding>& bindings) {
    BARELIEF_PROFILE_FUNCTION();
    for (const auto& key : targets) {
        if (bindings.contains(key) || _metric_bindings.contains(key)) continue;
        clear_unbound_view_target(key);
    }
}
void MainWindow::clear_unbound_view_target(const QString& key) {
    auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
    auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
    if (!panel) return;
    auto target = panel->all_render_targets();
    presentation::NumericViewAdapter::clear_render_target(target);
    if (!panel->active_spectrogram() || !panel->active_spectrogram()->paused())
        target.exact_label->caption("Renderer projection unavailable",{},false,false);
    if (target.spectrogram) target.spectrogram->caption("Renderer projection unavailable",{},false,false);
    if (target.image) target.image->caption("Renderer projection unavailable",{},false,false);
    if (target.pie) target.pie->caption("Renderer projection unavailable",{},false,false);
}

namespace {
bool audio_frequency_view(std::string_view kind) {
    return kind=="FFTView" || kind=="AudioLineView" || kind=="AudioPointView" ||
        kind=="AudioBarView" || kind=="AudioPieView";
}
std::uint64_t first_frequency_bin(const application::editor_graph::ConfiguredProcessingNode& node,
    std::uint16_t port) {
    namespace numeric=application::editor_numeric;
    const auto input=std::find_if(node.inputs.begin(),node.inputs.end(),[port](const auto& candidate) {
        return candidate.id==port;
    });
    if(input==node.inputs.end())return 0;
    const auto contract=input->contract.view();
    const auto* frame=std::get_if<numeric::NumericContract>(&contract);
    if(!frame)return 0;
    const auto& axis=frame->coordinates[0];
    if(axis.mode!=numeric::CoordinateMode::Regular || axis.unit!=numeric::NumericUnit::Hertz ||
        axis.origin.numerator<0 || axis.step.numerator<=0 || !axis.origin.denominator || !axis.step.denominator)return 0;
    const auto index=double(axis.origin.numerator)/double(axis.origin.denominator)*
        (double(axis.step.denominator)/double(axis.step.numerator));
    const auto rounded=std::round(index);
    return rounded<=UINT32_MAX && std::abs(index-rounded)<1e-8?std::uint64_t(rounded):0;
}
bool connected_axis(const application::editor_graph::NumericProcessingGraph& graph,
    const pipeline::EndpointIdentity& endpoint) {
    return std::any_of(graph.edges.begin(),graph.edges.end(),[&](const auto& edge) {
        return edge.to==endpoint.node && edge.input_port==endpoint.port;
    });
}
QJsonObject view_axis_options(QtNodes::DataFlowGraphModel* graph,const pipeline::EndpointIdentity& endpoint,
    std::string_view kind) {
    auto* editor=dynamic_cast<NumericEditorGraphModel*>(graph);
    if(!editor || editor->graph_id()!=endpoint.graph_id)return {};
    const auto* model=editor->delegateModel<AudioNodeModel>(endpoint.node);
    return model && model->numeric_node() && model->numeric_node()->kind==kind?model->presentation():QJsonObject{};
}
std::optional<double> axis_frame_value(const pipeline::DeliveredNumericFrame& frame) {
    if(frame.status!=pipeline::SessionStatus::ok)return {};
    const auto description=frame.frame.description();
    if(!description || description->shape!=pipeline::SessionFrameShape::Scalar || description->planes!=1)return {};
    const auto number=frame.frame.number(0);
    return number?std::optional(std::visit([](auto value){return double(value);},*number)):std::nullopt;
}
}

void MainWindow::apply_view_axis(const QString& key,const ViewAxisBinding& axis) {
    auto *dock=_node_views.contains(key)?_node_views[key].dock:_panels.value(key);
    auto *panel=dock?qobject_cast<GraphPanel*>(dock->widget()):nullptr;
    if(!panel)return;
    const auto value=axis.observed.value_or(axis.fallback);
    if(axis.piano) {
        panel->set_first_midi(unsigned(value));
        return;
    }
    auto grid=axis.grid;
    grid.step=value;
    grid.explicit_input=grid.explicit_input || grid.step>0;
    panel->set_frequency_grid(grid);
}

MainWindow::ViewAxisBinding MainWindow::view_axis_settings(const NumericBinding& binding,
    const application::editor_graph::ConfiguredProcessingNode& node) const {
    ViewAxisBinding axis;
    axis.data_endpoint=binding.endpoint;
    axis.piano=node.kind=="PianoView";
    const auto options=view_axis_options(_application.state().data_flow_graph.get(),binding.endpoint,node.kind);
    axis.fallback=axis.piano?options.value("first_midi").toDouble(21):options.value("bin_hz").toDouble(0);
    axis.grid.explicit_input=node.kind=="FFTView";
    axis.grid.first_bin=std::uint64_t(options.value("first_bin").toDouble(first_frequency_bin(node,binding.endpoint.port)));
    axis.grid.index_title="Frequency bin (X)";axis.grid.coordinate_title="Frequency, Hz (X)";
    return axis;
}
void MainWindow::configure_view_axis(const QString& key,const NumericBinding& binding,
    const application::editor_graph::ConfiguredProcessingNode& node,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool applied,
    const QMap<QString,ViewAxisBinding>& previous_axes) {
    if(node.kind!="PianoView" && !audio_frequency_view(node.kind)){apply_view_axis(key,{});return;}
    auto axis=view_axis_settings(binding,node);
    const pipeline::EndpointIdentity endpoint{binding.endpoint.graph_id,node.id,pipeline::PortDirection::Input,
        axis.piano?application::editor_graph::note_first_input:application::editor_graph::frequency_step_input};
    if(applied && connected_axis(runtime_graph,endpoint)) {
        axis.endpoint=endpoint;
        const auto previous=std::find_if(previous_axes.cbegin(),previous_axes.cend(),[&](const auto& candidate){
            return candidate.endpoint==endpoint && candidate.data_endpoint==axis.data_endpoint && candidate.piano==axis.piano;
        });
        if(previous!=previous_axes.cend())axis.observed=previous->observed;
        _view_axis_bindings.insert(key,axis);
    }
    apply_view_axis(key,axis);
}

void MainWindow::update_view_axis_frame(const QString& key,ViewAxisBinding& axis,
    const pipeline::DeliveredNumericFrame& frame) {
    const auto value=axis_frame_value(frame);
    const bool valid=value && std::isfinite(*value) && *value>=0 &&
        (axis.piano?*value<=127 && std::floor(*value)==*value:*value<=UINT32_MAX);
    const auto observed=valid?value:std::nullopt;
    if(axis.observed==observed)return;
    axis.observed=observed;
    apply_view_axis(key,axis);
    if(graph_subscription_exposed(key))request_numeric_render(axis.data_endpoint);
}
bool MainWindow::consume_view_axis_frame(const pipeline::DeliveredNumericFrame& frame) {
    if(!frame.context || _view_axis_delivery!=frame.delivery)return false;
    bool handled=false;
    for(auto it=_view_axis_bindings.begin();it!=_view_axis_bindings.end();++it) {
        if(it->endpoint!=frame.context->endpoint)continue;
        handled=true;
        update_view_axis_frame(it.key(),*it,frame);
    }
    return handled;
}

void MainWindow::refresh_view_axis_options() {
    const auto& graph=_application.applied_numeric_graph();
    if(!graph)return;
    for(auto it=_numeric_bindings.cbegin();it!=_numeric_bindings.cend();++it) {
        if(it->endpoint.graph_id!=graph->graph_id)continue;
        const auto node=std::find_if(graph->nodes.begin(),graph->nodes.end(),[&](const auto& candidate) {
            return candidate.id==it->endpoint.node;
        });
        if(node==graph->nodes.end() || (node->kind!="PianoView" && !audio_frequency_view(node->kind)))continue;
        configure_view_axis(it.key(),*it,*node,*graph,true,_view_axis_bindings);
        if(graph_subscription_exposed(it.key()))request_numeric_render(it->endpoint);
    }
}

void MainWindow::configure_numeric_panel(GraphPanel *panel,const QString& key,const NumericBinding& binding,
    const application::editor_graph::ConfiguredProcessingNode& node) {
    const auto& ports = binding.endpoint.direction == pipeline::PortDirection::Input ? node.inputs : node.outputs;
    const auto port = std::find_if(ports.begin(),ports.end(),[&](const auto& candidate) {
        return candidate.id == binding.endpoint.port;
    });
    if (port == ports.end()) return;
    const auto data = port->contract.view();
    const auto *numeric = std::get_if<application::editor_numeric::NumericContract>(&data);
    panel->set_numeric_plane_count(numeric ? numeric->channel_order.size() : 0,binding.plane);
    panel->set_value_layout("");
    const auto preferences = _application.state().file_configs.ui.graph_views.value(key).toObject();
    const auto fallback = numeric_editor::plot_descriptor_for_kind(QString::fromStdString(node.kind));
    const auto descriptor = presentation::plot_descriptor_from_preferences(preferences,fallback);
    const auto capabilities = presentation::plot_capabilities(descriptor);
    panel->set_plot_presentation(numeric && capabilities.audio_scales ?
        presentation::audio_plot_presentation(*numeric) : presentation::PlotPresentation{});
    const auto section_text = presentation::explicit_plot_sections(preferences.value("plot_sections").toArray());
    panel->set_value_layout("%1",{section_text});
}

void MainWindow::configure_numeric_binding(const QString& key,const NumericBinding& binding,
    const application::editor_graph::NumericProcessingGraph& graph,const application::editor_graph::NumericProcessingGraph& runtime_graph,
    bool runtime_available,const QMap<QString,ViewAxisBinding>& previous_axes) {
    _numeric_views.bind(binding.endpoint,binding.plane);
    auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
    if (dock) dock->setProperty("numericEndpoint",QVariantMap{
        {"graph",QString::fromStdString(binding.endpoint.graph_id)},{"device",binding.device},
        {"node",int(binding.endpoint.node)},
        {"direction",binding.endpoint.direction == pipeline::PortDirection::Input ? "input" : "output"},
        {"port",int(binding.endpoint.port)},{"plane",qulonglong(binding.plane)}});
    auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
    if (!panel) return;
    const bool applied = runtime_available && runtime_graph.graph_id == binding.endpoint.graph_id;
    panel->set_axis_permissions({applied,applied});
    const auto node = std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& candidate) {
        return candidate.id == binding.endpoint.node;
    });
    if (node == graph.nodes.end()) return;
    configure_numeric_panel(panel,key,binding,*node);
    configure_view_axis(key,binding,*node,runtime_graph,applied,previous_axes);
}

void MainWindow::sync_numeric_bindings(const application::editor_graph::NumericProcessingGraph& graph,
    const application::editor_graph::NumericProcessingGraph& runtime_graph,bool runtime_available,
    QMap<QString,NumericBinding> bindings) {
    for (const auto& old : std::as_const(_numeric_bindings)) {
        const bool retained = std::any_of(bindings.cbegin(),bindings.cend(),[&](const auto& binding) {
            return binding.endpoint == old.endpoint && binding.plane == old.plane;
        });
        if (!has_metric_binding(old,_metric_bindings) && !retained)
            _numeric_views.unbind(old.endpoint,old.plane);
    }
    auto previous_axes=std::exchange(_view_axis_bindings,{});
    const auto accepted=_application.accepted_delivery();
    if(std::exchange(_view_axis_delivery,accepted)!=accepted)previous_axes.clear();
    _numeric_bindings = std::move(bindings);
    for (auto it = _numeric_bindings.cbegin(); it != _numeric_bindings.cend(); ++it)
        configure_numeric_binding(it.key(),it.value(),graph,runtime_graph,runtime_available,previous_axes);
}

void MainWindow::clear_node_views() {
    _view_axis_bindings.clear();
    _view_axis_delivery.reset();
    _numeric_changed_endpoints.clear();
    _vector_delivery_queues.clear();
    _numeric_views.clear();
    for(const auto docks=graph_docks(); auto* dock:docks)if(auto* panel=qobject_cast<GraphPanel*>(dock->widget())){
        panel->set_axis_permissions({});
        panel->set_value_layout("");
        presentation::NumericViewAdapter::clear_render_target(panel->all_render_targets());
    }
}
void MainWindow::refresh_vector_delivery_queues() {
    const auto selected=selected_vector_endpoints();
    // The preview arena reserves three leases per endpoint and eight scratch slots.
    const auto capacity = selected.empty() || selected.size() > 40 ? std::size_t{0} :
        std::min(std::size_t{3},(120 - 3 * selected.size()) / selected.size());
    std::vector<VectorDeliveryQueue> prepared;
    if (capacity >= 2 && !_restoring_preset)
        for (auto it = _numeric_bindings.cbegin(); it != _numeric_bindings.cend(); ++it)
            append_vector_delivery_queue(prepared,it.key(),it.value(),capacity);
    _vector_delivery_queues = std::move(prepared);
    _vector_delivery_device = _application.device_id();
}
std::vector<pipeline::EndpointIdentity> MainWindow::selected_vector_endpoints() const {
    std::vector<pipeline::EndpointIdentity> selected;
    const auto collect = [&](const NumericBinding& binding) {
        if (binding.device == _application.device_id() &&
            std::find(selected.begin(),selected.end(),binding.endpoint) == selected.end())
            selected.push_back(binding.endpoint);
    };
    for (const auto& binding : _numeric_bindings) collect(binding);
    for (const auto& ports : _metric_bindings)
        for (const auto& binding : ports) collect(binding);
    return selected;
}
bool MainWindow::enqueue_numeric_frame(const pipeline::DeliveredNumericFrame& frame) {
    if(_restoring_preset) {
        for(auto& queue:_vector_delivery_queues)queue.clear();
        return false;
    }
    if(!frame.context || _vector_delivery_device!=_application.device_id())return false;
    auto found=std::find_if(_vector_delivery_queues.begin(),_vector_delivery_queues.end(),
        [&](const auto& queue){return queue.endpoint==frame.context->endpoint;});
    if(found==_vector_delivery_queues.end())return false;
    queue_numeric_frame(*found,frame);
    return true;
}
void MainWindow::consume_numeric_frame(const pipeline::DeliveredNumericFrame& frame) {
    core::perf::Scope profile(core::perf::Stage::NumericFrameReceive);
    if(consume_view_axis_frame(frame) && std::none_of(_numeric_bindings.cbegin(),_numeric_bindings.cend(),
        [&](const auto& binding){return binding.endpoint==frame.context->endpoint;}))return;
    if(enqueue_numeric_frame(frame))return;
    _numeric_views.accept(frame);
    if(frame.context)request_numeric_render(frame.context->endpoint);
}
void MainWindow::append_vector_delivery_queue(std::vector<VectorDeliveryQueue>& prepared,
    const QString& key,const NumericBinding& binding,std::size_t capacity) {
    if (binding.device != _application.device_id()) return;
    auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
    auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
    if (!panel || !panel->active_chart() || !graph_subscription_exposed(key)) return;
    if (std::any_of(prepared.begin(),prepared.end(),[&](const auto& queue) {
        return queue.endpoint == binding.endpoint;
    })) return;
    restore_vector_queue(prepared,binding,capacity);
}
void MainWindow::restore_vector_queue(std::vector<VectorDeliveryQueue>& prepared,
    const NumericBinding& binding,std::size_t capacity) {
    auto prior = std::find_if(_vector_delivery_queues.begin(),_vector_delivery_queues.end(),
        [&](const auto& queue) { return queue.endpoint == binding.endpoint; });
    if (_vector_delivery_device == _application.device_id() &&
        prior != _vector_delivery_queues.end() && prior->capacity == capacity) {
        prepared.push_back(std::move(*prior));
        return;
    }
    VectorDeliveryQueue queue;
    queue.endpoint = binding.endpoint;
    queue.capacity = capacity;
    prepared.push_back(std::move(queue));
}

void MainWindow::enqueue_vector_frame(VectorDeliveryQueue& queue,const pipeline::DeliveredNumericFrame& frame) {
    const auto stamp = frame.frame.stamp();
    const bool reset = !queue.seen || frame.delivery != queue.fence || queue.context != frame.context ||
        stamp.producer_epoch != queue.producer || stamp.generation != queue.generation || stamp.discontinuity;
    if (!reset && stamp.sequence <= queue.sequence) return;
    if (reset) queue.clear();
    update_vector_queue_stamp(queue,frame);
    if (queue.count == queue.capacity) {
        queue.frames[queue.head] = {};
        queue.head = (queue.head + 1) % queue.capacity;
        --queue.count;
    }
    queue.frames[(queue.head + queue.count) % queue.capacity] = frame;
    ++queue.count;
    request_numeric_render(frame.context->endpoint);
}
void MainWindow::update_vector_queue_stamp(VectorDeliveryQueue& queue,const pipeline::DeliveredNumericFrame& frame) {
    const auto stamp=frame.frame.stamp();
    queue.seen = true;
    queue.fence = frame.delivery;
    queue.context = frame.context;
    queue.producer = stamp.producer_epoch;
    queue.generation = stamp.generation;
    queue.sequence = stamp.sequence;
}

void MainWindow::queue_numeric_frame(VectorDeliveryQueue& queue,const pipeline::DeliveredNumericFrame& frame) {
    if (queue.seen && pipeline::delivery_precedes(frame.delivery,queue.fence)) return;
    const auto description=frame.frame.description();
    const bool available=frame.status==pipeline::SessionStatus::ok && frame.frame.stamp().available &&
        description && description->dtype && description->shape==pipeline::SessionFrameShape::Vector;
    if (!available) {
        queue_unavailable_frame(queue,frame);
        return;
    }
    enqueue_vector_frame(queue,frame);
}
void MainWindow::queue_unavailable_frame(VectorDeliveryQueue& queue,const pipeline::DeliveredNumericFrame& frame) {
    queue.clear();
    queue.seen = true;
    queue.fence = frame.delivery;
    queue.context = frame.context;
    queue.sequence = 0;
    _numeric_views.accept(frame);
    request_numeric_render(frame.context->endpoint);
}

void MainWindow::request_numeric_render(const pipeline::EndpointIdentity& endpoint) {
    if(std::find(_numeric_changed_endpoints.begin(),_numeric_changed_endpoints.end(),endpoint)==_numeric_changed_endpoints.end())
        _numeric_changed_endpoints.push_back(endpoint);
    if(_numeric_render_queued)return;
    _numeric_render_queued=true;
    // Collapse this delivery burst, without waiting for another polling tick.
    // Individual views retain their configured publication cadence.
    QMetaObject::invokeMethod(this,[this]{
        _numeric_render_queued=false;
        flush_numeric_render();
    },Qt::QueuedConnection);
}
void MainWindow::request_view_render(const QString& key) {
    const auto binding=_numeric_bindings.constFind(key);
    if(binding!=_numeric_bindings.cend())request_numeric_render(binding->endpoint);
    const auto metrics=_metric_bindings.constFind(key);
    if(metrics!=_metric_bindings.cend())
        for(const auto& input:*metrics)request_numeric_render(input.endpoint);
}
void MainWindow::flush_numeric_render() {
    if(_restoring_preset)return;
    const bool all=std::exchange(_numeric_render_dirty,false);
    if(all || !_numeric_changed_endpoints.empty())render_numeric_views(!all);
}
void MainWindow::consume_numeric_history(const pipeline::DeliveredNumericHistoryRow& row) {
    core::perf::Scope profile(core::perf::Stage::NumericHistoryReceive);
    // Only an invalidated workspace binding needs an owning snapshot. Other
    // subscribers, such as comparison plots, may draw the row directly.
    if(_numeric_views.accept(row)!=pipeline::SessionStatus::would_block)return;
    const auto& endpoint=row.compact.context->endpoint;
    if(pipeline::can_refresh_history_preview(row))
        _application.client().request_numeric_preview_snapshot(endpoint);
    else _application.client().request_numeric_snapshot(endpoint);
}
void MainWindow::consume_numeric_history_snapshot(const pipeline::DeliveredNumericFrame& frame,quint64 ordinal,quint64 filled_count) {
    core::perf::Scope profile(core::perf::Stage::NumericSnapshotReceive);
    // Both Spectrogram (matrix) and NumberAccumulator (vector) publish
    // graph-owned History snapshots. Preserve the filled_count for either:
    // plotting the full allocated vector would include unfilled time slots.
    _numeric_views.accept_history_snapshot(frame,ordinal,filled_count);
    // A completed snapshot is ready for projection now. The renderer owns its
    // cadence; a second GUI timer wait only adds latency to this response.
    if(frame.context)request_numeric_render(frame.context->endpoint);
}
void MainWindow::render_numeric_views(bool changed_only) {
    core::perf::Scope profile(core::perf::Stage::NumericRenderViews);
    auto changed = std::move(_numeric_changed_endpoints);
    _numeric_changed_endpoints.clear();
    consume_queued_vector_frames(changed);
    render_bound_views(changed,changed_only);
    render_metric_views(changed,changed_only);
}
void MainWindow::consume_queued_vector_frames(std::vector<pipeline::EndpointIdentity>& changed) {
    for (auto& queue : _vector_delivery_queues) {
        if (!queue.count) continue;
        if (std::find(changed.begin(),changed.end(),queue.endpoint) == changed.end())
            changed.push_back(queue.endpoint);
        consume_vector_delivery_queue(queue);
    }
}
void MainWindow::consume_vector_delivery_queue(VectorDeliveryQueue& queue) {
    // Consume the newest owning preview to avoid GUI-rate FIFO latency.
    const auto newest = (queue.head + queue.count - 1) % queue.capacity;
    auto frame = std::move(queue.frames[newest]);
    while (queue.count) {
        queue.frames[queue.head] = {};
        queue.head = (queue.head + 1) % queue.capacity;
        --queue.count;
    }
    _numeric_views.accept(frame);
}

void MainWindow::render_bound_views(const std::vector<pipeline::EndpointIdentity>& changed,bool changed_only) {
    for (auto it = _numeric_bindings.cbegin(); it != _numeric_bindings.cend(); ++it) {
        if (it->device != _application.device_id()) continue;
        if (changed_only && std::find(changed.begin(),changed.end(),it->endpoint) == changed.end()) continue;
        auto *dock = _node_views.contains(it.key()) ? _node_views[it.key()].dock : _panels.value(it.key());
        auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
        if (!panel) continue;
        auto target = panel->render_target(graph_subscription_exposed(it.key()));
        _numeric_views.render(it->endpoint,it->plane,target);
    }
}

void MainWindow::render_metric_views(const std::vector<pipeline::EndpointIdentity>& changed,bool changed_only) {
    for (auto it = _metric_bindings.cbegin(); it != _metric_bindings.cend(); ++it)
        render_metric_view(it.key(),it.value(),changed,changed_only);
}
void MainWindow::render_metric_view(const QString& key,const QList<NumericBinding>& bindings,
    const std::vector<pipeline::EndpointIdentity>& changed,bool changed_only) {
        auto *dock = _node_views.contains(key) ? _node_views[key].dock : _panels.value(key);
        auto *panel = dock ? qobject_cast<GraphPanel *>(dock->widget()) : nullptr;
        if (!panel || !panel->metrics_view()) return;
    auto target = panel->render_target(graph_subscription_exposed(key));
        for (const auto& binding : bindings) {
            if (binding.device != _application.device_id()) continue;
            if (changed_only && std::find(changed.begin(),changed.end(),binding.endpoint) == changed.end()) continue;
            _numeric_views.render(binding.endpoint,binding.plane,target);
        }
}

void MainWindow::select_numeric_plane(const QString& key,std::size_t plane) {
    auto found=_numeric_bindings.find(key);if(found==_numeric_bindings.end() || found->plane==plane)return;
    const auto prior=*found;found->plane=plane;
    if(std::none_of(_numeric_bindings.cbegin(),_numeric_bindings.cend(),[&](const auto& binding) {
        return binding.endpoint==prior.endpoint && binding.plane==prior.plane;
    }))_numeric_views.unbind(prior.endpoint,prior.plane);
    _numeric_views.bind(found->endpoint,plane);
    auto preferences=_application.state().file_configs.ui.graph_views[key].toObject();
    preferences["plane"]=int(plane);_application.state().file_configs.ui.graph_views[key]=preferences;
    request_numeric_render(found->endpoint);_workspace_save_timer.start();
}
void MainWindow::set_display_refresh_rate_provider(std::function<double(QScreen*)> provider) {
    _display_refresh_rate_provider=std::move(provider);
    apply_render_rate();
}
void MainWindow::refresh_display_cadence() { apply_render_rate(); }
void MainWindow::apply_render_rate() {
    auto *settings = findChild<SettingsWidget *>();
    if (settings) settings->set_display_screen(screen());
    const auto prefs = _application.state().file_configs.ui.graph_rendering;
    QHash<QScreen *,double> refresh_rates;
    const auto refresh_rate = [this,settings,&refresh_rates](QScreen *display) {
        return display_refresh_rate(display,settings,refresh_rates);
    };
    _render_fps = SurfaceSettings::renderFps(prefs,refresh_rate(screen()));
    for (const auto docks = graph_docks(); auto *dock : docks)
        if (dock->isVisible())
            _render_fps = std::max(_render_fps,SurfaceSettings::renderFps(prefs,refresh_rate(dock->screen())));
    // The display timer owns rendering cadence independently of subscriptions.
    _application.set_numeric_preview_cadence_hz(std::clamp(_render_fps,1,240));
    _numeric_render_timer.setInterval(qMax(1,1000 / qMax(1,_render_fps)));
    update_render_precision(prefs,refresh_rates);
}
void MainWindow::update_render_precision(const QJsonObject& prefs,QHash<QScreen*,double>& refresh_rates) {
    const int precision = SurfaceSettings::effective(prefs).value("axis_precision").toInt();
    update_chart_render_rates(precision);
    update_graph_panel_render_rates(prefs,refresh_rates,precision);
}
void MainWindow::update_graph_panel_render_rates(const QJsonObject& prefs,
    QHash<QScreen*,double>& refresh_rates,int precision) {
    auto *settings = findChild<SettingsWidget *>();
    const auto refresh_rate = [this,settings,&refresh_rates](QScreen *display) {
        return display_refresh_rate(display,settings,refresh_rates);
    };
    for (const auto docks = graph_docks(); auto *dock : docks) {
        auto *panel = qobject_cast<GraphPanel *>(dock->widget());
        if (!panel) continue;
        panel->set_render_fps(SurfaceSettings::renderFps(prefs,refresh_rate(panel->screen())));
        panel->set_axis_precision(precision);
    }
}

double MainWindow::display_refresh_rate(QScreen *display,SettingsWidget *settings,
    QHash<QScreen*,double>& cache) const {
    const auto found = cache.constFind(display);
    if (found != cache.cend()) return found.value();
    double rate = 60.0;
    if (_display_refresh_rate_provider) rate = _display_refresh_rate_provider(display);
    else if (settings && display == screen()) rate = settings->display_refresh_rate();
    else if (display) rate = display->refreshRate();
    cache.insert(display,rate);
    return rate;
}

void MainWindow::update_chart_render_rates(int precision) {
    for (auto *chart : {_raw_signal_chart,_window_signal_chart,_windowed_signal_chart,
                        _window_function_chart,_amplitudes_chart,_test_amplitudes_chart}) {
        if (!chart) continue;
        chart->set_render_fps(_render_fps);
        chart->set_axis_precision(precision);
    }
    if (_spectrogram_view) _spectrogram_view->set_render_fps(_render_fps);
    update_node_chart_render_rates(precision);
}
void MainWindow::update_node_chart_render_rates(int precision) {
    for (auto& view : _node_views) {
        if (view.chart) {
            view.chart->set_render_fps(_render_fps);
            view.chart->set_axis_precision(precision);
        }
        if (view.spectrogram) view.spectrogram->set_render_fps(_render_fps);
    }
}

void MainWindow::apply_surface_settings() {
    apply_render_rate();
    const auto& ui = _application.state().file_configs.ui;
    if (_spectrogram_view)
        _spectrogram_view->set_surface_settings(
            SurfaceSettings::effective(ui.graph_rendering,spectrogram_preferences()));
    for (auto it = _node_views.begin(); it != _node_views.end(); ++it)
        if (it->spectrogram)
            it->spectrogram->set_surface_settings(
                SurfaceSettings::effective(ui.graph_rendering,ui.graph_views.value(it.key()).toObject()));
    update_graph_surface_settings();
}
void MainWindow::update_graph_surface_settings() {
    const auto& ui = _application.state().file_configs.ui;
    for (const auto docks = graph_docks(); auto *dock : docks) {
        auto *panel = qobject_cast<GraphPanel *>(dock->widget());
        auto *surface = panel ? panel->active_spectrogram() : nullptr;
        if (!surface || surface == _spectrogram_view) continue;
        const auto key=dock->property("graphViewKey").toString();
        const auto view=_node_views.constFind(key);
        if(view!=_node_views.cend() && view->spectrogram==surface)continue;
        surface->set_surface_settings(SurfaceSettings::effective(
            ui.graph_rendering,ui.graph_views.value(key).toObject()));
    }
}

QJsonObject MainWindow::spectrogram_preferences() const {
    const auto& ui = _application.state().file_configs.ui;
    auto preferences = ui.graph_views.value("spectrogram").toObject();
    for (auto it = _active_node_views.begin(); it != _active_node_views.end(); ++it) {
        if (it.value() != "spectrogram") continue;
        const auto identity = QString::fromLatin1(
            QJsonDocument(QJsonArray{_application.device_id(),_application.graph_id(),it.key()})
                .toJson(QJsonDocument::Compact).toHex());
        if (ui.graph_views.contains(identity)) preferences = ui.graph_views.value(identity).toObject();
        break;
    }
    return preferences;
}

QString MainWindow::surface_identity(const QString& key) const {
    if (key != "spectrogram") return key;
    for (auto it = _active_node_views.begin(); it != _active_node_views.end(); ++it) {
        if (it.value() != key) continue;
        return QString::fromLatin1(
            QJsonDocument(QJsonArray{_application.device_id(),_application.graph_id(),it.key()})
                .toJson(QJsonDocument::Compact).toHex());
    }
    return key;
}

void MainWindow::connect_surface_status(SpectrogramGraph *view, const QString &key) {
    connect(view,&SpectrogramGraph::surface_settings_changed,this,
            [this,key](const QJsonObject& options) { save_surface_override(key,options); });
    connect(view,&SpectrogramGraph::edit_color_scale_requested,this,[this,key] {
        if (auto *settings = findChild<SettingsWidget *>())
            settings->edit_color_scale(surface_identity(key));
    });
    connect(view,&SpectrogramGraph::surface_settings_error,this,
            [this,key,view](const QString& error) { show_surface_error(key,view,error); });
}

namespace {
void update_aspect_override(QJsonObject& values,const QJsonObject& normalized,
    const QJsonObject& previous,const QJsonObject& global) {
    const bool edited = normalized["scene_aspect_mode"] != previous["scene_aspect_mode"] ||
        normalized["scene_time_aspect"] != previous["scene_time_aspect"] ||
        normalized["scene_band_aspect"] != previous["scene_band_aspect"];
    if (!edited) return;
    const bool custom = normalized["scene_aspect_mode"] != global["scene_aspect_mode"] ||
        normalized["scene_time_aspect"] != global["scene_time_aspect"] ||
        normalized["scene_band_aspect"] != global["scene_band_aspect"];
    // Mode and both ratios are one policy, also after future global changes.
    for (const auto *field : {"scene_aspect_mode","scene_time_aspect","scene_band_aspect"}) {
        if (custom) values[field] = normalized[field];
        else values.remove(field);
    }
}
}

void MainWindow::save_surface_override(const QString& key,const QJsonObject& options) {
    auto& ui = _application.state().file_configs.ui;
    const auto id = surface_identity(key);
    auto preferences = ui.graph_views.value(id).toObject();
    auto override = preferences.value("surface_override").toObject();
    auto values = override.value("values").toObject();
    const auto normalized = SurfaceSettings::normalized(options);
    const auto previous = SurfaceSettings::effective(ui.graph_rendering,preferences);
    for (const auto *field : {"y_range_mode","y_min","y_max","auto_range_interval_seconds",
                              "reverse_time","reverse_amplitude","reverse_bands",
                              "gradient","gradient_layout","gradient_stops"})
        values[field] = normalized[field];
    update_aspect_override(values,normalized,previous,SurfaceSettings::effective(ui.graph_rendering));
    override["enabled"] = true;
    override["values"] = values;
    preferences["surface_override"] = override;
    ui.graph_views[id] = preferences;
    _camera_save_timer.start();
}

void MainWindow::show_surface_error(const QString& key,SpectrogramGraph *view,const QString& error) {
    if (error.isEmpty()) _surface_errors.remove(key);
    else _surface_errors[key] =
        (view->parentWidget() ? view->parentWidget()->windowTitle() : ui::text("Spectrogram")) + ": " + error;
    auto *label = findChild<QLabel *>("surfaceSettingsStatus");
    if (!label) {
        label = new QLabel(this);
        label->setObjectName("surfaceSettingsStatus");
        statusBar()->addPermanentWidget(label);
    }
    label->setText(joined_surface_errors(_surface_errors));
    label->setToolTip(label->text());
    label->setVisible(!_surface_errors.isEmpty());
}
