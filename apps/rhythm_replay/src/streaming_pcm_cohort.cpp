#include "streaming_frame_identity.h"
#include "streaming_pcm_cohort.h"
#include <domain/music/rhythm_projection.h>
#include <dsp_kernels/detail/float_publication.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <tuple>

namespace rhythm_replay::detail {
namespace {
using namespace signal_contracts;
namespace projection=domain::rhythm_projection;
using frame_identity::own_text;
using frame_identity::same_lineage;
using frame_identity::same_time;
using frame_identity::valid_outcome;
bool same_receipt(const StreamingPublicationReceipt& a,const StreamingPublicationReceipt& b) noexcept {
    return a.prepared_context_generation==b.prepared_context_generation &&
           a.ingress_ticket==b.ingress_ticket && a.producer_invocation==b.producer_invocation && a.outcome==b.outcome;
}
bool bind_outcome(StreamingPcmCohort& cohort,const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& source) noexcept {
    cohort.timing.control=event.streaming_control;
    if(!source.outcome)return true;
    if(!valid_outcome(*source.outcome,event) || source.outcome->header.prepared_context_generation!=source.prepared_context_generation ||
        !source.producer_invocation || source.outcome->header.producer_invocation!=*source.producer_invocation)return false;
    cohort.timing.outcome=*source.outcome;cohort.record.flags|=HasOutcome;cohort.record.timing_kind=2;return true;
}
bool shape_matches(std::size_t index,const NumericView& view) noexcept {
    const auto& layout=projection::layouts[index];
    return view.contract && view.contract->dtype==layout.dtype && view.contract->shape.rank==layout.rank &&
        view.actual[0]>=layout.minimum_rows && view.actual[0]<=layout.maximum_rows &&
        (layout.rank!=Rank::Matrix || view.actual[1]==layout.columns);
}
bool copy_element(StreamingPcmCohort& cohort,std::size_t index,const NumericView& view,
                  std::size_t row,std::size_t column) noexcept {
    const auto& layout=projection::layouts[index];
    std::uint64_t bits=0;
    if(load_bits(view,{0,row,column},layout.dtype,bits)!=Status::ok)return false;
    if(layout.dtype==DType::Float64 && !std::isfinite(std::bit_cast<double>(bits)))return false;
    cohort.payload[StreamingPcmCohort::offsets[index]+row*layout.columns+column]=bits;
    return true;
}
bool copy_payload(StreamingPcmCohort& cohort,std::size_t index,const NumericView& view) noexcept {
    constexpr FrameLimits limits{1,8192,65536,65536,1024,65536};
    if(validate_view({{},view},limits)!=Status::ok)return false;
    for(std::size_t row=0;row<view.actual[0];++row)for(std::size_t column=0;column<projection::layouts[index].columns;++column)
        if(!copy_element(cohort,index,view,row,column))return false;
    return true;
}
void hash_integer(QCryptographicHash& hash,std::uint64_t value,std::size_t bytes) noexcept {
    std::array<char,8> encoded{};
    for(std::size_t index=0;index<bytes;++index)encoded[index]=char((value>>(index*8))&255);
    hash.addData(QByteArrayView(encoded.data(),qsizetype(bytes)));
}
void hash_header(StreamingPcmCohort& cohort,std::size_t index) noexcept {
    const auto& layout=projection::layouts[index];
    const auto status=cohort.record.status[index];
    hash_integer(cohort.hash,index+12,2);
    hash_integer(cohort.hash,layout.dtype==DType::Float64?1:2,1);
    hash_integer(cohort.hash,layout.rank==Rank::Matrix?2:1,1);
    hash_integer(cohort.hash,status==0?0:status==std::uint32_t(Status::unavailable)?1:2,1);
    hash_integer(cohort.hash,(cohort.record.available_mask>>index)&1,1);
    hash_integer(cohort.hash,cohort.record.shapes[index][0],4);
    hash_integer(cohort.hash,cohort.record.shapes[index][1],4);
    hash_integer(cohort.hash,status,4);
}
void hash_projection(StreamingPcmCohort& cohort,std::size_t index,bool musical) noexcept {
    hash_header(cohort,index);
    if(cohort.record.status[index]!=0 || !(cohort.record.available_mask&(1u<<index)))return;
    const auto columns=projection::layouts[index].columns;
    for(std::size_t row=0;row<cohort.record.shapes[index][0];++row)for(std::size_t col=0;col<columns;++col)
        if(!musical || index!=2 || col!=6)hash_integer(cohort.hash,cohort.payload[StreamingPcmCohort::offsets[index]+row*columns+col],8);
}
double value(const StreamingPcmCohort& cohort,std::size_t port,std::size_t at) noexcept {
    return std::bit_cast<double>(cohort.payload[StreamingPcmCohort::offsets[port]+at]);
}
bool available(const StreamingPcmCohort& cohort,std::size_t port) noexcept {
    return cohort.record.status[port]==0 && (cohort.record.available_mask&(1u<<port));
}
bool integer_value(double value,double maximum) noexcept {
    return value>=0 && value<=maximum && std::floor(value)==value;
}
bool event_categories_valid(const StreamingPcmCohort& cohort) noexcept {
    return integer_value(value(cohort,2,2),4) && integer_value(value(cohort,2,3),UINT32_MAX) &&
        integer_value(value(cohort,2,4),UINT32_MAX) && integer_value(value(cohort,2,5),1) &&
        integer_value(value(cohort,2,7),UINT16_MAX);
}
void extract_top1(StreamingPcmCohort& cohort) noexcept {
    if(!available(cohort,1) || !cohort.record.shapes[1][0])return;
    cohort.record.flags|=HasTop1;
    cohort.record.top1={value(cohort,1,1),value(cohort,1,3),value(cohort,1,4),value(cohort,1,5)};
}
void retain_event(StreamingPcmCohort& cohort) noexcept {
    cohort.record.flags|=HasEvent;
    cohort.record.event_sequence=cohort.payload[StreamingPcmCohort::offsets[3]];
    cohort.record.event={value(cohort,2,0),value(cohort,2,6),value(cohort,2,1)};
    cohort.record.event_categories={std::uint32_t(value(cohort,2,2)),std::uint32_t(value(cohort,2,3)),std::uint32_t(value(cohort,2,4))};
    cohort.record.event_channels=std::uint16_t(value(cohort,2,7));
    cohort.record.event_omitted=value(cohort,2,5)!=0;
}
bool event_table_coherent(const StreamingPcmCohort& cohort) noexcept {
    const auto& record=cohort.record;
    return record.status[2]==record.status[3] && record.shapes[2][0]==record.shapes[3][0] &&
        bool(record.available_mask&4)==bool(record.available_mask&8);
}
bool direct_legacy_coherent(const StreamingPcmCohort& cohort,unsigned port,unsigned column,unsigned bit) noexcept {
    const auto mask=std::uint32_t(value(cohort,4,0));const auto number=value(cohort,4,column);
    const bool expected=(mask&(1U<<bit)) && dsp_kernels::detail::finite_float_range(number);
    const bool present=cohort.timing.legacy_available_mask&(1U<<port);
    return present==expected && (!present || cohort.timing.legacy[port]==float(number));
}
bool issued_cohort_coherent(const StreamingPcmCohort& cohort) noexcept {
    using D=dataflow_runtime::StreamingOutcomeDisposition;const auto& record=cohort.record;
    const auto& timing=cohort.timing;
    if(timing.legacy_complete_mask!=4095)return false;
    if(timing.outcome.header.disposition==D::IssuedUnavailable)
        return !record.available_mask && !timing.legacy_available_mask &&
            std::ranges::all_of(record.status,[](auto status){return status==std::uint32_t(Status::unavailable);}) &&
            std::ranges::all_of(timing.legacy_status,[](auto status){return status==std::uint32_t(Status::unavailable);});
    if(record.available_mask!=255 || !std::ranges::all_of(record.status,[](auto status){return status==0;}))return false;
    if(!(timing.legacy_available_mask&(1U<<3)) || !(timing.legacy_available_mask&(1U<<11)))return false;
    return timing.legacy[3]==value(cohort,0,22) && timing.legacy[11]==value(cohort,0,43) &&
        direct_legacy_coherent(cohort,1,1,0) && direct_legacy_coherent(cohort,5,5,4) && direct_legacy_coherent(cohort,6,6,5);
}
void extract_event(StreamingPcmCohort& cohort,std::uint32_t& errors) noexcept {
    if(!event_table_coherent(cohort)){errors|=InvalidPayload;return;}
    if(!available(cohort,2) || !available(cohort,3))return;
    const auto count=cohort.record.shapes[2][0];
    if(count>1){errors|=MultipleEvents;return;}
    if(!count)return;
    if(!event_categories_valid(cohort)){errors|=InvalidPayload;return;}
    retain_event(cohort);
}
void retain_window(StreamingFrameRecord& record,const FrameStamp& stamp,const ClockContract& clock) noexcept {
    record.sample_begin=stamp.sample_begin;record.sample_count=stamp.sample_count;record.stamp_ticks=stamp.timestamp_ticks;
    record.tick_numerator=clock.tick_seconds.numerator;record.tick_denominator=clock.tick_seconds.denominator;
    record.delay_numerator=stamp.latency_seconds.numerator;record.delay_denominator=stamp.latency_seconds.denominator;
    record.latency_samples=stamp.latency_samples;
    record.flags=std::uint16_t((stamp.has_sample_interval?HasInterval:0)|(stamp.frequency_dependent_latency?FrequencyDependent:0)|
                              (stamp.discontinuity?Discontinuity:0));
}
void extract_owner_publication(StreamingPcmCohort& cohort) noexcept {
    auto& record=cohort.record;auto& timing=cohort.timing;
    constexpr auto offset=StreamingPcmCohort::offsets[6];
    if(record.timing_kind!=2)return;
    const auto mask=cohort.payload[offset+19];
    if(mask&256){timing.owner_publication[0]=cohort.payload[offset+24];record.flags|=HasOwnerClock;}
    if(mask&512){timing.owner_publication[1]=cohort.payload[offset+25];record.flags|=HasOwnerMapping;}
}
void extract_diagnostics(StreamingPcmCohort& cohort,std::uint32_t& errors) noexcept {
    auto& record=cohort.record;const auto& payload=cohort.payload;const auto& header=cohort.timing.outcome.header;
    constexpr auto offset=StreamingPcmCohort::offsets[6];
    if(payload[offset+13]>UINT32_MAX){errors|=InvalidPayload;return;}
    record.timing_kind=std::uint32_t(payload[offset+13]);
    if(payload[offset+14]!=2 || (cohort.receipt.outcome && record.timing_kind!=2))errors|=InvalidPayload;
    if(cohort.receipt.outcome && (payload[offset+15]!=header.prepared_context_generation ||
        payload[offset+16]!=header.producer_invocation || payload[offset+17]!=header.analysis_version || payload[offset+18]!=header.kernel_profile))errors|=MismatchedCohort;
    extract_owner_publication(cohort);
    if(payload[offset+11]!=record.shapes[1][0] || payload[offset+12]!=record.shapes[2][0])errors|=InvalidPayload;
}
}
namespace {
bool begin_identity(StreamingPcmCohort& cohort,const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& source) noexcept {
    const auto* view=std::get_if<signal_contracts::NumericView>(&event.frame.payload);
    if(!view || !view->contract)return false;
    cohort.record={};cohort.timing={};cohort.stamp=event.frame.stamp;cohort.clock=view->contract->clock;cohort.receipt=source;
    auto& stamp=cohort.stamp;auto& clock=cohort.clock;
    if(!own_text(stamp.stream_id,cohort.stream,stamp.stream_id) || !own_text(clock.domain,cohort.clock_domain,clock.domain))return false;
    cohort.record.key={stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision,stamp.sequence,
                stamp.source_sequence,source.producer_invocation.value_or(0),source.prepared_context_generation};
    retain_window(cohort.record,stamp,clock);return true;
}
std::optional<float> legacy_value(const dataflow_runtime::NumericPortFrameView& event,const signal_contracts::NumericView& view) noexcept {
    constexpr FrameLimits limits{1,8192,65536,65536,1024,65536};
    if(validate_view(event.frame,limits)!=Status::ok)return {};
    std::uint64_t bits=0;if(load_bits(view,{0,0,0},DType::Float32,bits)!=Status::ok)return {};
    const auto value=std::bit_cast<float>(std::uint32_t(bits));
    return std::isfinite(value)?std::optional{value}:std::nullopt;
}
}
bool StreamingPcmCohort::begin(const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& source) noexcept {
    if(!begin_identity(*this,event,source))return false;
    if(!bind_outcome(*this,event,source))return false;
    if(source.producer_invocation && *source.producer_invocation)record.flags|=HasInvocation;
    active=true;return true;
}
bool StreamingPcmCohort::matches(const dataflow_runtime::NumericPortFrameView& event,const StreamingPublicationReceipt& source) const noexcept {
    const auto* view=std::get_if<signal_contracts::NumericView>(&event.frame.payload);
    if(!view || !view->contract)return false;
    const auto& other=view->contract->clock;
    return timing.control==event.streaming_control && same_lineage(stamp,event.frame.stamp) && same_time(stamp,event.frame.stamp) && same_receipt(receipt,source) &&
        clock.domain==other.domain && clock.sample_rate==other.sample_rate && clock.tick_seconds==other.tick_seconds;
}
bool StreamingPcmCohort::copy(std::size_t index,const dataflow_runtime::NumericPortFrameView& event) noexcept {
    const auto* view=std::get_if<signal_contracts::NumericView>(&event.frame.payload);
    if(!view || !shape_matches(index,*view))return false;
    const auto& layout=projection::layouts[index];
    record.status[index]=std::uint32_t(event.status);
    record.shapes[index]={std::uint16_t(view->actual[0]),std::uint16_t(layout.rank==Rank::Matrix?view->actual[1]:1)};
    if(event.frame.stamp.available)record.available_mask|=std::uint8_t(1u<<index);
    if(event.frame.stamp.available && event.status==signal_contracts::Status::ok) {
        if(!copy_payload(*this,index,*view))return false;
    }
    record.complete_mask|=std::uint8_t(1u<<index);return true;
}
bool StreamingPcmCohort::copy_legacy(std::size_t index,const dataflow_runtime::NumericPortFrameView& event) noexcept {
    const auto* view=std::get_if<signal_contracts::NumericView>(&event.frame.payload);
    if(index>=12 || !view || !view->contract || view->contract->dtype!=DType::Float32 || view->contract->shape.rank!=Rank::Scalar || view->actual[0]!=1)return false;
    timing.legacy_status[index]=std::uint32_t(event.status);timing.legacy_complete_mask|=std::uint16_t(1u<<index);
    if(!event.frame.stamp.available || event.status!=Status::ok)return true;
    const auto value=legacy_value(event,*view);if(!value)return false;
    timing.legacy[index]=*value;timing.legacy_available_mask|=std::uint16_t(1u<<index);return true;
}
void StreamingPcmCohort::fingerprint() noexcept {
    constexpr char schema[]="rhythm-projection-parity.v2";
    hash.reset();hash.addData(QByteArrayView(schema,sizeof(schema)));
    for(std::size_t index=0;index<8;++index)hash_projection(*this,index,false);
    const auto result=hash.resultView();
    std::memcpy(record.fingerprint.data(),result.data(),record.fingerprint.size());
    constexpr char musical_schema[]="rhythm-musical-candidates-events.v1";
    hash.reset();hash.addData(QByteArrayView(musical_schema,sizeof(musical_schema)));
    for(const auto index:std::array<std::size_t,4>{1,2,3,7})hash_projection(*this,index,true);
    const auto musical=hash.resultView();std::memcpy(timing.musical_fingerprint.data(),musical.data(),timing.musical_fingerprint.size());
}
void StreamingPcmCohort::extract(std::uint32_t& errors) noexcept {
    extract_top1(*this);extract_event(*this,errors);
    if(receipt.outcome && !issued_cohort_coherent(*this))errors|=InvalidPayload;
    if(available(*this,0) && integer_value(value(*this,0,84),32767) && (std::uint32_t(value(*this,0,84))&2)) {
        record.raw_observation=value(*this,0,88);record.flags|=HasRawObservation;
    }
    if(!available(*this,6))return;
    extract_diagnostics(*this,errors);
}
}
