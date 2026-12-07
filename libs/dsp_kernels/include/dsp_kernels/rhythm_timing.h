#pragma once
#include <signal_contracts/time_bounds.h>
#include <signal_contracts/window_timing.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace dsp_kernels::rhythm {
enum class TemporalStatus : std::uint8_t {Unavailable=0,CertifiedFresh=1,ProvedStale=2,Uncertified=3,NoFreshnessRequirement=4};
enum class TemporalReason : std::uint16_t {
    None=0,NoSupport=1,ClockUnavailable=2,MappingInvalid=3,MappingExpired=4,ProvenanceUnknown=5,
    DependencyUnavailable=6,CompletionUnavailable=7,FreshnessBoundUncertain=8,KnownComponentExpired=9,
    IncompatibleClockEpoch=10,InvalidBounds=11,DiagnosticProjection=12,HoldBoundUncertain=13
};
enum class ExpiryScope : std::uint8_t {Unknown=0,AllRequired=1,KnownWitnessesOnly=2,NoneRequired=3};
enum class TemporalEdge : std::uint8_t {RawHistory=0,CurrentEvidence=1,HistoricalDatum=2};
enum class Primitive : std::uint8_t {
    OnsetFusion=0,IOIGroup=1,CachedACF=2,AnchorSubdivision=3,PreviousSupportedTempo=4,
    ConfirmedChange=5,AcousticChange=6,DerivedTempo=7
};
enum class StreamingStage : std::uint8_t {
    StreamingInputMaterialized=1,ObserverEvents=2,Fusion=3,Tracking=4,CachedAcf=5,
    PreliminaryRank=6,FinalRank=7,AnalyticalResult=8,OwnerLinearization=9
};
enum class StreamingReason : std::uint16_t {
    None=0,ClockUnavailable=1,MappingInvalid=2,MappingExpired=3,IncompatibleClockEpoch=4,
    CounterOrder=5,InvalidBounds=6,Capacity=7,Layout=8,VersionOverflow=9,RetiredContext=10,
    Cancelled=11,StaleLineage=12,InputRejected=13,IdentityOverflow=14,InternalInvariant=15,ObserverDisabled=16
};
enum class ForecastDisposition : std::uint8_t {Unavailable=0,Timely=1,Late=2,Uncertified=3};
enum class ForecastReason : std::uint8_t {
    None=0,GridUnavailable=1,StaleSupport=2,InvalidTarget=3,InsufficientLeadBound=4,ClockUnavailable=5,
    MappingInvalid=6,VisibilityUnbounded=7,HorizonUncertain=8,FreshnessBoundUncertain=9,
    ProvedLeadViolation=10,MappingExpired=11,IncompatibleClockEpoch=12,InvalidBounds=13,ProvenanceUnknown=14
};
enum class ForecastHorizonKind : std::uint8_t {Unknown=0,NominalStrictFuture=1};
enum class ForecastHorizonCertificate : std::uint8_t {Unavailable=0,CertifiedPredictedGrid=1,Uncertified=2};
enum class PublicationBoundary : std::uint8_t {
    Unknown=0,OwnerCohortLinearization=1,FirstCohortOutputCallbackEntry=2,LastCohortOutputCallbackEntry=3
};
enum class SourceDataBoundary : std::uint8_t {Unknown=0,SourceOfferEntryReceipt=1,AcceptedSourceIngressReceipt=2};
enum class TimingDisposition : std::uint8_t {RefusedBeforeUpdate=0,AcceptedPending=1};
enum class ClockFlag : std::uint32_t {Nanoseconds=1,ProviderEpoch=2,Coherent=4};
enum class ReceiptFlag : std::uint32_t {Present=1,EpochVerified=2,CausalOrderVerified=4};
enum class DependencyFlag : std::uint32_t {
    Context=1,Ticket=2,AcceptedSourceEnd=4,SourceOffer=8,Mapping=16,ClockVerified=32,BoundaryVerified=64
};
inline constexpr auto dependency_identity_flags=std::uint32_t(DependencyFlag::Context)|
    std::uint32_t(DependencyFlag::Ticket)|std::uint32_t(DependencyFlag::AcceptedSourceEnd);
inline constexpr auto dependency_offer_flags=dependency_identity_flags|std::uint32_t(DependencyFlag::SourceOffer)|
    std::uint32_t(DependencyFlag::Mapping)|std::uint32_t(DependencyFlag::ClockVerified);
