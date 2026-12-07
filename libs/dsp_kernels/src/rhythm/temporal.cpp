#include "temporal_state.h"
#include "state.h"
#include <algorithm>
#include <limits>
#include <utility>

namespace dsp_kernels::rhythm::detail {
namespace {
constexpr std::uint16_t bit(LineageFlag flag) noexcept {return std::uint16_t(flag);}
bool has(const Lineage& value,LineageFlag flag) noexcept {return (value.flags&bit(flag))!=0;}
bool receipt_present(StageReceipt value) noexcept {return (value.flags&7)==7 && !(value.flags&~7U) && !value.reason;}
bool receipt_known(StageReceipt value) noexcept {return (value.flags&3)==3 && !(value.flags&~7U) && !value.reason;}
constexpr std::uint16_t complete_flags=bit(LineageFlag::CompleteSupport)|bit(LineageFlag::CompleteSource)|
    bit(LineageFlag::CompleteInput)|bit(LineageFlag::CompletionChecked);
constexpr std::uint16_t mapping_flags=bit(LineageFlag::ContentBoundsValid)|bit(LineageFlag::SourceMappingValid)|
    bit(LineageFlag::InputMappingValid)|bit(LineageFlag::ResultMappingValid);
void input_counter(Lineage& value,std::uint64_t ns,LineageFlag present,LineageFlag mapped,const ClockMappingRecord& mapping) noexcept {
    value.flags|=bit(present);
    if(mapping_reason(mapping,ns)==TemporalReason::None)value.flags|=bit(mapped);
}
void copy_expiry_witness(ExpiryEnvelope& target,const ExpiryEnvelope& source) noexcept {
    target.upper=source.upper;target.witness_id=source.witness_id;target.witness_version=source.witness_version;
    target.presence|=6;target.flags|=std::uint8_t(ExpiryFlag::WitnessBoundsValid);
}
bool valid_witness(const ExpiryEnvelope& value) noexcept {
    return (value.presence&6)==6 && (value.flags&std::uint8_t(ExpiryFlag::WitnessBoundsValid));
}
ExpiryEnvelope intersect_expiry(const ExpiryEnvelope& a,const ExpiryEnvelope& b) noexcept {
    ExpiryEnvelope result;
    const bool known=(a.flags&b.flags&std::uint8_t(ExpiryFlag::AllRequiredKnown))!=0;
    if(valid_witness(a))copy_expiry_witness(result,a);
    if(valid_witness(b) && (!valid_witness(result) || b.upper<result.upper))copy_expiry_witness(result,b);
    if(known){result.lower=std::min(a.lower,b.lower);result.presence|=1;result.flags|=1;result.scope=ExpiryScope::AllRequired;}
    else {result.flags|=2;result.scope=valid_witness(result)?ExpiryScope::KnownWitnessesOnly:ExpiryScope::Unknown;}
    return result;
}
bool same_clock(const ClockSource& a,const ClockSource& b) noexcept {
    return a.sample_clock==b.sample_clock && a.user==b.user && a.owner.get()==b.owner.get() &&
        !a.owner.owner_before(b.owner) && !b.owner.owner_before(a.owner);
}
void allocate_temporal_storage(TemporalOwner& owner,const TemporalStorageSize& size) {
    owner.storage=std::make_unique<std::byte[]>(size.bytes);owner.bytes=size.bytes;
    owner.state=std::construct_at(reinterpret_cast<TemporalState*>(owner.storage.get()));
    auto* leaves=reinterpret_cast<Lineage*>(owner.storage.get()+sizeof(TemporalState));
    auto* proofs=reinterpret_cast<PersistentTemporalProof*>(leaves+size.leaves);
    std::uninitialized_value_construct_n(leaves,size.leaves);std::uninitialized_value_construct_n(proofs,size.proofs);
    owner.state->leaves={leaves,size.leaves};owner.state->proofs={proofs,size.proofs};
}
void input_support(Lineage& result,double support,std::optional<signal_contracts::TimeBounds> bounds) noexcept {
    if(signal_contracts::point_time_bounds(support)){result.support_nominal=support;result.flags|=bit(LineageFlag::SupportNominal);}
    if(bounds && signal_contracts::valid_time_bounds(*bounds) && bounds->lower<=support && support<=bounds->upper){
        result.support_lower=bounds->lower;result.support_upper=bounds->upper;
        result.flags|=bit(LineageFlag::SupportBounds)|bit(LineageFlag::CompleteSupport)|bit(LineageFlag::ContentBoundsValid);
    }
}
void materialized_input_lineage(Lineage& result,StageReceipt receipt,const ClockMappingRecord& mapping) noexcept {
    if(!receipt_known(receipt))return;
    result.input_ns=receipt.ns;
    input_counter(result,result.input_ns,LineageFlag::Input,LineageFlag::InputMappingValid,mapping);
    result.flags|=bit(LineageFlag::CompleteInput);
    result.result_ns=receipt.ns;result.flags|=bit(LineageFlag::Result);
    if(result.flags&bit(LineageFlag::InputMappingValid))result.flags|=bit(LineageFlag::ResultMappingValid);
    if(receipt_present(receipt) && (!has(result,LineageFlag::SourceData) || result.result_ns>=result.source_data_ns))
        result.flags|=bit(LineageFlag::CompletionChecked);
}
bool completion_after_dependencies(const Lineage& value,std::uint64_t ns,std::uint64_t previous,bool previous_known) noexcept {
    if(has(value,LineageFlag::SourceData) && ns<value.source_data_ns)return false;
    if(has(value,LineageFlag::Input) && ns<value.input_ns)return false;
    return !previous_known || ns>=previous;
}
std::span<Lineage> take_lineage(std::span<Lineage>& remaining,std::size_t count) noexcept {
    const auto result=remaining.first(count);remaining=remaining.subspan(count);return result;
}
void bind_onset_storage(TemporalState& state,std::span<Lineage>& remaining) noexcept {
    state.onset_values=take_lineage(remaining,70*state.channel_count);
    state.fusion_pending=take_lineage(remaining,256);state.fusion_output=take_lineage(remaining,256);state.fusion_last_peaks=take_lineage(remaining,8);
    state.fusion_watermark=take_lineage(remaining,1);state.fusion_last_time=take_lineage(remaining,1);
    state.spectral_initial=take_lineage(remaining,23);state.spectral_pending=take_lineage(remaining,23);state.events=take_lineage(remaining,256);
}
PersistentTemporalProof rank_result(const TemporalState& state,Lineage lineage,StageReceipt receipt) noexcept {
    PersistentTemporalProof result;result.lineage=lineage;
    if(state.rank_has_dependencies)result.expiry=state.rank_dependencies.expiry;
    if(!receipt_present(receipt) && result.expiry.witness_version==state.analysis_version && result.expiry.witness_id>state.rank_birth_begin)
        result.expiry={};
    result.dependency_ready_ns=state.rank_dependencies.lineage.result_ns;
    result.dependency_witness_id=state.rank_dependencies.lineage.birth_ordinal;
    result.dependency_witness_version=state.rank_dependencies.lineage.analysis_version;
    return result;
}
}
TemporalStorageSize temporal_storage_size(unsigned channels,unsigned groups) noexcept {
    if(!channels || channels>8 || !groups || groups>8)return {};
    TemporalStorageSize result{temporal_fixed_leaves+temporal_group_leaves*groups+temporal_channel_leaves*channels,
        temporal_fixed_proofs+groups,0};
    result.bytes=sizeof(TemporalState)+result.leaves*sizeof(Lineage)+result.proofs*sizeof(PersistentTemporalProof);
    return result;
}
TemporalOwner::~TemporalOwner(){if(state)std::destroy_at(state);}
TemporalOwner::TemporalOwner(TemporalOwner&& other) noexcept:storage(std::move(other.storage)),
    state(std::exchange(other.state,nullptr)),bytes(std::exchange(other.bytes,0)){}
TemporalOwner& TemporalOwner::operator=(TemporalOwner&& other) noexcept {
    if(this==&other)return *this;
    if(state)std::destroy_at(state);
    storage=std::move(other.storage);state=std::exchange(other.state,nullptr);bytes=std::exchange(other.bytes,0);return *this;
}
TemporalOwner::TemporalOwner(const TemporalOwner& other) {
    if(!other.state)return;
    const auto& source=*other.state;
    storage=std::make_unique<std::byte[]>(other.bytes);bytes=other.bytes;
    state=std::construct_at(reinterpret_cast<TemporalState*>(storage.get()),source);
    auto* leaves=reinterpret_cast<Lineage*>(storage.get()+sizeof(TemporalState));
    auto* proofs=reinterpret_cast<PersistentTemporalProof*>(leaves+source.leaves.size());
    state->leaves={leaves,source.leaves.size()};state->proofs={proofs,source.proofs.size()};
    std::uninitialized_copy(source.leaves.begin(),source.leaves.end(),leaves);
    std::uninitialized_copy(source.proofs.begin(),source.proofs.end(),proofs);
    state->completion={};state->bind();
}
TemporalOwner& TemporalOwner::operator=(const TemporalOwner& other) {
    if(this!=&other){TemporalOwner copy(other);*this=std::move(copy);}return *this;
}
bool TemporalOwner::prepare(const TimingPreparation& preparation,unsigned channels,unsigned groups) {
    const auto size=temporal_storage_size(channels,groups);
    if(!size.bytes || !valid_timing_policy(preparation.policy))return false;
    TemporalOwner next;allocate_temporal_storage(next,size);next.state->preparation=preparation;
    next.state->channel_count=channels;next.state->group_count=groups;
    if(!next.state->bind())return false;
    *this=std::move(next);return true;
}
bool TemporalOwner::copy_fresh(const TemporalOwner& other) noexcept {
    if(!state || !other.state || state->processed || bytes!=other.bytes)return false;
    if(!same_clock(state->preparation.clock,other.state->preparation.clock) ||
        !same_timing_policy(state->preparation.policy,other.state->preparation.policy))return false;
    const auto leaves=state->leaves;const auto proofs=state->proofs;
    *state=*other.state;state->leaves=leaves;state->proofs=proofs;state->completion={};
    state->bind();
    std::copy(other.state->leaves.begin(),other.state->leaves.end(),leaves.begin());
    std::copy(other.state->proofs.begin(),other.state->proofs.end(),proofs.begin());return true;
}
bool TemporalState::begin(const AnalysisTimingInput& value,CompletionPort& port) noexcept {
    if(analysis_version==UINT64_MAX)return false;
    ++analysis_version;birth_ordinal=0;failure=StreamingReason::None;input=value;completion=port;stages.fill({});processed=true;
    stages[0]=value.input_ready;last_sample=value.input_ready;
    return true;
}
StageReceipt TemporalState::complete(StreamingStage stage) noexcept {
    StageReceipt value;
    if(completion.sample_clock)value=completion.sample_clock(completion.user,stage,analysis_version);
    if(receipt_known(value) && receipt_known(last_sample) && value.ns<last_sample.ns)
        value={0,0,std::uint32_t(StreamingReason::CounterOrder)};
    if(value.reason==std::uint32_t(StreamingReason::CounterOrder))failure=StreamingReason::CounterOrder;
    if(!receipt_known(value)){
        value.flags=0;
        if(failure==StreamingReason::None)failure=value.reason && value.reason<=16?StreamingReason(value.reason):StreamingReason::ClockUnavailable;
    }
    else last_sample=value;
    stages[unsigned(stage)-1]=value;return value;
}
void TemporalState::reset_values() noexcept {
    std::fill(leaves.begin(),leaves.end(),Lineage{});std::fill(proofs.begin(),proofs.end(),PersistentTemporalProof{});
    current={};previous_features={};features={};rank_input={};rank_dependencies={};stages.fill({});
}
Lineage input_lineage(const TimingPolicy& policy,const AnalysisTimingInput& input,double support,
    std::optional<signal_contracts::TimeBounds> bounds) noexcept {
    Lineage result;
    input_support(result,support,bounds);
    if(complete_dependency(input.dependency) && input.dependency.mapping_ref==policy.mapping.mapping_ref){
        result.source_data_ns=input.dependency.source_offer_ns;
        input_counter(result,result.source_data_ns,LineageFlag::SourceData,LineageFlag::SourceMappingValid,policy.mapping);
        result.flags|=bit(LineageFlag::CompleteSource);
    }
    materialized_input_lineage(result,input.input_ready,policy.mapping);
    return result;
}
void finish_lineage(Lineage& value,StageReceipt receipt,const ClockMappingRecord& mapping) noexcept {
    const auto dependency=value.result_ns;const bool dependency_known=has(value,LineageFlag::Result);
    const bool dependencies_checked=has(value,LineageFlag::CompletionChecked);
    value.flags&=~(bit(LineageFlag::Result)|bit(LineageFlag::ResultMappingValid)|bit(LineageFlag::CompletionChecked));
    if(!receipt_known(receipt))return;
    value.result_ns=receipt.ns;value.flags|=bit(LineageFlag::Result);
    if(mapping_reason(mapping,receipt.ns)==TemporalReason::None)value.flags|=bit(LineageFlag::ResultMappingValid);
    if(!completion_after_dependencies(value,receipt.ns,dependency,dependency_known))return;
    if(dependencies_checked && receipt_present(receipt))value.flags|=bit(LineageFlag::CompletionChecked);
}
bool complete_lineage(const Lineage& value) noexcept {
    constexpr auto required=complete_flags|mapping_flags|bit(LineageFlag::SupportNominal)|bit(LineageFlag::SupportBounds)|
        bit(LineageFlag::SourceData)|bit(LineageFlag::Input)|bit(LineageFlag::Result)|bit(LineageFlag::Identity);
    return (value.flags&required)==required && !(value.flags&0xc000) && !value.reason;
}
PersistentTemporalProof primitive_proof(const Lineage& lineage,std::optional<double> lease) noexcept {
    PersistentTemporalProof result;result.lineage=lineage;
    result.dependency_ready_ns=lineage.result_ns;result.dependency_witness_id=lineage.birth_ordinal;
    result.dependency_witness_version=lineage.analysis_version;
    if(!complete_lineage(lineage) || !lease){result.expiry.flags=2;return result;}
    const auto duration=signal_contracts::point_time_bounds(*lease);
    const auto expiry=duration?signal_contracts::add_time_bounds({lineage.support_lower,lineage.support_upper},*duration):std::nullopt;
    if(!expiry || *lease<0){result.expiry.flags=2;return result;}
    result.expiry={expiry->lower,expiry->upper,lineage.birth_ordinal,lineage.analysis_version,7,ExpiryScope::AllRequired,13,0};
    result.flags=std::uint32_t(ProofFlag::DependencyBound)|std::uint32_t(ProofFlag::CompleteDependency)|std::uint32_t(ProofFlag::CompletionChecked);
    return result;
}
PersistentTemporalProof join_proof(const PersistentTemporalProof& a,const PersistentTemporalProof& b) noexcept {
    PersistentTemporalProof result;result.lineage=join_lineage(a.lineage,b.lineage);result.expiry=intersect_expiry(a.expiry,b.expiry);
    const auto& ready=a.dependency_ready_ns>=b.dependency_ready_ns?a:b;
    result.dependency_ready_ns=ready.dependency_ready_ns;result.dependency_witness_id=ready.dependency_witness_id;
    result.dependency_witness_version=ready.dependency_witness_version;result.flags=a.flags&b.flags;result.reason=a.reason?a.reason:b.reason;
    return result;
}
PersistentTemporalProof historical_proof(const PersistentTemporalProof& creation,std::optional<double> lease) noexcept {
    auto result=primitive_proof(creation.lineage,lease);
    result.expiry.flags|=std::uint8_t(ExpiryFlag::HistoricalPolicy);
    result.flags|=std::uint32_t(ProofFlag::CreationAudit);return result;
}
TemporalVerdict temporal_verdict(const PersistentTemporalProof& value,signal_contracts::TimeBounds publication) noexcept {
    if(!signal_contracts::valid_time_bounds(publication))return {TemporalStatus::Unavailable,TemporalReason::InvalidBounds};
    if(valid_witness(value.expiry) && publication.lower>value.expiry.upper)
        return {TemporalStatus::ProvedStale,TemporalReason::KnownComponentExpired};
    if(!complete_lineage(value.lineage))return {TemporalStatus::Uncertified,TemporalReason::ProvenanceUnknown};
    if((value.expiry.flags&1) && (value.expiry.presence&7)==7 && publication.upper<=value.expiry.lower)
        return {TemporalStatus::CertifiedFresh,TemporalReason::None};
    return {TemporalStatus::Uncertified,TemporalReason::FreshnessBoundUncertain};
}
bool TemporalState::bind() noexcept {
    auto remaining=leaves;
    if(leaves.size()!=temporal_storage_size(channel_count,group_count).leaves)return false;
    flux=take_lineage(remaining,511);times=take_lineage(remaining,96);typed=take_lineage(remaining,256);seen=take_lineage(remaining,256);group_values=take_lineage(remaining,120*group_count);
    bind_onset_storage(*this,remaining);
    return remaining.empty();
}
void TemporalState::use(const Lineage& value) noexcept {
    rank_input=rank_has_input?join_lineage(rank_input,value):value;rank_has_input=true;
}
void TemporalState::use(const PersistentTemporalProof& value) noexcept {
    use(value.lineage);rank_dependencies=rank_has_dependencies?join_proof(rank_dependencies,value):value;rank_has_dependencies=true;
}
void TemporalState::begin_rank() noexcept {
    rank_input={};rank_dependencies={};rank_has_input=false;rank_has_dependencies=false;
    rank_groups.fill({});rank_group_used.fill(false);rank_birth_begin=birth_ordinal;
}
void TemporalState::reuse_rank_inputs() noexcept {
    // Keep public witness identities stable. The old preliminary pass consumed
    // one ordinal per candidate proof, per used group and for the rank result.
    // Ordinals reset per frame; rank uses at most 8376 proposals and 42 retains.
    const auto offset=birth_ordinal-rank_birth_begin+1+
        std::uint32_t(std::count(rank_group_used.begin(),rank_group_used.end(),true));
    const auto rebase=[&](auto& id,std::uint64_t version){
        if(version==analysis_version && id>rank_birth_begin && id<=birth_ordinal)id+=offset;
    };
    rebase(rank_input.birth_ordinal,rank_input.analysis_version);
    rebase(rank_dependencies.lineage.birth_ordinal,rank_dependencies.lineage.analysis_version);
    rebase(rank_dependencies.expiry.witness_id,rank_dependencies.expiry.witness_version);
    rebase(rank_dependencies.dependency_witness_id,rank_dependencies.dependency_witness_version);
    rank_birth_begin+=offset;birth_ordinal+=offset;
}
PersistentTemporalProof TemporalState::finish_rank(StageReceipt receipt) noexcept {
    for(unsigned i=0;i<rank_groups.size();++i)if(rank_group_used[i]){
        auto value=rank_groups[i];finish_lineage(value,receipt,preparation.policy.mapping);
        use(primitive(value,Primitive::IOIGroup));
    }
    auto lineage=rank_input;finish_lineage(lineage,receipt,preparation.policy.mapping);lineage=mint(lineage);
    return rank_result(*this,lineage,receipt);
}
void TemporalState::begin_candidate() noexcept {candidate_input={};candidate_has_input=false;}
void TemporalState::use_candidate(const Lineage& value) noexcept {
    candidate_input=candidate_has_input?join_lineage(candidate_input,value):value;candidate_has_input=true;
}
void TemporalState::finish_candidate() noexcept {
    if(candidate_has_input)use(primitive(candidate_input,Primitive::AnchorSubdivision));
}
void TemporalState::use_group(unsigned index,const Lineage& value) noexcept {
    if(index>=rank_groups.size())return;
    rank_groups[index]=value;rank_group_used[index]=true;
}
PersistentTemporalProof TemporalState::primitive(Lineage value,Primitive kind,const PersistentTemporalProof* dependency) noexcept {
    if(dependency)value=join_lineage(value,dependency->lineage);
    auto result=primitive_proof(mint(value),preparation.policy.leases[unsigned(kind)]);
    if(dependency)result.expiry=intersect_expiry(result.expiry,dependency->expiry);
    return result;
}
void bind_temporal(Engine& engine) noexcept {
    auto* value=engine.temporal;if(!value)return;
    engine.flux.temporal=value->flux;engine.times.temporal=value->times;engine.typed.temporal=value->typed;engine.seen.temporal=value->seen;
    for(unsigned i=0;i<value->group_count;++i){
        engine.groups.values[i].times.temporal=value->group_values.subspan(i*120,96);
        engine.groups.values[i].strong.temporal=value->group_values.subspan(i*120+96,24);
    }
    engine.spectral_initial.temporal=value->spectral_initial;engine.spectral_pending.temporal=value->spectral_pending;
    engine.onsets.temporal_=value;engine.onsets.lineage_=value->onset_values;
    engine.onset_fusion.temporal_=value;
    engine.onset_fusion.lineage_={value->fusion_pending.data(),522};
}
void begin_temporal_frame(Engine& engine,const Frame& frame) noexcept {
    auto* value=engine.temporal;if(!value)return;
    value->current=value->mint(input_lineage(value->preparation.policy,value->input,frame.t_obs,frame.support_bounds));
    value->features=engine.width?join_lineage(value->current,value->previous_features):value->current;
    value->features=value->mint(value->features);
    value->dynamics.fill({});value->previous_supported_updated=false;
}
void finish_temporal_observer(Engine& engine,StageReceipt receipt,bool explicit_events) noexcept {
    auto* value=engine.temporal;if(!value)return;
    finish_lineage(value->features,receipt,value->preparation.policy.mapping);
    if(!explicit_events){value->finish_onsets(engine.onsets,receipt);return;}
    if(value->input.explicit_accents_share_dependency)finish_temporal_events(engine,receipt);
}
namespace {
void annotate_event_ready(Engine& engine,const TemporalState& value,StageReceipt receipt) noexcept {
    const auto ready=mapped_time(value.preparation.policy.mapping,receipt.ns);
    for(std::size_t i=0;i<engine.out.event_count;++i){
        const auto& proof=value.events[i];
        engine.out.events[i].t_ready=receipt_known(receipt) && ready && has(proof,LineageFlag::SourceMappingValid) &&
            has(proof,LineageFlag::ResultMappingValid)?std::optional{ready->value}:std::nullopt;
    }
}
}
namespace {
void finish_event_lineages(TemporalState& value,StageReceipt receipt) noexcept {
    const auto finish=[&](std::span<Lineage> slots){for(auto& lineage:slots)if(lineage.analysis_version==value.analysis_version)
        finish_lineage(lineage,receipt,value.preparation.policy.mapping);};
    finish(value.times);finish(value.typed);finish(value.seen);finish(value.group_values);finish(value.events);
}
}

void finish_temporal_events(Engine& engine,StageReceipt receipt) noexcept {
    auto* value=engine.temporal;if(!value)return;
    finish_event_lineages(*value,receipt);
    auto& onset=value->endpoint(unsigned(TemporalEndpoint::LastOnset));
    if(onset.lineage.analysis_version==value->analysis_version){
        finish_lineage(onset.lineage,receipt,value->preparation.policy.mapping);
        onset=primitive_proof(onset.lineage,value->preparation.policy.leases[unsigned(Primitive::OnsetFusion)]);
    }
    annotate_event_ready(engine,*value,receipt);
}
void TemporalState::finish_onsets(PreparedOnsets& onsets,StageReceipt receipt) noexcept {
    (void)onsets;
    for(unsigned channel=0;channel<channel_count;++channel){
        auto slots=onset_values.subspan(channel*70,70);
        for(auto& value:slots)if(value.analysis_version==analysis_version)finish_lineage(value,receipt,preparation.policy.mapping);
    }
}
void TemporalState::finish_fusion(PreparedOnsetFusion& fusion,StageReceipt receipt) noexcept {
    for(auto& lineage:fusion.lineage_)if(lineage.analysis_version==analysis_version)
        finish_lineage(lineage,receipt,preparation.policy.mapping);
}
Lineage event_lineage(const Engine& engine,const Event& event) noexcept {
    if(!engine.temporal)return {};
    const auto index=&event-engine.out.events.data();
    return index>=0 && std::size_t(index)<engine.out.event_count?engine.temporal->events[std::size_t(index)]:Lineage{};
}
PersistentTemporalProof& group_temporal(Engine& engine,const Group& group) noexcept {
    return engine.temporal->proofs[std::size_t(&group-engine.groups.values.data())];
}
void remember_endpoint(Engine& engine,TemporalEndpoint endpoint,Lineage lineage,Primitive primitive) noexcept {
    if(engine.temporal)engine.temporal->endpoint(unsigned(endpoint))=engine.temporal->primitive(lineage,primitive);
}
namespace {
void finish_proof(PersistentTemporalProof& proof,TemporalState& state,StageReceipt receipt,Primitive kind) noexcept {
    if(proof.lineage.analysis_version!=state.analysis_version)return;
    const auto inherited=proof.expiry;
    finish_lineage(proof.lineage,receipt,state.preparation.policy.mapping);
    auto completed=primitive_proof(proof.lineage,state.preparation.policy.leases[unsigned(kind)]);
    const bool own=inherited.witness_id==proof.lineage.birth_ordinal && inherited.witness_version==proof.lineage.analysis_version;
    if(!own)completed.expiry=intersect_expiry(completed.expiry,inherited);
    else if(inherited.flags&2){completed.expiry.flags=(completed.expiry.flags&~1U)|2;completed.expiry.scope=valid_witness(completed.expiry)?ExpiryScope::KnownWitnessesOnly:ExpiryScope::Unknown;}
    proof=completed;
}
}
void finish_temporal_tracking(Engine& engine,StageReceipt receipt) noexcept {
    auto* value=engine.temporal;if(!value)return;
    for(unsigned i=0;i<value->group_count;++i)finish_proof(value->proofs[i],*value,receipt,Primitive::IOIGroup);
    constexpr std::array kinds{Primitive::IOIGroup,Primitive::ConfirmedChange,Primitive::AnchorSubdivision,
        Primitive::AnchorSubdivision,Primitive::PreviousSupportedTempo,Primitive::AnchorSubdivision,
        Primitive::AcousticChange,Primitive::AcousticChange};
    for(unsigned i=1;i<9;++i)if(i!=unsigned(TemporalEndpoint::PreviousSupportedTempo))
        finish_proof(value->endpoint(i),*value,receipt,kinds[i-1]);
    finish_proof(value->confirmed(),*value,receipt,Primitive::ConfirmedChange);
    finish_proof(value->acoustic(),*value,receipt,Primitive::AcousticChange);
}
void TemporalState::begin_decision() noexcept {decision=sealed()[1];}
void TemporalState::use_decision(const PersistentTemporalProof& value) noexcept {
    decision=join_proof(decision,value);
}
namespace {
PersistentTemporalProof completed_role(TemporalState& timing,PersistentTemporalProof value,StageReceipt receipt) noexcept {
    finish_lineage(value.lineage,receipt,timing.preparation.policy.mapping);
    value.lineage=timing.mint(value.lineage);value.flags|=std::uint32_t(ProofFlag::Sealed);
    return value;
}
Lineage observation_lineage(const Engine& engine,bool unbound_accents) noexcept {
    const auto& timing=*engine.temporal;
    auto lineage=unbound_accents?Lineage{}:timing.current;
    if(engine.out.event_count){
        lineage=timing.events[0];
        for(std::size_t i=1;i<engine.out.event_count;++i)lineage=join_lineage(lineage,timing.events[i]);
    }else if(engine.out.onset_channel_count){
        lineage=timing.onset_values[68];
        for(unsigned i=1;i<timing.channel_count;++i)lineage=join_lineage(lineage,timing.onset_values[i*70+68]);
    }
    return lineage;
}
PersistentTemporalProof observation_role(const Engine& engine,StageReceipt receipt,bool unbound_accents) noexcept {
    auto& timing=*engine.temporal;
    auto lineage=observation_lineage(engine,unbound_accents);
    if(!unbound_accents)finish_lineage(lineage,receipt,timing.preparation.policy.mapping);
    return timing.primitive(lineage,Primitive::OnsetFusion);
}
PersistentTemporalProof diagnostic_role(TemporalState& timing,StageReceipt receipt) noexcept {
    auto lineage=timing.current;finish_lineage(lineage,receipt,timing.preparation.policy.mapping);
    PersistentTemporalProof result;result.lineage=timing.mint(lineage);result.flags=std::uint32_t(ProofFlag::Sealed);
    result.expiry.scope=ExpiryScope::NoneRequired;return result;
}
void seal_energy_role(Engine& engine,PersistentTemporalProof& grid) noexcept {
    auto& tracker=engine.energy;
    if(tracker.reused){
        if(engine.out.rhythm_grid.reason==Reason::EnergyPhaseHeld){
            grid=tracker.held->proof;++tracker.statistics.holds;
        }else tracker.held.reset();
    }
    if(!tracker.pending)return;
    const auto ready=mapped_time(engine.temporal->preparation.policy.mapping,grid.lineage.result_ns);
    if(engine.out.rhythm_grid.reason==Reason::EnergyPhase && ready &&
        temporal_verdict(grid,ready->bounds).status==TemporalStatus::CertifiedFresh){
        tracker.pending->proof=grid;
        tracker.last_positive_raw_end=tracker.pending->positive_raw_end;
        tracker.held=tracker.pending;
    }else ++tracker.statistics.rejected;
    tracker.pending.reset();
}
void remember_previous_supported_tempo(TemporalState& timing,const PersistentTemporalProof& decision) noexcept {
    if(!timing.previous_supported_updated)return;
    timing.previous_creation()=decision;
    timing.endpoint(unsigned(TemporalEndpoint::PreviousSupportedTempo))=
        historical_proof(decision,timing.preparation.policy.leases[unsigned(Primitive::PreviousSupportedTempo)]);
}
void seal_grid_role(Engine& engine,StageReceipt receipt,std::span<PersistentTemporalProof> roles) noexcept {
    auto& timing=*engine.temporal;
    if(engine.out.rhythm_grid.reason==Reason::BTrackPhase){
        seal_energy_role(engine,roles[2]);
        roles[2]=completed_role(timing,roles[2],receipt);
        return;
    }
    roles[2]=roles[1];roles[2].lineage=timing.mint(roles[2].lineage);
    seal_energy_role(engine,roles[2]);
}
}
void seal_temporal_output(Engine& engine,StageReceipt receipt,bool unbound_accents,bool independent_accents) noexcept {
    auto& timing=*engine.temporal;auto roles=timing.sealed();
    roles[0]=independent_accents?completed_role(timing,roles[0],receipt):observation_role(engine,receipt,unbound_accents);
    roles[1]=completed_role(timing,timing.decision,receipt);
    seal_grid_role(engine,receipt,roles);
    roles[3]=diagnostic_role(timing,receipt);roles[4]=diagnostic_role(timing,receipt);
    roles[5]=timing.confirmed();roles[6]=timing.confirmed();roles[7]=timing.acoustic();
    if(timing.dynamics[3].rate)roles[8]=completed_role(timing,roles[8],receipt);else roles[8]={};
    remember_previous_supported_tempo(timing,roles[1]);
    timing.completion={};
}
}
