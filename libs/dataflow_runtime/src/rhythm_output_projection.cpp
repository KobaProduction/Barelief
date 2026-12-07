#include "rhythm_output_projection.h"
#include <domain/music/rhythm_projection.h>
#include <dsp_kernels/detail/float_publication.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace dataflow_runtime::detail {
namespace {
using namespace signal_contracts;
namespace r=dsp_kernels::rhythm;
namespace p=domain::rhythm_projection;
using Failure=RhythmProjectionFailure;
bool validation_step(bool accepted,RhythmProjectionValidation* trace,Failure failure,unsigned role=6) noexcept {
    if(!accepted && trace && trace->failure==Failure::None){trace->failure=failure;trace->role=role;}
    return accepted;
}

template<class E,std::size_t N> double category(E value,const std::array<std::pair<E,unsigned>,N>& entries) noexcept {
    for(const auto& [native,id]:entries)if(value==native)return id;
    return std::numeric_limits<double>::quiet_NaN();
}
double status(r::Status value) noexcept {
    return category(value,std::array{std::pair{r::Status::Unknown,0u},std::pair{r::Status::Ambiguous,1u},std::pair{r::Status::Determined,2u}});
}
double reason(r::Reason value) noexcept {
    return category(value,std::array{
        std::pair{r::Reason::None,0u},std::pair{r::Reason::NoEvents,1u},std::pair{r::Reason::InsufficientEvidence,2u},
        std::pair{r::Reason::Stale,3u},std::pair{r::Reason::Octave,4u},std::pair{r::Reason::Weak,5u},
        std::pair{r::Reason::PrimaryConflict,6u},std::pair{r::Reason::SubdivisionConflict,7u},std::pair{r::Reason::NoAnchor,8u},
        std::pair{r::Reason::NoIndependentAccents,9u},std::pair{r::Reason::NoComparableOctave,10u},std::pair{r::Reason::AccentContrast,11u},
        std::pair{r::Reason::UnrelatedOctave,12u},std::pair{r::Reason::TypedPhase,13u},std::pair{r::Reason::Relocked,14u},
        std::pair{r::Reason::TimingUncertified,15u},std::pair{r::Reason::TimingUnavailable,16u},std::pair{r::Reason::EnergyPhase,17u},
        std::pair{r::Reason::EnergyPhaseHeld,18u},std::pair{r::Reason::BTrackPhase,unsigned(domain::rhythm_projection::Reason::BTrackPhase)}});
}
double kind(r::Kind value) noexcept {
    return category(value,std::array{std::pair{r::Kind::Bass,0u},std::pair{r::Kind::Snare,1u},std::pair{r::Kind::Clap,2u},
        std::pair{r::Kind::Hat,3u},std::pair{r::Kind::Unknown,4u}});
}
double schedule(r::Schedule value) noexcept {
    return category(value,std::array{std::pair{r::Schedule::PreliminaryOnly,0u},std::pair{r::Schedule::RefineWhenReady,1u},std::pair{r::Schedule::RefineWhenNeeded,2u},
        std::pair{r::Schedule::History,3u},std::pair{r::Schedule::Gap,4u},std::pair{r::Schedule::Unambiguous,5u},std::pair{r::Schedule::Budget,6u}});
}
double reset(r::Reset value) noexcept {
    return category(value,std::array{std::pair{r::Reset::None,0u},std::pair{r::Reset::Epoch,1u},std::pair{r::Reset::Profile,2u},
        std::pair{r::Reset::Gap,3u},std::pair{r::Reset::Saturated,4u}});
}
template<class... T> unsigned mask(const std::optional<T>&... values) noexcept {
    unsigned result=0,bit=1;
    ((result|=values?bit:0,bit<<=1),...);return result;
}
auto estimate(const r::Estimate& e) noexcept {
    std::array<double,21> result{double(mask(e.score,e.t_obs,e.t_ready,e.age_s,e.t_pub)),status(e.status),reason(e.reason),
        e.score.value_or(0),e.t_obs.value_or(0),e.t_ready.value_or(0),e.age_s.value_or(0),e.t_pub.value_or(0)};
    result[19]=double(r::TemporalReason::DiagnosticProjection);return result;
}
auto alternative(const r::Candidate& c) noexcept {
    return std::array<double,9>{double(mask(c.t_obs)),c.bpm,c.period_s,c.score,c.ioi,c.acf,c.phase_support,c.phase_penalty,c.t_obs.value_or(0)};
}
auto event(const r::Event& e) noexcept {
    const auto a=e.effective_observation();
    return std::array<double,8>{a.t_obs,a.strength,kind(a.kind),double(a.provenance),
        double(a.group),double(e.evidence_omitted),e.t_ready.value_or(0),double(e.source_channels)};
}
auto state_values(const r::Output& o) noexcept {
    return std::array<double,26>{double(mask(o.bpm,o.period_s,o.grid_period_s,o.grid_phase_s,o.next_beat_s,o.bpm_per_s,o.raw_support,o.periodicity,o.last_acf_t_obs)),
        o.bpm.value_or(0),o.period_s.value_or(0),o.grid_period_s.value_or(0),o.grid_phase_s.value_or(0),o.next_beat_s.value_or(0),
        o.bpm_per_s.value_or(0),o.raw_support.value_or(0),o.periodicity.value_or(0),o.last_acf_t_obs.value_or(0),o.activity,o.onset_contrast};
}
auto change(const r::Change& c) noexcept {
    if(!c.present)return std::array<double,9>{};
    return std::array<double,9>{1,double(c.acoustic_only),c.from_bpm,c.to_bpm,c.point_s,c.confirm_s,c.spread,double(c.group),double(c.intervals)};
}
auto octave(const r::Octave& o) noexcept {
    return std::array<double,6>{double(mask(o.chosen_bpm,o.gap)),status(o.status),reason(o.reason),o.chosen_bpm.value_or(0),o.gap.value_or(0),double(o.groups)};
}
auto estimates(const r::Output& o) noexcept {
    return std::array{&o.accent_events,&o.tempo,&o.rhythm_grid,&o.tempo_dynamics,&o.evidence,&o.diagnostics};
}
template<class T,std::size_t N> bool finite(const std::array<T,N>& values) noexcept {
    return std::all_of(values.begin(),values.end(),[](auto value){return std::isfinite(value);});
}
template<class T,std::size_t N,class Projection> bool valid_rows(const std::array<T,N>& rows,std::size_t count,Projection project) noexcept {
    if(count>rows.size())return false;
    for(std::size_t i=0;i<count;++i)if(!finite(project(rows[i])))return false;
    return true;
}
bool valid_estimates(const r::Output& o) noexcept {
    const auto rows=estimates(o);
    return valid_rows(rows,rows.size(),[](const r::Estimate* e){return estimate(*e);});
}
bool valid_output(const r::Output& o) noexcept {
    if(o.onset_channel_count>o.onset_channels.size())return false;
    if(!std::isfinite(schedule(o.schedule)) || !std::isfinite(reset(o.reset)))return false;
    return valid_estimates(o) && valid_rows(o.candidates,o.candidate_count,alternative) && valid_rows(o.events,o.event_count,event)
        && finite(state_values(o)) && finite(change(o.change)) && finite(change(o.previous_episode)) && finite(octave(o.octave));
}
std::array<std::size_t,2> actual(const r::Output& o,std::size_t index) noexcept {
    const auto& layout=p::layouts[index];
    if(index==1)return {o.candidate_count,9};
    if(index==2)return {o.event_count,8};
    if(index==3)return {o.event_count,1};
    return {std::size_t(layout.maximum_rows),std::size_t(layout.columns)};
}
bool target_contract(const MutableNumericView& view,std::size_t index) noexcept {
    if(!view.contract || view.ring.capacity)return false;
    const auto& c=*view.contract;const auto& layout=p::layouts[index];
    if(c.dtype!=layout.dtype || c.shape.rank!=layout.rank || c.channel_order.size()!=1)return false;
    if(c.shape.extents[0]!=ExtentBounds{layout.minimum_rows,layout.maximum_rows})return false;
    if(layout.rank==Rank::Matrix && c.shape.extents[1]!=ExtentBounds{layout.columns,layout.columns})return false;
    return c.representation.encoding==StorageEncoding::Native && c.representation.normalization==Normalization::None && !c.representation.valid_bits;
}
Status targets_valid(std::span<MutableNumericView> targets) noexcept {
    if(targets.size()!=p::output_count)return Status::invalid_argument;
    const FrameLimits limits{1,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX};
    for(std::size_t i=0;i<targets.size();++i){
        if(!target_contract(targets[i],i))return Status::incompatible_contract;
        auto capacity=targets[i];const auto& layout=p::layouts[i];
        capacity.actual={std::size_t(layout.maximum_rows),std::size_t(layout.columns)};
        const auto result=validate_mutable(capacity,limits);if(result!=Status::ok)return result;
    }
    return Status::ok;
}
// Every address and dtype was checked at maximum capacity before the first write.
template<class T,std::size_t N> void write_row(MutableNumericView& target,std::size_t row,const std::array<T,N>& values) noexcept {
    const bool matrix=target.contract->shape.rank==Rank::Matrix;
    for(std::size_t column=0;column<N;++column){
        const auto offset=target.planes[0].offset+(matrix?row:row+column)*target.planes[0].stride_bytes[0]+(matrix?column:0)*target.planes[0].stride_bytes[1];
        std::memcpy(target.storage.data()+offset,&values[column],sizeof(T));
    }
}
auto diagnostics(const r::Output& o) noexcept {
    return std::array<std::uint64_t,95>{o.history_frames,o.positive_changes,o.cost_units,o.possible_cost_units,o.evidence_group_overflow,
        o.subdivision_recovery_count,std::uint64_t(o.heavy_executed),std::uint64_t(schedule(o.schedule)),std::uint64_t(reset(o.reset)),
        o.onset_channel_count,o.onset_fusion_dropped,o.candidate_count,o.event_count,std::uint64_t(p::TimingKind::SourceStampProjection),p::schema_version};
}
void write_events(const r::Output& o,std::span<MutableNumericView> targets) noexcept {
    for(std::size_t i=0;i<o.event_count;++i){
        write_row(targets[2],i,event(o.events[i]));
        write_row(targets[3],i,std::array{o.events[i].sequence});
    }
}
template<class T,std::size_t N> std::array<T,N> patch_row(const std::array<T,N>& base,const T* override) noexcept {
    if(!override)return base;
    std::array<T,N> result;std::copy_n(override,N,result.begin());return result;
}
void write_payloads(const r::Output& o,const r::PublicationPatch* patch,std::span<MutableNumericView> targets) noexcept {
    const auto rows=estimates(o);
    for(std::size_t i=0;i<rows.size();++i)write_row(targets[0],i,patch_row(estimate(*rows[i]),patch?patch->estimates.data()+i*21:nullptr));
    for(std::size_t i=0;i<o.candidate_count;++i)write_row(targets[1],i,alternative(o.candidates[i]));
    write_events(o,targets);
    write_row(targets[4],0,patch?patch->state:state_values(o));
    write_row(targets[5],0,patch_row(change(o.change),patch?patch->changes.data():nullptr));
    write_row(targets[5],1,patch_row(change(o.previous_episode),patch?patch->changes.data()+9:nullptr));
    write_row(targets[6],0,patch?patch->diagnostics:diagnostics(o));write_row(targets[7],0,patch?patch->octave:octave(o.octave));
}
bool exact_category(double value,unsigned maximum) noexcept {
    return std::isfinite(value) && value>=0 && value<=maximum && std::floor(value)==value;
}
bool paired(std::uint32_t mask,unsigned bit) noexcept {return ((mask>>bit)&3)==0 || ((mask>>bit)&3)==3;}
bool interval(std::span<const double> row,unsigned column,std::uint32_t mask,unsigned bit) noexcept {
    return paired(mask,bit) && (!(mask&(1U<<bit)) || row[column]<=row[column+1]);
}
bool estimate_mask(std::span<const double> row,unsigned role) noexcept {
    const unsigned maximum_reason=role==2?19:18;
    if(!exact_category(row[0],32767) || !exact_category(row[1],2) || !exact_category(row[2],maximum_reason))return false;
    const auto flags=std::uint32_t(row[0]);
    constexpr std::array<unsigned,15> columns{3,4,5,6,7,8,9,10,11,12,13,14,15,16,17};
    for(unsigned bit=0;bit<columns.size();++bit)if(!(flags&(1U<<bit)) && row[columns[bit]]!=0)return false;
    return interval(row,8,flags,5) && interval(row,12,flags,9) && interval(row,14,flags,11);
}
bool nominal_bounds(std::span<const double> row,unsigned nominal,unsigned bit,unsigned lower,unsigned bounds_bit) noexcept {
    const auto flags=std::uint32_t(row[0]);
    return !(flags&(1U<<bit)) || !(flags&(1U<<bounds_bit)) || (row[lower]<=row[nominal] && row[nominal]<=row[lower+1]);
}
bool estimate_categories(std::span<const double> row) noexcept {
    if(!exact_category(row[18],4) || !exact_category(row[19],13) || !exact_category(row[20],3))return false;
    return nominal_bounds(row,4,1,8,5) && nominal_bounds(row,5,2,12,9) && nominal_bounds(row,6,3,14,11);
}
bool receipt_pairs(std::span<const std::uint64_t> row,std::uint64_t flags) noexcept {
    const auto counters=(flags>>1)&7U;
    const auto mappings=(flags>>4)&7U;
    if(counters!=mappings)return false;
    for(unsigned i=0;i<3;++i){
        const bool present=(counters&(1ULL<<i))!=0;
        if(!present && (row[i+1] || row[i+4]))return false;
    }
    return true;
}
bool receipt_presence(std::span<const std::uint64_t> row) noexcept {
    const auto flags=row[7];if(flags&~16383ULL)return false;
    if((flags&0x1ffe) && !(flags&1))return false;
    if(!(flags&1) && row[0])return false;
    if(!receipt_pairs(row,flags))return false;
    if(!(flags&128) && (row[8] || row[9]))return false;
    return (!(flags&(1ULL<<10)) || (flags&2)) && (!(flags&(1ULL<<11)) || (flags&4)) && (!(flags&(1ULL<<12)) || (flags&8));
}
bool expiry_presence(std::span<const double> row,std::uint64_t flags,unsigned role) noexcept {
    const auto mask=std::uint32_t(row[0]);const auto scope=unsigned(row[20]);
    const bool lower=(mask&(1U<<13))!=0,upper=(mask&(1U<<14))!=0,witness=(flags&128)!=0;
    if(scope==0)return !lower && !upper && !witness && !(flags&((1U<<8)|(1U<<13)));
    if(scope==1)return lower && upper && witness && (flags&256) && !(flags&(1U<<13)) && row[16]<=row[17];
    if(scope==2)return !lower && upper && witness && !(flags&((1U<<8)|(1U<<13)));
    return role>=4 && !lower && !upper && !witness && !(flags&256) && (flags&(1U<<13));
}
bool certified_temporal_combination(std::span<const double> row,std::uint64_t flags,unsigned role) noexcept {
    const auto timing=unsigned(row[18]);const auto mask=std::uint32_t(row[0]);
    if(timing==1)return row[20]==1 && (flags&8191)==8191 && (mask&32766)==32766;
    if(timing==2)return (row[20]==1 || row[20]==2) && (flags&128) && (mask&16) && row[19]==9;
    if(timing==4)return role>=4 && row[20]==3 && (flags&0x1e7f)==0x1e7f;
    return true;
}
bool temporal_combination(std::span<const double> row,std::uint64_t flags,unsigned role) noexcept {
    const auto timing=unsigned(row[18]);const auto mask=std::uint32_t(row[0]);
    if((flags&(1U<<9)) && (mask&96)!=96)return false;
    if(row[1]!=0 && timing!=1 && !(timing==4 && role>=4))return false;
    if(row[2]==3 && timing!=2)return false;
    return certified_temporal_combination(row,flags,role);
}
bool role_clock_links(std::span<const double> row,std::uint64_t flags) noexcept {
    const auto mask=std::uint32_t(row[0]);
    if((mask&(1U<<7)) && (flags&18)!=18)return false;
    if((mask&(1U<<8)) && (flags&36)!=36)return false;
    if((mask&((1U<<2)|(1U<<9)|(1U<<10))) && (flags&72)!=72)return false;
    return true;
}
bool valid_role(const r::PublicationPatch& patch,unsigned role,RhythmProjectionValidation* trace) noexcept {
    const auto row=std::span(patch.estimates).subspan(role*21,21);
    const auto receipt=std::span(patch.diagnostics).subspan(35+role*10,10);
    return validation_step(estimate_mask(row,role),trace,Failure::EstimateMask,role) &&
        validation_step(estimate_categories(row),trace,Failure::EstimateCategories,role) &&
        validation_step(receipt_presence(receipt),trace,Failure::ReceiptPresence,role) &&
        validation_step(expiry_presence(row,receipt[7],role),trace,Failure::ExpiryPresence,role) &&
        validation_step(temporal_combination(row,receipt[7],role),trace,Failure::TemporalCombination,role) &&
        validation_step(role_clock_links(row,receipt[7]),trace,Failure::RoleClockLinks,role);
}
bool global_presence(const r::PublicationPatch& patch) noexcept {
    const auto& d=patch.diagnostics;const auto mask=d[19];
    if(d[13]!=2 || d[14]!=2 || (mask&15)!=15 || (mask&~1023ULL))return false;
    constexpr std::array<unsigned,10> columns{15,16,17,18,20,21,22,23,24,25};
    for(unsigned bit=0;bit<columns.size();++bit)if(!(mask&(1U<<bit)) && d[columns[bit]])return false;
    if((mask&256) && (mask&48)!=48)return false;
    if((mask&512) && (mask&496)!=496)return false;
    return d[26]>=1 && d[26]<=3 && d[27]<=3 && d[28]<=2 && d[29]<=1 && d[30]<=1 &&
        d[31]<=3 && d[32]<=14 && d[33]<=1 && d[34]<=2;
}
bool state_presence(const r::PublicationPatch& patch) noexcept {
    const auto& row=patch.state;if(!exact_category(row[0],8388607))return false;
    const auto mask=std::uint32_t(row[0]);
    constexpr std::array<unsigned,23> columns{1,2,3,4,5,6,7,8,9,12,13,14,15,16,17,18,19,20,21,22,23,24,25};
    for(unsigned bit=0;bit<columns.size();++bit)if(!(mask&(1U<<bit)) && row[columns[bit]]!=0)return false;
    for(const auto& [column,bit]:std::array<std::pair<unsigned,unsigned>,3>{{{20,17},{24,21},{25,22}}})
        if((mask&(1U<<bit)) && row[column]<0)return false;
    return interval(row,14,mask,11) && interval(row,16,mask,13) && interval(row,18,mask,15) && interval(row,21,mask,18) &&
        nominal_bounds(row,12,9,16,13) && nominal_bounds(row,13,10,18,15) && nominal_bounds(row,23,20,21,18);
}
bool common_publication(const r::PublicationPatch& patch) noexcept {
    std::optional<double> common;
    for(unsigned role=0;role<6;++role){
        const auto row=std::span(patch.estimates).subspan(role*21,21);
        if(!(std::uint32_t(row[0])&16))continue;
        if(!(patch.diagnostics[19]&512) || (common && *common!=row[7]))return false;
        common=row[7];
    }
    const auto flags=std::uint32_t(patch.state[0]);
    return !common || !(flags&(1U<<11)) || (patch.state[14]<=*common && *common<=patch.state[15]);
}
bool alternate_grid(const r::PublicationPatch& patch) noexcept {
    return patch.estimates[44]==double(r::Reason::BTrackPhase);
}
bool timely_prerequisites(const r::PublicationPatch& patch) noexcept {
    if(patch.diagnostics[31]!=1)return true;
    constexpr auto required=((1U<<23)-(1U<<9))|28U;
    const auto mask=std::uint32_t(patch.state[0]);
    const bool streaming_tempo=patch.estimates[22]==2 && patch.estimates[39]==1;
    return (mask&required)==required && patch.diagnostics[19]==1023 && patch.diagnostics[27]!=0 &&
        (streaming_tempo || alternate_grid(patch)) && patch.estimates[43]==2 && patch.estimates[60]==1;
}
bool state_gating(const r::PublicationPatch& patch) noexcept {
    const auto mask=std::uint32_t(patch.state[0]);const bool tempo=patch.estimates[22]==2,grid=patch.estimates[43]==2;
    if((mask&3) && !tempo)return false;
    if((mask&12) && !grid)return false;
    if(grid && !tempo && !alternate_grid(patch))return false;
    if((mask&32) && (patch.estimates[64]==0 || patch.estimates[81]!=1))return false;
    if(mask&16)return grid && (mask&512) && patch.state[5]==patch.state[12] &&
        patch.diagnostics[31]==1 && patch.diagnostics[32]==0 && patch.diagnostics[33]==1 && patch.diagnostics[34]==1;
    return patch.diagnostics[31]!=1;
}
bool direct_legacy_value(const r::PublicationPatch& patch,unsigned port,unsigned column) noexcept {
    if(!(patch.legacy_present&(1U<<port)))return true;
    return dsp_kernels::detail::finite_float_range(patch.state[column]) && patch.legacy[port]==float(patch.state[column]);
}
bool legacy_presence_fields(const r::PublicationPatch& patch,std::uint32_t state) noexcept {
    constexpr std::array<std::pair<unsigned,unsigned>,4> fields{{{1,0},{5,4},{6,5},{4,3}}};
    for(const auto& [port,bit]:fields)if((patch.legacy_present&(1U<<port)) && !(state&(1U<<bit)))return false;
    return true;
}
bool legacy_state_fields(const r::PublicationPatch& patch) noexcept {
    const auto state=std::uint32_t(patch.state[0]);
    if(!legacy_presence_fields(patch,state))return false;
    constexpr std::array<std::pair<unsigned,unsigned>,3> direct{{{1,1},{5,5},{6,6}}};
    for(const auto& [port,column]:direct)if(!direct_legacy_value(patch,port,column))return false;
    if((patch.legacy_present&(1U<<4)) && (state&12)!=12)return false;
    if((patch.legacy_present&(1U<<4)) && !(std::uint32_t(patch.estimates[42])&16))return false;
    return true;
}
bool legacy_gating(const r::PublicationPatch& patch) noexcept {
    if(patch.legacy_present&~4095U)return false;
    if((patch.legacy_present&((1U<<3)|(1U<<11)))!=((1U<<3)|(1U<<11)))return false;
    if(patch.legacy[3]!=patch.estimates[22] || patch.legacy[11]!=patch.estimates[43])return false;
    return legacy_state_fields(patch);
}
bool raw_patch_coherence(const r::Output& output,const r::PublicationPatch& patch) noexcept {
    const auto expected=diagnostics(output);
    for(unsigned i=0;i<13;++i)if(patch.diagnostics[i]!=expected[i])return false;
    return true;
}
bool changes_valid(const r::PublicationPatch& patch) noexcept {
    for(unsigned index=0;index<2;++index){
        const auto row=std::span(patch.changes).subspan(index*9,9);
        if(!exact_category(row[0],1) || !exact_category(row[1],1) || !exact_category(row[7],UINT32_MAX) || !exact_category(row[8],UINT32_MAX))return false;
        if(!row[0] && std::any_of(row.begin()+1,row.end(),[](double value){return value!=0;}))return false;
    }
    return true;
}
bool octave_valid(const r::PublicationPatch& patch) noexcept {
    const auto& row=patch.octave;
    if(!exact_category(row[0],3) || !exact_category(row[1],2) || !exact_category(row[2],16) || !exact_category(row[5],255))return false;
    const auto mask=std::uint32_t(row[0]);
    return ((mask&1) || row[3]==0) && ((mask&2) || row[4]==0);
}
bool valid_patch(const r::Output& output,const r::PublicationPatch& patch,RhythmProjectionValidation* trace) noexcept {
    if(!validation_step(finite(patch.estimates) && finite(patch.state) && finite(patch.changes) && finite(patch.octave) && finite(patch.legacy),
        trace,Failure::PatchFinite))return false;
    for(unsigned role=0;role<6;++role)if(!valid_role(patch,role,trace))return false;
    return validation_step(global_presence(patch),trace,Failure::GlobalPresence) &&
        validation_step(state_presence(patch),trace,Failure::StatePresence) &&
        validation_step(state_gating(patch),trace,Failure::StateGating) &&
        validation_step(legacy_gating(patch),trace,Failure::LegacyGating) &&
        validation_step(changes_valid(patch),trace,Failure::Changes) &&
        validation_step(octave_valid(patch),trace,Failure::Octave) &&
        validation_step(common_publication(patch),trace,Failure::CommonPublication) &&
        validation_step(timely_prerequisites(patch),trace,Failure::TimelyPrerequisites) &&
        validation_step(raw_patch_coherence(output,patch),trace,Failure::RawPatchCoherence);
}
}
signal_contracts::Status validate_rhythm_projection(const r::Output& output,const r::PublicationPatch* patch) noexcept {
    return validate_rhythm_projection(output,patch,nullptr);
}
signal_contracts::Status validate_rhythm_projection(const r::Output& output,const r::PublicationPatch* patch,
    RhythmProjectionValidation* trace) noexcept {
    if(trace)*trace={};
    if(patch && !validation_step(patch->available,trace,Failure::PatchUnavailable))return Status::unavailable;
    if(!validation_step(valid_output(output),trace,Failure::RawOutput) || (patch && !valid_patch(output,*patch,trace)))return Status::invalid_argument;
    for(std::size_t i=0;i<output.event_count;++i)
        if(!validation_step(output.events[i].t_ready.has_value(),trace,Failure::EventReadiness))return Status::unavailable;
    return Status::ok;
}
signal_contracts::Status preflight_rhythm_projection(std::span<MutableNumericView> targets) noexcept {return targets_valid(targets);}
void apply_rhythm_projection(const r::Output& output,const r::PublicationPatch* patch,std::span<MutableNumericView> targets) noexcept {
    write_payloads(output,patch,targets);
    for(std::size_t i=0;i<targets.size();++i)targets[i].actual=actual(output,i);
}
signal_contracts::Status project_rhythm_output(const r::Output& output,std::span<MutableNumericView> targets,const r::PublicationPatch* patch) noexcept {
    return project_rhythm_output(output,targets,patch,nullptr);
}
signal_contracts::Status project_rhythm_output(const r::Output& output,std::span<MutableNumericView> targets,
    const r::PublicationPatch* patch,RhythmProjectionValidation* trace) noexcept {
    const auto output_valid=validate_rhythm_projection(output,patch,trace);if(output_valid!=Status::ok)return output_valid;
    const auto valid=preflight_rhythm_projection(targets);
    if(!validation_step(valid==Status::ok,trace,Failure::Targets))return valid;
    apply_rhythm_projection(output,patch,targets);
    return Status::ok;
}
std::array<std::optional<double>,12> rhythm_scalar_values(const r::Output& output,const r::PublicationPatch* patch) noexcept {
    if(patch){
        std::array<std::optional<double>,12> result;
        for(unsigned i=0;i<result.size();++i)if(patch->legacy_present&(1U<<i))result[i]=patch->legacy[i];
        return result;
    }
    const auto candidate=output.candidate_count?std::optional{output.candidates[0].bpm}:std::nullopt;
    const auto cursor=output.sample_grid_frontier_s?output.sample_grid_frontier_s:output.rhythm_grid.t_pub;
    const auto phase=output.grid_phase_s && output.grid_period_s && cursor?
        r::normalized_grid_phase(*cursor,*output.grid_phase_s,*output.grid_period_s):std::nullopt;
    auto next_beat=output.next_beat_s;
    if(next_beat && output.sample_grid_frontier_s && double(float(*next_beat))<=*output.sample_grid_frontier_s)next_beat.reset();
    return {candidate,output.bpm,output.tempo.score,double(output.tempo.status),phase,next_beat,
        output.bpm_per_s,output.activity,output.periodicity,double(output.cost_units),output.accent_events.score,double(output.rhythm_grid.status)};
}
}