inline constexpr auto dependency_complete_flags=dependency_offer_flags|std::uint32_t(DependencyFlag::BoundaryVerified);
struct alignas(8) ClockReading {
    std::uint64_t ns=0,observed_provider_epoch=0;
    std::uint32_t flags=0,reason=0;
};
struct ClockSource {
    // The pinned implementation must be concurrently-call-safe, coherent,
    // noexcept and allocation-free. Const ownership alone is not that proof.
    ClockReading (*sample_clock)(const void*) noexcept=nullptr;
    const void* user=nullptr;
    std::shared_ptr<const void> owner;
};
struct alignas(8) StageReceipt {
    std::uint64_t ns=0;
    std::uint32_t flags=0,reason=0;
};
using StreamingInputReadyReceipt=StageReceipt;
using SourceOfferEntryReceipt=StageReceipt;
struct alignas(8) DependencyTiming {
    std::uint64_t context_generation=0,ticket=0,accepted_source_end=0,source_offer_ns=0;
    std::uint32_t flags=0,reason=0;
    std::uint64_t mapping_ref=0;
};
// Current timing evidence is closed. A new bit needs a deliberate contract update.
constexpr bool complete_dependency(const DependencyTiming& value) noexcept {
    return value.flags==dependency_complete_flags && !value.reason;
}
constexpr bool verified_dependency_offer(const DependencyTiming& value) noexcept {
    return !value.reason && (value.flags==dependency_offer_flags || value.flags==dependency_complete_flags);
}
struct AnalysisTimingInput {
    DependencyTiming dependency;
    StreamingInputReadyReceipt input_ready;
    // Both receipts cover the entire explicit Accent span in this Frame as
    // well as its features. This does not attest a separate producer.
    bool explicit_accents_share_dependency=false;
};
struct AlternateGridAnchor {
    std::uint64_t sample=0;
    DependencyTiming dependency;
    StageReceipt ready;
};
// Borrowed for one observation. The owner supplies four committed BTrack
// beat decisions with source-window starts and their actual RAW/readiness proofs.
struct AlternateGridInput {
    std::array<AlternateGridAnchor,4> anchors{};
    std::uint64_t source_epoch=0;
    std::uint32_t sample_rate_hz=0;
};
std::optional<std::uint64_t> median_beat_interval_samples(std::array<std::uint64_t,4>) noexcept;
struct TempoUpdateWitness {
    std::uint64_t sample=0;
    DependencyTiming dependency;
    StageReceipt ready;
};
// The prepared owner attests one genuine BTrack estimator update using a new
// comb observation. The witnesses keep original, not selected-publication, clocks.
struct AlternateTempoInput {
    double bpm=0;
    std::uint64_t source_epoch=0;
    TempoUpdateWitness comb,update;
};
enum class SelectedTempoMethod : std::uint8_t {None=0,StreamingRhythm=1,BTrack=2};
enum class SelectedTempoRejection : std::uint8_t {None=0,StreamingConflict=1,IncompatibleCandidate=2};
struct SelectedTempo {
    SelectedTempoMethod method=SelectedTempoMethod::None;
    TemporalStatus timing_status=TemporalStatus::Unavailable;
    TemporalReason timing_reason=TemporalReason::NoSupport;
    std::optional<double> bpm,t_obs_s;
    std::optional<std::uint64_t> ready_ns;
    std::optional<signal_contracts::TimeBounds> expiry_s;
    SelectedTempoRejection rejection=SelectedTempoRejection::None;
};
struct AccentSourceBinding {
    std::uint64_t source_id=0;
    std::uint32_t provenance=0,group=0;
    bool operator==(const AccentSourceBinding&) const noexcept=default;
};
using AccentSourceBindings=std::array<AccentSourceBinding,2>;
// The caller owns an immutable, complete source batch through this analysis
// window, including an explicit count of zero. Complete is the source's
// actual delivery receipt for these observations on the prepared clock.
struct AccentSourceReceipt {
    AccentSourceBinding source;
    std::uint64_t epoch=0,profile=0,sequence=0,sample_index=0;
    double covered_through_s=0;
    std::uint32_t event_count=0;
    DependencyTiming dependency;
    StageReceipt materialized,complete;
};
struct AnalysisAcceptance;
struct CompletionPort {
    StageReceipt (*sample_clock)(void*,StreamingStage,std::uint64_t analysis_version) noexcept=nullptr;
    void* user=nullptr;
    // Optional caller-owned receipt, written at the admission boundary before
    // the first analytical mutation. It is not retained after the call.
    AnalysisAcceptance* acceptance=nullptr;
};
struct AnalysisAcceptance {
    bool accepted=false;
    std::uint64_t analysis_version=0;
    TimingDisposition timing_disposition=TimingDisposition::RefusedBeforeUpdate;
};
enum class MappingFlag : std::uint32_t {
    Provider=1,ProviderEpoch=2,SourceDomain=4,SourceEpoch=8,Reference=16,MonotonicOrigin=32,
    SourceOrigin=64,AffineRate=128,OffsetError=256,DriftError=512,Validity=1024,CoordinateError=2048,SampleOrigin=4096
};
inline constexpr auto complete_mapping_flags=std::uint32_t(MappingFlag::Provider)|std::uint32_t(MappingFlag::ProviderEpoch)|
    std::uint32_t(MappingFlag::SourceDomain)|std::uint32_t(MappingFlag::SourceEpoch)|std::uint32_t(MappingFlag::Reference)|
    std::uint32_t(MappingFlag::MonotonicOrigin)|std::uint32_t(MappingFlag::SourceOrigin)|std::uint32_t(MappingFlag::AffineRate)|
    std::uint32_t(MappingFlag::OffsetError)|std::uint32_t(MappingFlag::DriftError)|std::uint32_t(MappingFlag::Validity)|
    std::uint32_t(MappingFlag::CoordinateError)|std::uint32_t(MappingFlag::SampleOrigin);
