#pragma once
#include <domain/music/contracts.h>
#include <dsp_kernels/rhythm_timing.h>
#include <dsp_kernels/energy_phase.h>
#include <signal_contracts/data_frame.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace dsp_kernels::rhythm {struct ContextualAccent;}
namespace dataflow_runtime {
// Functional native timing is independent of optional execution measurements.
// The record/policy and provider ownership are pinned before preparation.
struct StreamingRhythmTimingPort {
    dsp_kernels::rhythm::TimingPreparation timing;
    std::string source_clock_domain;
    signal_contracts::Ratio source_tick_seconds{0,1};
    std::uint32_t source_sample_rate=0;
    std::uint64_t kernel_profile=0;
    bool (*resolve_dependency)(const void*,std::uint64_t prepared_context_generation,
        std::uint64_t ingress_ticket,const signal_contracts::FrameStamp&,
        dsp_kernels::rhythm::DependencyTiming&) noexcept=nullptr;
    const void* user=nullptr;
    std::shared_ptr<const void> owner;
    // Standalone PreparedGraph callers bind their actual owner generation.
    // GraphExecutor replaces this with its existing registered generation.
    std::optional<std::uint64_t> prepared_context_generation;
    // Explicit cold reservation for the shared provider/adapter allocation.
    // Runtime buffers and per-native slots are charged separately.
    std::size_t reserved_bytes=0;
};
struct StreamingPcmEnergyBinding {
    std::int32_t raw_node=0,rms_node=0,analyzer_node=0;
    std::uint16_t raw_port=0,rms_port=0;
    std::uint64_t requested_raw_end=0;
    dsp_kernels::rhythm::BeatPhaseUpdate policy=dsp_kernels::rhythm::BeatPhaseUpdate::OneShot;
    void (*observe_statistics)(void*,const dsp_kernels::rhythm::EnergyPhaseStatistics&) noexcept=nullptr;
    void* user=nullptr;
};
// Host-supplied route for the optional alternate grid. The same branch can
// remain prepared and warm while the Native analyzer ignores its decisions.
struct StreamingAlternateGridBinding {
    std::int32_t decision_node=-1;
    bool select=false;
};
enum class StreamingTempoSourceStatus : std::uint8_t {NoUpdate,MissingPcm,ZeroPcm,Discontinuity,InvalidUpdate,Available};
struct StreamingTempoWitnessKey {std::uint64_t producer_invocation=0,causal_ticket=0;};
struct StreamingTempoSelectionReceipt {
    dsp_kernels::rhythm::SelectedTempo selected;
    StreamingTempoSourceStatus alternate_status=StreamingTempoSourceStatus::NoUpdate;
    std::optional<dsp_kernels::rhythm::AlternateTempoInput> alternate;
    StreamingTempoWitnessKey comb_key,update_key;
};
struct StreamingPublicationReceipt;
// Called synchronously after owner issuance. The observer may copy the receipt
// within the call. Its user storage must live through the prepared context and
// callbacks must not reenter graph operations. This is the owner checkpoint.
struct StreamingSelectedTempoBinding {
    std::int32_t decision_node=-1,comb_node=-1;
    void (*receive)(void*,const StreamingPublicationReceipt&,std::uint64_t ingress,
        std::uint64_t publication_ns,const StreamingTempoSelectionReceipt&) noexcept=nullptr;
    void* user=nullptr;
};
using BeatPhaseUpdateRequest=domain::BeatPhaseUpdateRequest;
enum class StreamingPcmEnergyUnavailable {
    None,TimingRequired,IncompatibleClock,RankAndPhaseLeasesRequired,IncompatibleRoute,IncompatibleCadence
};
struct StreamingPcmEnergySelection {
    BeatPhaseUpdateRequest requested=BeatPhaseUpdateRequest::Auto;
    std::optional<dsp_kernels::rhythm::BeatPhaseUpdate> effective;
    StreamingPcmEnergyUnavailable unavailable=StreamingPcmEnergyUnavailable::None;
};
// Check owner authority before adding the optional PCM energy branch.
StreamingPcmEnergySelection select_streaming_pcm_energy(BeatPhaseUpdateRequest,const StreamingRhythmTimingPort*) noexcept;
enum class StreamingOutcomeDisposition : std::uint8_t {
    Pending=0,Issued=1,IssuedUnavailable=2,NoDeliveryMiss=3,RefusedBeforeUpdate=4
};
// Control delivery is explicit and is not an accepted native observation/K.
enum class StreamingControlDisposition : std::uint8_t {None=0,SourceUnavailable=1,Disabled=2};
enum class StreamingOutcomeFlag : std::uint32_t {
    AnalysisAccepted=1,CohortIssued=2,CohortUnavailable=4,NumericRoutingSuppressed=8,
    NoPublicationRollback=16,ObserverRegistered=32,ContextRetired=64,RefusedBeforeUpdate=128,
    OwnershipPreflightSucceeded=256,ClosureSnapshotSealed=512,CompletionAttached=1024,LivePublicInvalidated=2048
};
struct alignas(8) StreamingOutcomeHeader {
    std::uint64_t prepared_context_generation=0,producer_invocation=0,analysis_version=0,kernel_profile=0;
    std::uint16_t key_presence_mask=0;
    StreamingOutcomeDisposition disposition=StreamingOutcomeDisposition::Pending;
    std::uint8_t reserved35=0;
    dsp_kernels::rhythm::StreamingReason streaming_reason=dsp_kernels::rhythm::StreamingReason::None;
    std::uint16_t reserved38=0;
    std::uint32_t status_code=0,flags=0;
    bool operator==(const StreamingOutcomeHeader&) const noexcept=default;
};
struct alignas(8) StreamingOuterIdentity {
    std::uint64_t frame_epoch=0,frame_producer_epoch=0,frame_generation=0,frame_graph_revision=0;
    std::uint64_t frame_sequence=0,frame_source_sequence=0,delivery_graph_revision=0,delivery_epoch=0;
    std::int32_t source_node_id=0,analyzer_node_id=0;
    std::uint16_t source_port_id=0,reserved74=0;
    std::uint32_t identity_mask=0;
    bool operator==(const StreamingOuterIdentity&) const noexcept=default;
};
struct alignas(8) StreamingPublicationReceipt {
    StreamingOutcomeHeader header;
    StreamingOuterIdentity outer;
    bool operator==(const StreamingPublicationReceipt&) const noexcept=default;
};
// Cold opt-in. The serialized owner calls the sink once per usable issued
// analysis, with the old cohort already committed. Borrowed values must not
// survive the callback, which must not reenter graph operations. The caller
// keeps user alive for the lifetime of the prepared context and any clones.
struct StreamingContextualAccentSink {
    void (*receive)(void*,const StreamingPublicationReceipt&,std::uint64_t ingress_ticket,
        std::uint64_t owner_publication_ns,const dsp_kernels::rhythm::ContextualAccent&) noexcept=nullptr;
    void* user=nullptr;
};
static_assert(sizeof(StreamingOutcomeHeader)==48 && alignof(StreamingOutcomeHeader)==8);
static_assert(offsetof(StreamingOutcomeHeader,key_presence_mask)==32 && offsetof(StreamingOutcomeHeader,disposition)==34);
static_assert(offsetof(StreamingOutcomeHeader,streaming_reason)==36 && offsetof(StreamingOutcomeHeader,status_code)==40);
static_assert(offsetof(StreamingOutcomeHeader,flags)==44);
static_assert(sizeof(StreamingOuterIdentity)==80 && offsetof(StreamingOuterIdentity,identity_mask)==76);
static_assert(sizeof(StreamingPublicationReceipt)==128 && offsetof(StreamingPublicationReceipt,outer)==48);
}
