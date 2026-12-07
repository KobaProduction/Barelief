#pragma once
#include <dsp_kernels/rhythm_timing.h>
#include <dsp_kernels/rhythm.h>
#include <memory>
#include <span>

namespace dsp_kernels {class PreparedOnsets;class PreparedOnsetFusion;}
namespace dsp_kernels::rhythm {struct Frame;struct Event;}
namespace dsp_kernels::rhythm::detail {
inline constexpr std::size_t temporal_fixed_leaves=1943;
inline constexpr std::size_t temporal_group_leaves=120,temporal_channel_leaves=70;
inline constexpr std::size_t temporal_fixed_proofs=22;
enum class TemporalEndpoint : unsigned {
    LastOnset=0,StablePeriod=1,TrackingStart=2,PrimaryConflict=3,SubdivisionConflict=4,
    PreviousSupportedTempo=5,Anchor=6,SpectralLast=7,SpectralStable=8
};
struct TemporalStorageSize {
    std::size_t leaves=0,proofs=0,bytes=0;
};
TemporalStorageSize temporal_storage_size(unsigned channels,unsigned groups) noexcept;
struct DynamicsSnapshot {
    Estimate assessment;
    std::optional<float> rate;
    Change change;
};
struct TemporalState:LineageContext {
    TimingPreparation preparation;
    std::span<Lineage> leaves;
    std::span<PersistentTemporalProof> proofs;
    std::span<Lineage> flux,times,typed,seen,group_values;
    std::span<Lineage> fusion_pending,fusion_output,fusion_last_peaks,fusion_watermark,fusion_last_time;
    std::span<Lineage> spectral_initial,spectral_pending,events;
    unsigned channel_count=0,group_count=0;
    AnalysisTimingInput input;
    std::array<StageReceipt,9> stages{};
    StageReceipt last_sample;
    CompletionPort completion;
    Lineage previous_features,features,rank_input;
    std::array<Lineage,9> rank_groups{};
    std::array<bool,9> rank_group_used{};
    Lineage candidate_input;
    bool candidate_has_input=false;
    std::uint32_t rank_birth_begin=0;
    PersistentTemporalProof rank_dependencies;
    bool rank_has_input=false,rank_has_dependencies=false;
    PersistentTemporalProof decision;
    std::array<DynamicsSnapshot,4> dynamics;
    bool previous_supported_updated=false;
    bool processed=false;

    bool bind() noexcept;
    bool begin(const AnalysisTimingInput&,CompletionPort&) noexcept;
    StageReceipt complete(StreamingStage) noexcept;
    void reset_values() noexcept;
    PersistentTemporalProof& endpoint(unsigned index) noexcept {return proofs[group_count+index];}
    PersistentTemporalProof& acf() noexcept {return proofs[group_count+9];}
    PersistentTemporalProof& confirmed() noexcept {return proofs[group_count+10];}
    PersistentTemporalProof& acoustic() noexcept {return proofs[group_count+11];}
    PersistentTemporalProof& previous_creation() noexcept {return proofs[group_count+12];}
    std::span<PersistentTemporalProof> sealed() noexcept {return proofs.subspan(group_count+13,9);}
    std::span<const PersistentTemporalProof> sealed() const noexcept {return proofs.subspan(group_count+13,9);}
    void use(const Lineage&) noexcept;
    void use(const PersistentTemporalProof&) noexcept;
    void begin_rank() noexcept;
    void begin_candidate() noexcept;
    void use_candidate(const Lineage&) noexcept;
    void finish_candidate() noexcept;
    void begin_decision() noexcept;
    void use_decision(const PersistentTemporalProof&) noexcept;
    void use_group(unsigned,const Lineage&) noexcept;
    void reuse_rank_inputs() noexcept;
    PersistentTemporalProof finish_rank(StageReceipt) noexcept;
    PersistentTemporalProof primitive(Lineage,Primitive,const PersistentTemporalProof* dependency=nullptr) noexcept;
    void finish_onsets(PreparedOnsets&,StageReceipt) noexcept;
    void finish_fusion(PreparedOnsetFusion&,StageReceipt) noexcept;
};
struct TemporalOwner {
    std::unique_ptr<std::byte[]> storage;
    TemporalState* state=nullptr;
    std::size_t bytes=0;
    TemporalOwner()=default;
    ~TemporalOwner();
    TemporalOwner(TemporalOwner&&) noexcept;
    TemporalOwner& operator=(TemporalOwner&&) noexcept;
    TemporalOwner(const TemporalOwner&);
    TemporalOwner& operator=(const TemporalOwner&);
    bool prepare(const TimingPreparation&,unsigned channels,unsigned groups);
    bool copy_fresh(const TemporalOwner&) noexcept;
};
Lineage input_lineage(const TimingPolicy&,const AnalysisTimingInput&,double support,
    std::optional<signal_contracts::TimeBounds> bounds={}) noexcept;
void finish_lineage(Lineage&,StageReceipt,const ClockMappingRecord&) noexcept;
bool complete_lineage(const Lineage&) noexcept;
PersistentTemporalProof primitive_proof(const Lineage&,std::optional<double> lease) noexcept;
PersistentTemporalProof join_proof(const PersistentTemporalProof&,const PersistentTemporalProof&) noexcept;
PersistentTemporalProof historical_proof(const PersistentTemporalProof&,std::optional<double> lease) noexcept;
struct TemporalVerdict {
    TemporalStatus status=TemporalStatus::Unavailable;
    TemporalReason reason=TemporalReason::NoSupport;
};
TemporalVerdict temporal_verdict(const PersistentTemporalProof&,signal_contracts::TimeBounds publication) noexcept;
struct Engine;
struct Group;
void bind_temporal(Engine&) noexcept;
void begin_temporal_frame(Engine&,const Frame&) noexcept;
void finish_temporal_observer(Engine&,StageReceipt,bool explicit_events) noexcept;
void finish_temporal_events(Engine&,StageReceipt) noexcept;
void finish_temporal_tracking(Engine&,StageReceipt) noexcept;
Lineage event_lineage(const Engine&,const Event&) noexcept;
PersistentTemporalProof& group_temporal(Engine&,const Group&) noexcept;
void remember_endpoint(Engine&,TemporalEndpoint,Lineage,Primitive) noexcept;
void seal_temporal_output(Engine&,StageReceipt,bool unbound_accents=false,bool independent_accents=false) noexcept;
bool publication_patch(const Engine&,const PublicationInput&,PublicationPatch&,const AlternateTempoInput* alternate=nullptr,
    SelectedTempo* selected=nullptr) noexcept;
}