struct ClockMappingRecord {
    std::uint64_t provider_id=0,provider_epoch=0,source_domain_id=0,source_epoch=0,mapping_ref=0;
    std::uint64_t monotonic_origin_ns=0,valid_ns_begin=0,valid_ns_end=0;
    std::int64_t source_origin_sample=0;
    double source_origin_s=0,affine_rate=0,offset_error_s=0,drift_error=0,coordinate_error_s=0;
    std::uint32_t flags=0;
};
constexpr bool exact_source_mapping(const ClockMappingRecord& mapping) noexcept {
    return mapping.flags==complete_mapping_flags && mapping.source_origin_sample==0 && mapping.source_origin_s==0 &&
        mapping.affine_rate==1 && mapping.offset_error_s==0 && mapping.drift_error==0 && mapping.coordinate_error_s==0;
}
struct TimingPolicy {
    ClockMappingRecord mapping;
    std::array<std::optional<double>,8> leases;
    std::optional<double> required_lead_s,visibility_lag_bound_s;
    signal_contracts::WindowTimingConvention window;
    PublicationBoundary visibility_boundary=PublicationBoundary::Unknown;
    SourceDataBoundary source_boundary=SourceDataBoundary::SourceOfferEntryReceipt;
};
struct TimingPreparation {
    TimingPolicy policy;
    ClockSource clock;
};
struct PublicationInput {
    std::uint64_t context_generation=0,producer_invocation=0,analysis_version=0,kernel_profile=0;
    std::uint16_t key_presence_mask=0;
    ClockReading publication;
    PublicationBoundary boundary=PublicationBoundary::Unknown;
};
enum class LineageFlag : std::uint16_t {
    SupportNominal=1,SupportBounds=2,SourceData=4,Input=8,Result=16,Identity=32,
    CompleteSupport=64,CompleteSource=128,CompleteInput=256,CompletionChecked=512,
    ContentBoundsValid=1024,SourceMappingValid=2048,InputMappingValid=4096,ResultMappingValid=8192
};
enum class ExpiryFlag : std::uint8_t {
    AllRequiredKnown=1,SomeRequiredUnknown=2,WitnessBoundsValid=4,OwnLease=8,HistoricalPolicy=16
};
enum class ProofFlag : std::uint32_t {
    DependencyBound=1,CompleteDependency=2,CompletionChecked=4,Sealed=8,CreationAudit=16
};
// Copies preserve this logical identity. Physical slots are never witnesses.
struct alignas(8) Lineage {
    double support_nominal=0,support_lower=0,support_upper=0;
    std::uint64_t source_data_ns=0,input_ns=0,result_ns=0,analysis_version=0;
    std::uint32_t birth_ordinal=0;
    std::uint16_t flags=0,reason=0;
};
namespace detail {
// Numerical metadata only: no clock/provider, leases, musical decisions or
// Output owner. The enclosing sidecar owns these canonical counters/arena;
// standalone kernels leave the context null. Fusion borrows onset rows read-only.
struct LineageContext {
    Lineage current;
    std::uint64_t analysis_version=0;
    std::uint32_t birth_ordinal=0;
    StreamingReason failure=StreamingReason::None;
    std::span<Lineage> onset_values;
    Lineage mint(Lineage) noexcept;
};
Lineage join_lineage(const Lineage&,const Lineage&) noexcept;
}
struct alignas(8) ExpiryEnvelope {
    double lower=0,upper=0;
    std::uint64_t witness_id=0,witness_version=0;
    std::uint16_t presence=0;
    ExpiryScope scope=ExpiryScope::Unknown;
    std::uint8_t flags=0;
    std::uint32_t reason=0;
};
struct alignas(8) PersistentTemporalProof {
    Lineage lineage;
    ExpiryEnvelope expiry;
    std::uint64_t dependency_ready_ns=0,dependency_witness_id=0,dependency_witness_version=0;
    std::uint32_t flags=0,reason=0;
};
// The finalizer owns this compact overlay, not another Output/history clone.
// Alternatives, Events and EventSequence are read from the sealed raw Output.
struct PublicationPatch {
    std::array<double,6*21> estimates{};
    std::array<double,26> state{};
    std::array<std::uint64_t,95> diagnostics{};
    std::array<float,12> legacy{};
    std::array<double,2*9> changes{};
    std::array<double,6> octave{};
    std::uint16_t legacy_present=0;
    bool available=false;
};
bool valid_timing_policy(const TimingPolicy&) noexcept;
bool same_timing_policy(const TimingPolicy&,const TimingPolicy&) noexcept;
std::optional<signal_contracts::BoundedSeconds> mapped_time(const ClockMappingRecord&,std::uint64_t) noexcept;
TemporalReason mapping_reason(const ClockMappingRecord&,std::uint64_t) noexcept;
static_assert(sizeof(ClockReading)==24 && sizeof(StageReceipt)==16 && sizeof(DependencyTiming)==48);
static_assert(sizeof(Lineage)==64 && sizeof(ExpiryEnvelope)==40 && sizeof(PersistentTemporalProof)==136);
}
