#pragma once
#include <application/editor_contracts.h>
#include <QStringList>
namespace numeric_editor {
struct ParameterChoices {QStringList values,labels;};
application::editor_graph::ArrayMathOperation array_operation(const application::editor_graph::ConfiguredProcessingNode*);
const char* arithmetic_port_title(application::editor_graph::ArrayMathOperation,bool input,bool left) noexcept;
ParameterChoices parameter_choices(const application::editor_graph::ConfiguredProcessingNode&,const QString& key);
bool parameter_is_primary(const QString& kind,const QString& key);
bool has_primary_parameters(const QString& kind);
QString numeric_array_text(const application::editor_graph::NumericArray&);
QString parameter_title(const QString& key,const QString& kind={});
QString parameter_help(const QString& kind,const QString& key);
ParameterChoices parameter_choices(const QString& kind,const QString& key);
}
