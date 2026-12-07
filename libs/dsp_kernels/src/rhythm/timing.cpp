#include <dsp_kernels/rhythm_timing.h>
#include <algorithm>
#include <bit>
#include <cmath>

namespace dsp_kernels::rhythm::detail {
namespace {
constexpr std::uint16_t bit(LineageFlag flag) noexcept {return std::uint16_t(flag);}
bool has(const Lineage& value,LineageFlag flag) noexcept {return (value.flags&bit(flag))!=0;}
constexpr std::uint16_t complete_flags=bit(LineageFlag::CompleteSupport)|bit(LineageFlag::CompleteSource)|
    bit(LineageFlag::CompleteInput)|bit(LineageFlag::CompletionChecked);
constexpr std::uint16_t mapping_flags=bit(LineageFlag::ContentBoundsValid)|bit(LineageFlag::SourceMappingValid)|
    bit(LineageFlag::InputMappingValid)|bit(LineageFlag::ResultMappingValid);
void join_counter(Lineage& result,const Lineage& a,const Lineage& b,LineageFlag flag,std::uint64_t Lineage::*field) noexcept {
    if(!has(a,flag) && !has(b,flag))return;
    result.*field=has(a,flag)?a.*field:b.*field;
    if(has(b,flag))result.*field=std::max(result.*field,b.*field);
    result.flags|=bit(flag);
}
void join_support(Lineage& result,const Lineage& a,const Lineage& b) noexcept {
    if(has(a,LineageFlag::SupportNominal) || has(b,LineageFlag::SupportNominal)){
        result.support_nominal=has(a,LineageFlag::SupportNominal)?a.support_nominal:b.support_nominal;
        if(has(b,LineageFlag::SupportNominal))result.support_nominal=std::max(result.support_nominal,b.support_nominal);
        result.flags|=bit(LineageFlag::SupportNominal);
    }
    if(!has(a,LineageFlag::SupportBounds) || !has(b,LineageFlag::SupportBounds))return;
    result.support_lower=std::max(a.support_lower,b.support_lower);
    result.support_upper=std::max(a.support_upper,b.support_upper);result.flags|=bit(LineageFlag::SupportBounds);
}
}
Lineage LineageContext::mint(Lineage value) noexcept {
    if(birth_ordinal==UINT32_MAX){failure=StreamingReason::IdentityOverflow;value.flags&=~bit(LineageFlag::Identity);return value;}
    value.analysis_version=analysis_version;value.birth_ordinal=++birth_ordinal;value.flags|=bit(LineageFlag::Identity);return value;
}
Lineage join_lineage(const Lineage& a,const Lineage& b) noexcept {
    Lineage result;result.flags=(a.flags&b.flags)&(complete_flags|mapping_flags);
    join_support(result,a,b);
    join_counter(result,a,b,LineageFlag::SourceData,&Lineage::source_data_ns);
    join_counter(result,a,b,LineageFlag::Input,&Lineage::input_ns);
    join_counter(result,a,b,LineageFlag::Result,&Lineage::result_ns);
    result.reason=a.reason?a.reason:b.reason;return result;
}
}

