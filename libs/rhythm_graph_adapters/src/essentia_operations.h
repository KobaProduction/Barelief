// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "batch_operation_plan.h"
#include "frame_operation_io.h"
#include <rhythm_reference_ports/beat_agreement.h>
#include <rhythm_reference_ports/erb_filter_bank.h>
#include <rhythm_reference_ports/global_onset.h>
#include <rhythm_reference_ports/spectral_onset.h>
#include <rhythm_reference_ports/adapted_essentia.h>

namespace rhythm_graph_adapters::detail {
enum class EssentiaKind {Onset,Information,Novelty,Erb,Agreement,CandidateInputs,SharedFeatures,SharedRate,SharedPulse,SharedLegacy,SharedLoop,SharedTrajectory,SharedDance};
struct EssentiaPlan {
    EssentiaKind kind{};
    std::size_t rows=0,bins=1025,inputs=1,outputs=1,method=1;
    float minimum_time=5,frame_rate=44100.f/1024.f;
    std::array<BatchShape,32> shapes{};
    std::array<std::size_t,5> counts{};
    rhythm_reference_ports::AdaptedEssentiaConfig adapted;
    rhythm_reference_ports::AdaptedLegacyConfig legacy;
    std::size_t window=360,hop=12,columns=1;
    bool streaming=false,empty_silent_curves=false;
    float threshold=.95f,minimum_bpm=50,maximum_bpm=210;
    std::array<float,5> time_offsets{};
    std::size_t minimum_frames=0;
};
bool essentia_adapted_kind(std::string_view) noexcept;
bool essentia_adapted_plan(const dataflow_runtime::NumericOperationNodeView&,EssentiaPlan&) noexcept;
bool essentia_adapted_storage(const EssentiaPlan&,std::size_t&) noexcept;
std::size_t essentia_adapted_object_bytes(EssentiaKind) noexcept;
std::unique_ptr<AdapterOperation> prepare_essentia_adapted(const EssentiaPlan&);
bool essentia_operation_kind(std::string_view) noexcept;
bool essentia_operation_plan(const dataflow_runtime::NumericOperationNodeView&,EssentiaPlan&) noexcept;
bool essentia_operation_storage(const EssentiaPlan&,std::size_t&) noexcept;
std::size_t essentia_operation_object_bytes(EssentiaKind) noexcept;
dataflow_runtime::NumericOperationPolicy essentia_operation_policy(const dataflow_runtime::NumericOperationNodeView&);
domain::ProcessingSupport assess_essentia_operation(const dataflow_runtime::NumericOperationNodeView&,
    const dataflow_runtime::NumericOperationProfile&) noexcept;
std::unique_ptr<AdapterOperation> prepare_essentia_operation(const dataflow_runtime::NumericOperationNode&);
}
