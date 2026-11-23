// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <QString>
class QCommandLineParser;
struct ComparisonArguments {
    QString input,output,track_id="changing-eight-tones",family,variant;
    full_comparison::Config configuration;
    double synthetic_seconds=15,maximum_seconds=0;
    std::size_t tempogram_workers=1;
    bool synthetic=false,catalog=false,capacity=false,controlled_overlap=false;
};
void add_comparison_options(QCommandLineParser&);
ComparisonArguments comparison_arguments(const QCommandLineParser&);
int run_comparison(const ComparisonArguments&);
// Cold composition entry point; uses the same finite ingress/executor/export.
int run_comparison(const ComparisonArguments&,full_comparison::Composition);