namespace dsp_kernels::rhythm {
namespace {
using signal_contracts::TimeBounds;
bool finite(double value) noexcept {return signal_contracts::point_time_bounds(value).has_value();}
bool nonnegative(double value) noexcept {return finite(value) && value>=0;}
bool optional_nonnegative(const std::optional<double>& value) noexcept {return !value || nonnegative(*value);}
bool same_double(double a,double b) noexcept {return std::bit_cast<std::uint64_t>(a)==std::bit_cast<std::uint64_t>(b);}
bool same_optional(const std::optional<double>& a,const std::optional<double>& b) noexcept {
    return a.has_value()==b.has_value() && (!a || same_double(*a,*b));
}
bool present(const ClockMappingRecord& record,MappingFlag flag) noexcept {
    return (record.flags&std::uint32_t(flag))!=0;
}
bool valid_mapping_values(const ClockMappingRecord& record) noexcept {
    if(record.flags&~complete_mapping_flags)return false;
    if(present(record,MappingFlag::SourceOrigin) && !finite(record.source_origin_s))return false;
    if(present(record,MappingFlag::AffineRate) && (!finite(record.affine_rate) || record.affine_rate<=0))return false;
    if(present(record,MappingFlag::OffsetError) && !nonnegative(record.offset_error_s))return false;
    if(present(record,MappingFlag::DriftError) && !nonnegative(record.drift_error))return false;
    if(present(record,MappingFlag::CoordinateError) && !nonnegative(record.coordinate_error_s))return false;
    return !present(record,MappingFlag::Validity) || record.valid_ns_begin<=record.valid_ns_end;
}
bool same_mapping_ids(const ClockMappingRecord& a,const ClockMappingRecord& b) noexcept {
    return a.provider_id==b.provider_id && a.provider_epoch==b.provider_epoch && a.source_domain_id==b.source_domain_id &&
        a.source_epoch==b.source_epoch && a.mapping_ref==b.mapping_ref && a.monotonic_origin_ns==b.monotonic_origin_ns &&
        a.source_origin_sample==b.source_origin_sample && a.valid_ns_begin==b.valid_ns_begin &&
        a.valid_ns_end==b.valid_ns_end && a.flags==b.flags;
}
bool same_mapping_values(const ClockMappingRecord& a,const ClockMappingRecord& b) noexcept {
    return same_double(a.source_origin_s,b.source_origin_s) && same_double(a.affine_rate,b.affine_rate) &&
        same_double(a.offset_error_s,b.offset_error_s) && same_double(a.drift_error,b.drift_error) &&
        same_double(a.coordinate_error_s,b.coordinate_error_s);
}
std::optional<TimeBounds> rate_bounds(const ClockMappingRecord& record) noexcept {
    const auto rate=signal_contracts::point_time_bounds(record.affine_rate);
    if(!rate)return {};
    const auto result=signal_contracts::widen_time_bounds(*rate,record.drift_error);
    return result && result->lower>0?result:std::nullopt;
}
std::optional<TimeBounds> anchor_bounds(const ClockMappingRecord& record) noexcept {
    const auto anchor=signal_contracts::point_time_bounds(record.source_origin_s);
    if(!anchor)return {};
    const auto offset=signal_contracts::widen_time_bounds(*anchor,record.offset_error_s);
    return offset?signal_contracts::widen_time_bounds(*offset,record.coordinate_error_s):std::nullopt;
}
}
bool valid_timing_policy(const TimingPolicy& policy) noexcept {
    if(!valid_mapping_values(policy.mapping))return false;
    if(!std::all_of(policy.leases.begin(),policy.leases.end(),optional_nonnegative))return false;
    if(!optional_nonnegative(policy.required_lead_s) || !optional_nonnegative(policy.visibility_lag_bound_s))return false;
    if(unsigned(policy.visibility_boundary)>3 || unsigned(policy.source_boundary)>2)return false;
    return unsigned(policy.window.center)<=1 && unsigned(policy.window.end)<=1;
}
bool same_timing_policy(const TimingPolicy& a,const TimingPolicy& b) noexcept {
    if(!same_mapping_ids(a.mapping,b.mapping) || !same_mapping_values(a.mapping,b.mapping))return false;
    for(std::size_t i=0;i<a.leases.size();++i)if(!same_optional(a.leases[i],b.leases[i]))return false;
    return same_optional(a.required_lead_s,b.required_lead_s) && same_optional(a.visibility_lag_bound_s,b.visibility_lag_bound_s) &&
        a.window==b.window && a.visibility_boundary==b.visibility_boundary && a.source_boundary==b.source_boundary;
}
TemporalReason mapping_reason(const ClockMappingRecord& record,std::uint64_t ns) noexcept {
    constexpr auto required=complete_mapping_flags&~std::uint32_t(MappingFlag::SampleOrigin);
    if(!valid_mapping_values(record) || (record.flags&required)!=required)return TemporalReason::MappingInvalid;
    if(ns<record.valid_ns_begin || ns>record.valid_ns_end)return TemporalReason::MappingExpired;
    if(!rate_bounds(record) || !anchor_bounds(record))return TemporalReason::InvalidBounds;
    return TemporalReason::None;
}
std::optional<signal_contracts::BoundedSeconds> mapped_time(const ClockMappingRecord& record,std::uint64_t ns) noexcept {
    if(mapping_reason(record,ns)!=TemporalReason::None)return {};
    const auto delta=signal_contracts::nanoseconds_from_origin(ns,record.monotonic_origin_ns);
    const auto rate=rate_bounds(record),anchor=anchor_bounds(record);
    if(!delta || !rate || !anchor)return {};
    const auto shifted=signal_contracts::multiply_time_bounds(delta->bounds,*rate);
    if(!shifted)return {};
    const auto bounds=signal_contracts::add_time_bounds(*anchor,*shifted);
    const double value=record.source_origin_s+delta->value*record.affine_rate;
    if(!bounds || !finite(value) || value<bounds->lower || value>bounds->upper)return {};
    return signal_contracts::BoundedSeconds{value,*bounds};
}
}
