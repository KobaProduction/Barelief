#pragma once
#include <application/editor_contracts.h>
#include <QtNodes/NodeDelegateModel>
#include <QPointer>
#include <QLabel>
#include <QJsonArray>
#include <QStringList>
#include "pipeline/engine_models.h"
#include <optional>
#include <span>
class NodePreviewCard;
class NodeParameterModel;
class QMenu;
class QVBoxLayout;
class QFormLayout;
class QLineEdit;
namespace numeric_editor { struct ResearchNodeDescriptor; }

class AudioNodeModel final : public QtNodes::NodeDelegateModel {
    Q_OBJECT
public:
    explicit AudioNodeModel(QString kind);
    explicit AudioNodeModel(const numeric_editor::ResearchNodeDescriptor&);
    QString name() const override { return _kind; }
    QString caption() const override;
    static QString default_caption(const QString& kind);
    QString operation_summary() const;
    QString stream_name(unsigned) const;
    unsigned grouped_channels(QtNodes::PortType) const;
    std::optional<application::editor_graph::ConfigurationRole> configuration_role(QtNodes::PortType,QtNodes::PortIndex) const;
    QtNodes::PortIndex configuration_port(QtNodes::PortType,application::editor_graph::ConfigurationRole) const;
    unsigned int nPorts(QtNodes::PortType type) const override;
    QtNodes::NodeDataType dataType(QtNodes::PortType type, QtNodes::PortIndex) const override;
    bool portCaptionVisible(QtNodes::PortType, QtNodes::PortIndex) const override { return true; }
    QString portCaption(QtNodes::PortType, QtNodes::PortIndex) const override;
    std::shared_ptr<QtNodes::NodeData> outData(QtNodes::PortIndex) override { return {}; }
    void setInData(std::shared_ptr<QtNodes::NodeData>, QtNodes::PortIndex) override {}
    QWidget *embeddedWidget() override;
    QJsonObject save() const override;
    void load(const QJsonObject &json) override;
    struct DiagnosticPreview {
        application::editor_graph::PortDirection direction=application::editor_graph::PortDirection::Output;
        application::editor_graph::PortId port=0;
        bool available=false;
        QString count_source="Values", exact_value, description, failure;
        std::int64_t timestamp_ticks=0;
        std::uint64_t count=0,epoch=0,revision=0,producer_epoch=0,generation=0,sequence=0;
        std::optional<pipeline::HistoryStorageRevision> history_storage_revision;
        bool sequence_seen=false,sequence_reset=false;
    };
    bool preview(const pipeline::DeliveredNumericFrame&);
    bool preview(const pipeline::DeliveredNumericHistoryRow&);
    bool preview_history_snapshot(const pipeline::DeliveredNumericFrame&,std::uint64_t ordinal,std::uint64_t filled_count);
    void clear_preview();
    QString diagnostic_failure(application::editor_graph::PortDirection,application::editor_graph::PortId) const;
    void set_preview_activity(const QString& status_key);
    void set_processing_activity(bool measured,bool active,double calls_hz);
    bool processing_measured() const {return _activity_measured;}
    bool processing_active() const {return _activity_active;}
    QWidget *parameter_widget(QWidget *parent = nullptr);
    NodeParameterModel* parameter_model() const;
    bool supports_bypass() const;
    bool bypassed() const;
    void set_bound_parameters(QStringList keys);
    void set_admission_limits(std::optional<application::editor_graph::ProcessingAdmissionLimits>);
    QWidget *preview_widget(QWidget *parent = nullptr,bool compact=false);
    const application::editor_graph::ConfiguredProcessingNode* numeric_node() const { return _numeric ? &*_numeric : nullptr; }
    bool numeric_mode() const { return _numeric.has_value() || !_numeric_load_error.isEmpty(); }
    QString numeric_load_error() const { return _numeric_load_error; }
    void set_numeric_node(const application::editor_graph::ConfiguredProcessingNode&);
    void set_numeric_edit_handler(std::function<bool(const application::editor_graph::ConfiguredProcessingNode&)> handler) { _numeric_edit=std::move(handler); }
    QJsonObject presentation() const { return _presentation; }
    static bool valid_presentation(const QJsonObject&);
    void set_presentation(const QJsonObject&);
    bool edit_display_name(const QString&);
    bool dc_outputs_shown() const { return _presentation.value("show_dc_outputs").toBool(); }
    bool edit_dc_outputs_shown(bool);
    void set_dc_connections_visible(bool);
    QWidget* scalar_inputs_widget(QWidget* parent=nullptr,bool inline_form=false);
    bool add_scalar_input();
    bool remove_scalar_input(application::editor_graph::PortId);
    bool edit_scalar_input_name(application::editor_graph::PortId,const QString&);
    bool set_scalar_input_enabled(application::editor_graph::PortId,bool);
    void set_scalar_topology_handler(std::function<bool(const application::editor_graph::ConfiguredProcessingNode&,const QJsonObject&)> handler){_scalar_topology_edit=std::move(handler);}
    bool parameter_on_block(const QString&) const;
    bool set_parameter_on_block(const QString&,bool);
    application::editor_graph::PortId port_id(QtNodes::PortType,QtNodes::PortIndex) const;
    QtNodes::PortIndex port_index(QtNodes::PortType,application::editor_graph::PortId) const;
    application::editor_graph::PortId selected_input() const;
    bool select_input(application::editor_graph::PortId);
    void populate_selector_menu(QMenu*);
    std::vector<QtNodes::PortIndex> visual_port_order(QtNodes::PortType) const;
    void set_presentation_edit_handler(std::function<bool(const QJsonObject&)> handler) { _presentation_edit=std::move(handler); }
    QJsonObject adapter() const { return _adapter; }
    bool set_adapter(const QJsonObject&);
    bool edit_adapter(const QJsonObject&);
    void set_capture_device_provider(std::function<QJsonArray(int,QString*)> provider) { _capture_device_provider=std::move(provider);emit capture_devices_changed(); }
    void set_adapter_edit_handler(std::function<bool(const QJsonObject&)> handler) { _adapter_edit=std::move(handler); }
signals:
    void activity_changed();
    void local_source_output_changed(bool enabled);
    void parameter_values_changed();
    void numeric_edit_rejected(const QString&);
    void parameter_structure_changed();
    void presentation_changed();
    void adapter_changed();
    void capture_devices_changed();
    void diagnostics_changed();
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    NodeParameterModel* _parameters=nullptr;
    AudioNodeModel(QString kind,std::optional<application::editor_graph::ConfiguredProcessingNode> initial,
                   QString caption_key,QString source_library,std::span<const application::editor_graph::ParameterDescriptor>);
    QString _kind;
    QString _research_caption_key,_source_library;
    QPointer<QWidget> _widget;
    QPointer<QWidget> _inline_form;
    QPointer<QLabel> _processing_activity;
    bool _activity_measured=false,_activity_active=false;
    double _activity_hz=0;
    QList<QPointer<NodePreviewCard>> _previews;
    std::vector<DiagnosticPreview> _diagnostics;
    QString _preview_activity;
    QString _diagnostic_error_key;
    std::optional<application::editor_graph::ConfiguredProcessingNode> _numeric;
    std::optional<application::editor_graph::ProcessingAdmissionLimits> _admission_limits;
    QString _numeric_load_error, _rejected_numeric_snapshot;
    std::function<bool(const application::editor_graph::ConfiguredProcessingNode&)> _numeric_edit;
    QJsonObject _presentation;
    bool _dc_connections_visible=false;
    struct PortDisplay {
        std::optional<QtNodes::NodeDataType> type;
        QString caption;
    };
    mutable std::vector<PortDisplay> _input_port_display,_output_port_display;
    PortDisplay* port_display(QtNodes::PortType,QtNodes::PortIndex) const;
    void invalidate_port_display();
    QtNodes::NodeDataType describe_port_type(QtNodes::PortType,QtNodes::PortIndex) const;
    QString describe_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    unsigned visible_numeric_ports(QtNodes::PortType,const application::editor_graph::ConfiguredProcessingNode&) const;
    void update_dc_visibility(bool shown,bool connected);
    void publish_dc_port_visibility(unsigned before,unsigned after,bool shown,bool connected);
    std::function<bool(const QJsonObject&)> _presentation_edit;
    std::function<bool(const application::editor_graph::ConfiguredProcessingNode&,const QJsonObject&)> _scalar_topology_edit;
    QJsonObject _adapter;
    std::function<bool(const QJsonObject&)> _adapter_edit;
    std::function<QJsonArray(int,QString*)> _capture_device_provider;
    using PortLabelEdits=std::vector<std::pair<QString,QLineEdit*>>;
    void edit_port_contracts(QWidget*);
    void edit_port_labels(QWidget*);
    std::pair<QString,QLineEdit*> port_label_editor(QWidget*,QtNodes::PortType,application::editor_graph::PortId) const;
    PortLabelEdits append_port_label_editors(QFormLayout*) const;
    void apply_port_labels(const PortLabelEdits&);
    QWidget* numeric_inspector(QWidget*);
    void append_view_axis_editors(QVBoxLayout*,QWidget*);
    void append_view_axis_editor(QFormLayout*,QWidget*,const char*,const char*,double,int,double);
    QWidget* numeric_parameter_widget(QWidget* parent,bool inline_form=false);
    void ensure_inline_parameter_form();
    QWidget* selector_parameter_widget(QWidget* parent,QWidget* form);
    QWidget* scalar_parameter_widget(QWidget* parent,QWidget* form,bool inline_form);
    std::optional<application::editor_graph::ConfiguredProcessingNode> configured_input_candidate(QString* error=nullptr) const;
    bool add_configured_input();
    bool remove_configured_input(application::editor_graph::PortId);
    void append_stream_menu(QMenu*);
    void append_input_menu(QMenu*);
    void append_filter_state_menu(QMenu*);
    std::vector<unsigned> stream_ids() const;
    std::vector<unsigned> selector_stream_ids() const;
    void edit_stream_name(unsigned,const QString&);
    void append_stream_name(QVBoxLayout*,unsigned);
    void rebuild_stream_names(QWidget*);
    QWidget* stream_names_widget(QWidget*);
    void rebuild_scalar_inputs(QWidget*,bool);
    void bind_scalar_input_updates(QWidget*,bool);
    void append_scalar_input(QVBoxLayout*,application::editor_graph::PortId,const QJsonObject&,bool);
    void append_scalar_input_action(QVBoxLayout*,bool);
    void remove_port_side(QtNodes::PortType,unsigned visible);
    void replace_port_side(QtNodes::PortType,const application::editor_graph::ConfiguredProcessingNode&);
    void publish_numeric_change(const std::optional<application::editor_graph::ConfiguredProcessingNode>&,bool);
    bool edit_numeric(application::editor_graph::ConfiguredProcessingNode);
    QVBoxLayout* create_embedded_body();
    void add_embedded_summary(QVBoxLayout*);
    void initialize_embedded_activity();
    void update_widget_style(QWidget *widget);
    void update_previews();
    void update_diagnostic_error();
    bool publish_preview(DiagnosticPreview);
    const application::editor_graph::ProcessingPort* preview_port(const pipeline::DeliveredNumericFrame&) const;
    bool read_preview_value(const pipeline::SessionFrame&,const application::editor_graph::OwnedProcessingContract&,DiagnosticPreview&) const;
    QString preview_failure(pipeline::SessionStatus) const;
    QString field_summary(const QString&,bool) const;
    QString routing_summary() const;
    QString processing_summary() const;
    QString parameter_operation_summary() const;
    QString specialized_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    void refresh_embedded_geometry();
    bool publish_history_snapshot_preview(const pipeline::DeliveredNumericFrame&,const pipeline::SessionContract&,
        DiagnosticPreview,std::uint64_t,std::uint64_t);
    QString scalar_metric_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString descriptive_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString named_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString source_operation_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString fallback_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString music_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString numeric_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString numeric_output_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString array_multiply_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    void bind_parameter_edits();
    void bind_numeric_parameter_updates();
    void bind_parameter_model();
    bool load_presentation(const QJsonObject&);
    void append_contract_editors(QVBoxLayout*,QWidget*);
    void reject_numeric_snapshot(const QString& snapshot,const QString& error);
    void load_numeric_snapshot(const QString& snapshot);
    DiagnosticPreview preview_for_port(const application::editor_graph::ProcessingPort& port) const;
    void schedule_widget_size_update();
    void refresh_widget_size();
    QString fourier_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    QString routing_port_caption(QtNodes::PortType,QtNodes::PortIndex) const;
    void update_node_style();
    void refresh_processing_activity_label(bool measured,bool active);
};
