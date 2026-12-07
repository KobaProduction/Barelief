// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include <QString>
#include <array>
class QCommandLineParser;
struct ComparisonArguments {
    QString input,output,track_id="changing-eight-tones",family,variant;
    full_comparison::Config configuration;
    double synthetic_seconds=15,maximum_seconds=0;
    std::size_t tempogram_workers=4;
    bool serial_oracle=false;
    bool synthetic=false,catalog=false,capacity=false;
    bool dispatch_timing=false,causal_metrics=false,capture_selected=false;
    bool aubio_context_timing=false;
    bool paced_aubio_receiver=false;
    bool paced_btrack_receiver=false;
};
void add_comparison_options(QCommandLineParser&);
ComparisonArguments comparison_arguments(const QCommandLineParser&);
int run_comparison(const ComparisonArguments&);
// Cold composition entry point; uses the same finite ingress/executor/export.
// Optional owner callbacks borrow the publication only during the call.
struct ComparisonPublicationObserver {
    dataflow_runtime::NumericPortFrameCallback output=nullptr;
    dataflow_runtime::NumericHistoryCallback history=nullptr;
    void* user=nullptr;
};
int run_comparison(const ComparisonArguments&,full_comparison::Composition,ComparisonPublicationObserver={});
struct ComparisonLane {
    full_comparison::Composition composition;
    QString output;
    ComparisonPublicationObserver observer;
};
// Both serial sessions consume each block from the same finite input reader.
int run_split_comparison(const ComparisonArguments&,std::array<ComparisonLane,2>);
