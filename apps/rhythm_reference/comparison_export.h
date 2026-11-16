// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "comparison_run.h"
#include "comparison_capture.h"
#include <QByteArray>
#include <QJsonObject>
QJsonObject comparison_catalog(const full_comparison::Composition&);
QJsonObject comparison_configuration(const ComparisonArguments&);
QJsonObject comparison_profile(const ComparisonArguments&,const QJsonObject& runtime_backends);
QJsonObject comparison_backends(const domain::NumericProcessingGraph&,const full_comparison::Composition&);
QJsonObject comparison_consumers(const domain::NumericProcessingGraph&,const full_comparison::Composition&);
QJsonArray comparison_prepared_buffers(const dataflow_runtime::PreparedGraph&,const dataflow_runtime::RuntimeContext&);
void save_comparison_artifacts(const ComparisonArguments&,const domain::NumericProcessingGraph&,const QJsonObject& measurements);
