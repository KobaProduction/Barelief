#pragma once
#include "streaming_pcm_evidence.h"
#include <dsp_kernels/rhythm.h>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rhythm_replay::detail {
inline double decision_float64(std::uint64_t bits) noexcept {return std::bit_cast<double>(bits);}
enum StreamingEvidenceError : std::uint32_t {
    BadIngress=1, BadTerminal=2, MissingDependency=4, MissingClock=8,
    IncompleteCohort=16, DuplicatePort=32, MismatchedCohort=64, InvalidPayload=128,
    RecordCapacity=256, MultipleEvents=512, ProcessingFailure=1024, IncompleteInput=2048,
    WrongFrameCount=4096, MissingContent=8192
};
enum StreamingRecordFlag : std::uint16_t {
    HasInterval=1, FrequencyDependent=2, Discontinuity=4, HasDependency=8,
    HasFirstClock=16, HasLastClock=32, HasTop1=64, HasEvent=128, HasRawObservation=256, HasInvocation=512,
    HasOutcome=1024,HasSourceOffer=2048,HasOwnerClock=4096,HasOwnerMapping=8192,HasReceiverAcceptance=16384
};
// Every retained value is primitive and owning. Derived seconds and JSON are
// materialized after the processing interval, never retained as a second history.
struct StreamingFrameRecord {
    std::array<std::uint64_t,8> key{};
    std::int64_t sample_begin=0,stamp_ticks=0,tick_numerator=0,delay_numerator=0;
    std::uint64_t sample_count=0,tick_denominator=1,delay_denominator=1,latency_samples=0;
    std::array<std::uint64_t,3> dependency{};
    std::array<std::uint64_t,4> publication{};
    std::uint64_t receiver_acceptance_ns=0,receiver_source_frontier_end=0;
    double raw_observation=0;
    std::array<double,4> top1{};
    std::uint64_t event_sequence=0;
    std::array<double,3> event{};
    std::array<std::uint32_t,3> event_categories{};
    std::array<std::uint32_t,8> status{};
    std::array<std::array<std::uint16_t,2>,8> shapes{};
    std::array<std::byte,32> fingerprint{};
    std::uint32_t timing_kind=0;
    std::uint16_t flags=0,event_channels=0;
    std::uint8_t complete_mask=0,available_mask=0;
    bool event_omitted=false;
};
static_assert(sizeof(StreamingFrameRecord)<=512);
// Explicitly separate, paid schema2 trace storage. It does not enlarge the
// existing musical/window record or silently become free observer capacity.
struct StreamingTimingFrameRecord {
    dataflow_runtime::StreamingPublicationReceipt outcome;
    std::array<std::uint64_t,2> owner_publication{};
    std::array<std::byte,32> musical_fingerprint{};
    std::array<float,12> legacy{};
    std::array<std::uint32_t,12> legacy_status{};
    std::uint16_t legacy_complete_mask=0,legacy_available_mask=0;
    dataflow_runtime::StreamingControlDisposition control=dataflow_runtime::StreamingControlDisposition::None;
};
static_assert(sizeof(StreamingTimingFrameRecord)<=320);
// Diagnostic copies of already published decision payloads and slices. Storage is
// separately cold-prepared and charged; no sorting or new musical inference.
struct StreamingDecisionFrameRecord {
    static constexpr std::size_t forecast_begin=31;
    static constexpr std::array<std::size_t,4> refinement_columns{2,3,6,7};
    std::array<std::uint64_t,21> grid_estimate{};
    decltype(grid_estimate) tempo_dynamics{};
    std::array<std::uint64_t,4> forecast{};
    std::array<std::uint64_t,refinement_columns.size()> refinement{};
    std::array<std::uint64_t,378> alternatives{};
    std::array<std::uint64_t,26> state{};
    std::array<std::uint64_t,18> changes{};
    std::array<std::uint64_t,6> octave{};
};
struct StreamingContextualAccentRecord {
    dataflow_runtime::StreamingOutcomeHeader key;
    std::uint64_t ingress=0,source_end=0,owner_ns=0;
    dsp_kernels::rhythm::ContextualAccent accent;
};
enum class StreamingTempoReceiverStatus {Unavailable,Accepted,Uncertified,Expired};
struct StreamingSelectedTempoRecord {
    dataflow_runtime::StreamingOutcomeHeader key;
    std::uint64_t ingress=0,source_end=0,owner_ns=0;
    dataflow_runtime::StreamingTempoSelectionReceipt value;
    std::optional<std::uint64_t> receiver_ns;
    StreamingTempoReceiverStatus receiver_status=StreamingTempoReceiverStatus::Unavailable;
};
StreamingTempoReceiverStatus qualify_tempo_receiver(const StreamingSelectedTempoRecord&,
    const dsp_kernels::rhythm::ClockMappingRecord&) noexcept;
struct StreamingEvidenceState {
    StreamingEvidenceSettings settings;
    StreamingIngressLedger local_ledger;
    StreamingIngressLedger* ledger=&local_ledger;
    std::vector<StreamingFrameRecord> records;
    std::vector<StreamingTimingFrameRecord> timing_records;
    std::vector<StreamingDecisionFrameRecord> decision_records;
    std::vector<dataflow_runtime::StreamingPublicationReceipt> failures;
    std::vector<StreamingContextualAccentRecord> contextual_accents;
    std::vector<StreamingSelectedTempoRecord> selected_tempos;
    std::unique_ptr<StreamingEnergyPhase> energy_phase;
    std::size_t used=0;
    std::size_t failures_used=0;
    std::size_t contextual_used=0;
    std::size_t tempo_used=0,tempo_delivered=0;
    std::uint64_t emitted=0;
    std::uint32_t errors=0;
    bool prepared=false,finished=false,external_ledger=false;
    bool contextual_error=false;
    bool tempo_error=false;
};
struct StreamingEvidenceOwnership {
    std::size_t owner_object_bytes=0,impl_object_bytes=0,cohort_metadata_bytes=0;
};
QJsonObject streaming_evidence_report(const StreamingEvidenceState&,const StreamingEvidenceIdentity&,const StreamingEvidenceOwnership&);
std::optional<std::uint64_t> sample_receiver_clock(const StreamingEvidenceState&,std::uint64_t epoch,
    std::uint64_t not_before_ns) noexcept;
}
