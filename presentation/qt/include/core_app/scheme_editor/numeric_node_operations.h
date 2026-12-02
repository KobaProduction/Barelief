#pragma once
#include <application/editor_contracts.h>
#include <QStringList>
#include <optional>
#include <span>
namespace numeric_editor {
struct ResearchNodeDescriptor {
    QString kind;
    QString source_library;
    QString display_name_key;
    std::optional<application::editor_graph::ConfiguredProcessingNode> default_node;
    bool musical_analysis=false;
    std::vector<application::editor_graph::ParameterDescriptor> editable_parameters;
};

QString research_node_caption(const QString& kind,const QString& name_key,const QString& source_library);
application::editor_graph::ProcessingAdmissionLimits limits();
application::editor_graph::ConfiguredProcessingNode default_node(const QString &kind);
QStringList model_catalog();
QStringList catalog();
// User-facing entries expose canonical operation frontends.
QStringList visible_catalog();
QString category(const QString &kind);
bool is_graph_view(const QString &kind);
bool view_accepts(const QString&,const application::editor_numeric::NumericContract&);
QString port_caption(const application::editor_graph::ProcessingPort &,bool include_extents=true);
QString contract_details(const application::editor_graph::ProcessingPort &);
QString conversion_effects(application::editor_numeric::DType, application::editor_numeric::DType);
QString conversion_policy_caption(std::uint8_t);
QString conversion_policy_details(std::uint8_t);
QString processing_diagnostic_text(const application::editor_graph::ProcessingDiagnostic&);
QString processing_reason_text(application::editor_graph::ProcessingReason,std::string_view parameter={});
QString dtype_caption(application::editor_numeric::DType);
int capture_source_kind(const application::editor_graph::ConfiguredProcessingNode &);
bool set_sample_rate(application::editor_graph::ConfiguredProcessingNode &, std::uint32_t);
// These are draft edits; only runtime admission authorizes execution.
bool set_dtype(application::editor_graph::ConfiguredProcessingNode &, application::editor_graph::PortDirection, application::editor_graph::PortId, application::editor_numeric::DType);
bool set_contract(application::editor_graph::ConfiguredProcessingNode &, application::editor_graph::PortDirection, application::editor_graph::PortId,
                  const application::editor_numeric::DataContract &);
bool add_input(application::editor_graph::ConfiguredProcessingNode &,
               const application::editor_graph::ProcessingAdmissionLimits& = limits());
bool remove_input(application::editor_graph::ConfiguredProcessingNode &, application::editor_graph::PortId);
bool set_input_count(application::editor_graph::ConfiguredProcessingNode &, std::uint16_t,
                     const application::editor_graph::ProcessingAdmissionLimits& = limits());
bool set_route_channels(application::editor_graph::ConfiguredProcessingNode&,std::uint16_t,
                        const application::editor_graph::ProcessingAdmissionLimits& = limits());
bool set_selector_channels(application::editor_graph::ConfiguredProcessingNode &, std::uint16_t,
                           const application::editor_graph::ProcessingAdmissionLimits& = limits());
bool set_output_count(application::editor_graph::ConfiguredProcessingNode &, std::uint16_t,
                      const application::editor_graph::ProcessingAdmissionLimits& = limits());
} // namespace numeric_editor
