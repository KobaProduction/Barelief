#pragma once
#include "operation_support.h"
#include <dsp_kernels/crf_beat_sequence.h>
#include <dsp_kernels/envelope_local_pulse.h>
#include <dsp_kernels/tempo_ratio_sequence.h>

namespace dsp_graph_adapters::detail {
bool read_tempo_settings(const dataflow_runtime::NumericOperationNodeView&,dsp_kernels::TempoEstimatorConfig&) noexcept;
bool read_ratio_settings(const dataflow_runtime::NumericOperationNodeView&,dsp_kernels::TempoRatioSequenceConfig&,
    dsp_kernels::FeatureReduction default_reduction=dsp_kernels::FeatureReduction::None) noexcept;
bool read_pulse_settings(const dataflow_runtime::NumericOperationNodeView&,dsp_kernels::EnvelopeLocalPulseConfig&) noexcept;
bool read_histogram_settings(const dataflow_runtime::NumericOperationNodeView&,dsp_kernels::TempoHistogramSequenceConfig&) noexcept;
bool read_analysis_settings(const dataflow_runtime::NumericOperationNodeView&,dsp_kernels::TempoAnalysisSequenceConfig&) noexcept;
}
