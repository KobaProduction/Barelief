#pragma once
#include <application/editor_contracts.h>
#include <pipeline/engine_port.h>
#include <QtNodes/DataFlowGraphModel>
#include <QUndoStack>
#include <QJsonArray>
#include <map>
#include <span>
#include <vector>
#include <tuple>
#include <utility>
class QTreeWidget;
class AudioNodeModel;
struct DefaultCaptureFormats {
    std::array<std::optional<pipeline::AudioCaptureDevice>,2> devices;
};
namespace presentation { struct PlotDescriptor; }
#include "core_app/scheme_editor/numeric_node_operations.h"
namespace numeric_editor {
presentation::PlotDescriptor plot_descriptor_for_kind(const QString&);
void populate_catalog(QTreeWidget*,std::span<const ResearchNodeDescriptor> research={});
bool registered_model(const QtNodes::NodeDelegateModelRegistry&,const QString& kind);
void filter_catalog(QTreeWidget*,const QString&);
}

class NumericEditorGraphModel final : public QtNodes::DataFlowGraphModel {
    Q_OBJECT
public:
    explicit NumericEditorGraphModel(std::shared_ptr<QtNodes::NodeDelegateModelRegistry>);
    void set_research_catalogue(std::vector<numeric_editor::ResearchNodeDescriptor>);
    std::span<const numeric_editor::ResearchNodeDescriptor> research_catalogue() const noexcept;
    bool connectionPossible(QtNodes::ConnectionId) const override;
    void addConnection(QtNodes::ConnectionId) override;
    bool deleteConnection(QtNodes::ConnectionId) override;
    QJsonObject saveConnection(const QtNodes::ConnectionId&) const override;
    void loadConnection(const QJsonObject&) override;
    QJsonObject connectionUndoState(QtNodes::ConnectionId) const override;
    bool undoConnection(QtNodes::ConnectionId,const QJsonObject&) override;
    std::uint8_t connection_policy(QtNodes::ConnectionId) const;
    QString connection_status(QtNodes::ConnectionId) const;
    int connection_visual_state(QtNodes::ConnectionId) const; // exact, safe conversion, risk, failure
    void set_session_connection_error(std::optional<std::pair<application::editor_graph::Edge,pipeline::EngineDiagnostic>>);
    QString connection_failure(QtNodes::ConnectionId) const;
    QString connection_effects(QtNodes::ConnectionId) const;
    bool edit_connection_policy(QtNodes::ConnectionId,std::uint8_t);
    void loadNode(const QJsonObject&) override;
    QtNodes::NodeId addNode(QString) override;
    QJsonObject save() const override;
    void load(const QJsonObject&) override;
    std::optional<application::editor_graph::ConfigurationBinding> configuration_binding(QtNodes::ConnectionId) const;
    QtNodes::ConnectionId configuration_connection(const application::editor_graph::ConfigurationBinding&) const;
    application::editor_graph::Edge canonical_edge(QtNodes::ConnectionId) const;
    QtNodes::ConnectionId connection_id(const application::editor_graph::Edge&) const;
    const std::string& graph_id() const noexcept {return _graph_id;}
    application::editor_graph::NumericProcessingGraph numeric_graph() const;
    bool set_numeric_graph(const application::editor_graph::NumericProcessingGraph&,QString* error=nullptr,
        const QJsonObject& node_adapters={},const DefaultCaptureFormats* formats=nullptr);
    bool prepare_numeric_import(const application::editor_graph::NumericProcessingGraph&,const QJsonObject& node_adapters,
        application::editor_graph::NumericProcessingGraph&,QString* error=nullptr,const DefaultCaptureFormats* formats=nullptr) const;
    void set_undo_stack(QUndoStack* stack) { _undo=stack; }
    bool edit_execution_interval(application::editor_numeric::Ratio);
    bool edit_node(QtNodes::NodeId,const application::editor_graph::ConfiguredProcessingNode&);
    bool edit_nodes(const std::vector<application::editor_graph::ConfiguredProcessingNode>&,QString* error=nullptr);
    bool edit_presentation(QtNodes::NodeId,const QJsonObject&);
    bool edit_adapter(QtNodes::NodeId,const QJsonObject&);
    bool has_numeric_nodes() const;
    bool atomic_edit_in_progress() const {return _atomic_edit_in_progress;}
    // Execution resolves hardware formats; persistence retains the editor contracts.
    bool export_numeric_graph(application::editor_graph::NumericProcessingGraph&,QString* error=nullptr,bool resolve_native=true) const;
    bool export_numeric_view_graph(application::editor_graph::NumericProcessingGraph&) const;
    using NodeValidator=std::function<std::optional<pipeline::EngineDiagnostic>(const application::editor_graph::ConfiguredProcessingNode&)>;
    void set_node_validator(NodeValidator validator) { _node_validator=std::move(validator); }
    using CaptureDeviceLookup=std::function<QJsonObject(int,const QString&,QString*)>;
    void set_capture_device_provider(std::function<QJsonArray(int,QString*)> provider,CaptureDeviceLookup lookup={});
    void set_admission_limits(std::optional<application::editor_graph::ProcessingAdmissionLimits>);
    const std::optional<application::editor_graph::ProcessingAdmissionLimits>& admission_limits() const { return _admission_limits; }
    bool synchronize_native_sources(QString* error=nullptr);
    QString node_error(const application::editor_graph::ConfiguredProcessingNode&) const;
signals:
    void research_catalogue_changed();
    void edit_rejected(const QString&);
    void connection_diagnostics_changed();
    void atomic_edit_finished();
    void immediate_apply_requested();
    void persistence_topology_changed();
private:
    application::editor_graph::ProcessingAdmissionLimits processing_limits() const;
    void install_research_node(numeric_editor::ResearchNodeDescriptor);
    bool requires_configured_snapshot(const QString& kind) const;
    void apply_creation_defaults(QtNodes::NodeId,const QString& kind);
    std::shared_ptr<std::vector<numeric_editor::ResearchNodeDescriptor>> _research_catalogue;
    int compute_connection_visual_state(QtNodes::ConnectionId) const;
    bool connection_endpoints_available(QtNodes::ConnectionId) const;
    bool connection_would_cycle(QtNodes::ConnectionId) const;
    bool bind_configuration_clock(const application::editor_graph::ConfiguredProcessingNode&,application::editor_graph::ConfiguredProcessingNode&,
                                  const application::editor_graph::ConfigurationBinding&,application::editor_graph::NumericProcessingGraph&) const;
    std::pair<AudioNodeModel*,AudioNodeModel*> connection_models(QtNodes::ConnectionId) const;
    std::pair<const application::editor_graph::ProcessingPort*,const application::editor_graph::ProcessingPort*> data_connection_ports(QtNodes::ConnectionId) const;
    void add_adapted_connection(QtNodes::ConnectionId);
    void clear_removed_clock_binding(QtNodes::ConnectionId);
    bool edit_scalar_topology(QtNodes::NodeId,const application::editor_graph::ConfiguredProcessingNode&,const QJsonObject&);
    void bind_node_handlers(QtNodes::NodeId,AudioNodeModel&);
    void sync_new_audio_source();
    void restore_data_connections(const application::editor_graph::NumericProcessingGraph&);
    void restore_configuration_connections(const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&);
    bool resolve_adapter_graph(QtNodes::NodeId,const QJsonObject&,application::editor_graph::NumericProcessingGraph&);
    bool load_draft_node(const application::editor_graph::ConfiguredProcessingNode&,const QJsonObject&,QString*);
    bool load_draft_candidate(const application::editor_graph::NumericProcessingGraph&,const QJsonObject&,QString*);
    bool load_draft_edges(const application::editor_graph::NumericProcessingGraph&,QString*);
    bool load_draft_bindings(const application::editor_graph::NumericProcessingGraph&,QString*);
    void install_draft_graph(const application::editor_graph::NumericProcessingGraph&,const QJsonObject& adapters);
    void discard_draft_nodes();
    void restore_document_nodes(const application::editor_graph::NumericProcessingGraph&);
    void load_document_policies(const QJsonObject&);
    QJsonObject document_connection(QJsonObject) const;
    void save_document_connections(QJsonObject&) const;
    void save_document_metadata(QJsonObject&) const;
    void load_validated_document(const QJsonObject&,const application::editor_graph::NumericProcessingGraph&);
    void append_numeric_graph_nodes(application::editor_graph::NumericProcessingGraph&,const std::vector<QtNodes::NodeId>&) const;
    void append_numeric_graph_edges(application::editor_graph::NumericProcessingGraph&,const std::vector<QtNodes::NodeId>&) const;
    bool validate_export_node_diagnostics(const application::editor_graph::NumericProcessingGraph&,QString*) const;
    void install_draft_nodes(const application::editor_graph::NumericProcessingGraph&,const QJsonObject& adapters);
    void install_draft_edges(const application::editor_graph::NumericProcessingGraph&);
    application::editor_graph::NumericProcessingGraph graph_without_undo_edge(QtNodes::ConnectionId) const;
    bool is_parameter_connection(QtNodes::ConnectionId);
    bool validate_generator_edit(const application::editor_graph::ConfiguredProcessingNode&);
    bool commit_parameter_edit(const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&);
    bool valid_node_edit_source(QtNodes::NodeId,const application::editor_graph::ConfiguredProcessingNode&);
    bool evaluate_node_changes(application::editor_graph::NumericProcessingGraph&,QString*);
    bool draft_preflight(const application::editor_graph::NumericProcessingGraph&,QString* error=nullptr);
    void commit_graph_edit(const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&,const QString&);
    NodeValidator _node_validator;
    void bind_node(QtNodes::NodeId);
    void reveal_connected_dc(const application::editor_graph::NumericProcessingGraph&);
    void refresh_connected_dc(QtNodes::NodeId);
    QJsonObject native_source_adapter(application::editor_graph::NodeId,const QJsonObject*) const;
    bool resolve_native_sources(application::editor_graph::NumericProcessingGraph&,QString* error,
        const QJsonObject* imported_adapters=nullptr,const DefaultCaptureFormats* formats=nullptr) const;
    bool resolve_native_source(application::editor_graph::NumericProcessingGraph&,application::editor_graph::NodeId,
        const QJsonObject&,QString*,const DefaultCaptureFormats* formats=nullptr) const;
    QJsonObject lookup_capture_device(int,const QString&,QString*,const DefaultCaptureFormats* formats=nullptr) const;
    bool validate_export_nodes(const application::editor_graph::NumericProcessingGraph&,QString*) const;
    bool resolve_export_graph(application::editor_graph::NumericProcessingGraph&,QString*,bool refresh_capture) const;
    QString capture_adapter_error(const AudioNodeModel&,const QJsonObject&) const;
    void commit_adapter_edit(QtNodes::NodeId,const QJsonObject&,const QJsonObject&,const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&);
    bool propagate_clock(application::editor_graph::NumericProcessingGraph&,application::editor_graph::NodeId) const;
    bool adapt_configuration(QtNodes::ConnectionId,application::editor_graph::NumericProcessingGraph&) const;
    bool adapt_connection_clock(QtNodes::ConnectionId,application::editor_graph::NumericProcessingGraph&) const;
    void replace_clock_graph(const application::editor_graph::NumericProcessingGraph&);
    void remove_changed_connections(const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&);
    void update_graph_nodes(const application::editor_graph::NumericProcessingGraph&);
    void restore_graph_connections(const application::editor_graph::NumericProcessingGraph&,const application::editor_graph::NumericProcessingGraph&);
    std::function<QJsonArray(int,QString*)> _capture_device_provider;
    CaptureDeviceLookup _capture_device_lookup;
    std::optional<application::editor_graph::ProcessingAdmissionLimits> _admission_limits;
    QUndoStack* _undo=nullptr;
    std::string _graph_id="main";
    std::vector<application::editor_graph::ConfigurationBinding> _view_configuration_links;
    void retain_view_configuration(const application::editor_graph::NumericProcessingGraph&);
    application::editor_numeric::Ratio _execution_interval{1,120};
    application::editor_graph::ProcessingVersions _versions;
    std::map<std::tuple<QtNodes::NodeId,QtNodes::PortIndex,QtNodes::NodeId,QtNodes::PortIndex>,std::uint8_t> _edge_policies;
    mutable std::map<std::tuple<QtNodes::NodeId,QtNodes::PortIndex,QtNodes::NodeId,QtNodes::PortIndex>,int> _connection_visual_states;
    std::optional<std::pair<application::editor_graph::Edge,pipeline::EngineDiagnostic>> _session_connection_error;
    bool _allow_connection_clock_adaptation=true;
    bool _atomic_edit_in_progress=false;
    bool _discarding_draft=false;
    void refresh_bound_parameters(QtNodes::NodeId);
    void refresh_bound_parameters();
};
