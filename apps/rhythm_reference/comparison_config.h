// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <core_app/numeric_librosa_rhythm.h>
#include <QJsonObject>
#include <QString>

// Cold boundary: malformed, unknown and unsupported fields reject atomically.
void apply_comparison_config(const QString& path,full_comparison::Config&);
QJsonObject comparison_librosa_configuration(const librosa_rhythm::Config&);
