#pragma once
#include <application/editor_contracts.h>
#include <QString>
namespace numeric_editor {
// Control-path text conversion. The destination is unchanged on refusal.
bool parse_literal(const QString&, const application::editor_numeric::NumericLiteral& type,
                   application::editor_numeric::NumericLiteral& out);
QString literal_text(const application::editor_numeric::NumericLiteral&);
}
