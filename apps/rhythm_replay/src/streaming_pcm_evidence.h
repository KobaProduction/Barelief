#pragma once
#include "streaming_ingress_ledger.h"
#include "streaming_energy_phase.h"
#include <dataflow_runtime/runtime.h>
#include <rhythm_replay/replay.h>
#include <signal_contracts/streaming_rhythm_profile.h>
#include <QJsonObject>
#include <QString>
#include <memory>
#include <optional>
#include <string>

namespace rhythm_replay::detail {
struct StreamingEvidenceSettings {
    std::uint64_t prepared_context_generation=1,source_clock_epoch=1,intended_source_samples=0;
    domain::NodeId analyzer=-1;
    std::size_t ingress_capacity=0,frame_capacity=1456;
    std::string source_clock_domain="local";
    unsigned timing_kind=1;
    bool controlled_c1=false;
    bool postdurational_accents=false;
    bool selected_tempo=false;
    bool peak96_spectral_roles=false;
    std::optional<StreamingEnergyPhaseSettings> energy_phase;
    std::string policy_id,tempo_refinement="refine-when-needed";
    std::uint32_t budget_ops=30000,refinement_period_frames=1;
    std::optional<StreamingAdaptiveRefinement> adaptive_refinement;
    std::optional<dsp_kernels::rhythm::TimingPolicy> timing_policy;
    dsp_kernels::rhythm::ClockSource receiver_clock;
    std::optional<QString> owner_timing_declaration;
    std::uint32_t source_rate=signal_contracts::streaming_rhythm_profile::source_rate_hz;
    std::optional<std::uint64_t> source_file_samples;
};
const char* streaming_evidence_profile_id(bool corrected,bool source_prefix) noexcept;
QJsonObject streaming_adaptive_refinement_json(const StreamingAdaptiveRefinement&);
struct StreamingEvidenceIdentity {
    QString source_sha256,graph_sha256,binary_sha256;
    QString monotonic_provider="std.chrono.steady_clock.nanoseconds";
    std::uint32_t workers=0,packet_samples=0; // Zero means unrecorded, never an inferred CLI default.
};
// These primitive receipts are resolved from a borrowed runtime publication
// token in its owner callback. They are never inferred from packet numbering.
struct StreamingPublicationReceipt {
    std::uint64_t prepared_context_generation=1;
    std::optional<std::uint64_t> ingress_ticket,producer_invocation,monotonic_ns;
    std::optional<dataflow_runtime::StreamingPublicationReceipt> outcome;
};
class StreamingPcmEvidence {
public:
    StreamingPcmEvidence();
    ~StreamingPcmEvidence();
    StreamingPcmEvidence(const StreamingPcmEvidence&)=delete;
    StreamingPcmEvidence& operator=(const StreamingPcmEvidence&)=delete;
    // Cold preparation; cannot replace a context with an active ledger/cohort.
    bool prepare(const StreamingEvidenceSettings&);
    bool prepare(const StreamingEvidenceSettings&,StreamingIngressLedger&);
    StreamingIngressStatus accepted(std::uint64_t context_generation,std::uint64_t ticket,
        std::int64_t sample_begin,std::uint64_t sample_count,std::uint64_t offer_ns) noexcept;
    StreamingIngressStatus terminal(std::uint64_t context_generation,
        const dataflow_runtime::NumericTerminalEvent&) noexcept;
    // Synchronous bounded copies only; the borrowed event is never retained.
    void observe(const dataflow_runtime::NumericPortFrameView&,const StreamingPublicationReceipt&) noexcept;
    void observe_failure(const std::optional<dataflow_runtime::StreamingPublicationReceipt>&) noexcept;
    void observe_contextual_accent(const dataflow_runtime::StreamingPublicationReceipt&,std::uint64_t ingress,
        std::uint64_t publication_ns,const dsp_kernels::rhythm::ContextualAccent&) noexcept;
    void observe_selected_tempo(const dataflow_runtime::StreamingPublicationReceipt&,std::uint64_t ingress,
        std::uint64_t publication_ns,const dataflow_runtime::StreamingTempoSelectionReceipt&) noexcept;
    void emitted_target_samples(std::uint64_t count) noexcept;
    void processing_failed() noexcept;
    void finish() noexcept;
    bool complete() const noexcept;
    std::size_t frame_count() const noexcept;
    const StreamingIngressLedger& ledger() const noexcept;
    // JSON and strings are materialized only after processing has stopped.
    QJsonObject report(const StreamingEvidenceIdentity&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
