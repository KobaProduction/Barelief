// SPDX-License-Identifier: MIT
#include <core_app/rhythm_comparison_view.h>
#include <pipeline/numeric_projection.h>
#include <barelief/ui_text.h>
#include <cmath>
#include <algorithm>
#include <tuple>

namespace core_app {
namespace {
auto publication_key(const signal_contracts::FrameStamp& stamp) {
    return std::tuple(stamp.epoch,stamp.producer_epoch,stamp.generation,stamp.graph_revision,stamp.sequence,stamp.source_sequence);
}
auto source_key(const signal_contracts::FrameStamp& stamp) {
    return std::tuple(stamp.epoch,stamp.producer_epoch,stamp.generation);
}
void own_stamp(std::optional<signal_contracts::FrameStamp>& target,const signal_contracts::FrameStamp& stamp) {
    target=stamp;target->stream_id={};
}
QString delivery_status(const pipeline::DeliveredNumericFrame& frame) {
    using signal_contracts::Status;
    if(frame.status==Status::unavailable || frame.status==Status::disconnected)return "Unavailable";
    if(frame.status!=Status::ok)return "Output error";
    if(!frame.frame || !frame.frame.view().stamp.available)return "Unavailable";
    return "Available";
}
bool read_value(const signal_contracts::NumericView& numeric,std::size_t index,double& value) {
    signal_contracts::NumericLiteral literal;
    const auto columns=numeric.actual[1];
    if(!columns || pipeline::read_numeric_literal(numeric,{0,index/columns,index%columns},literal)!=signal_contracts::Status::ok)return false;
    value=std::visit([](auto number){return double(number);},literal);
    return std::isfinite(value);
}
QString lineage(const pipeline::DeliveredNumericFrame& frame,const signal_contracts::FrameStamp& stamp) {
    return QStringLiteral("service_epoch=%1 graph_revision=%2\nproducer_epoch=%3 generation=%4 sequence=%5\nsource_sequence=%6 timestamp_ticks=%7 discontinuity=%8\nstatus_code=%9")
        .arg(frame.delivery.epoch).arg(frame.delivery.graph_revision).arg(stamp.producer_epoch)
        .arg(stamp.generation).arg(stamp.sequence).arg(stamp.source_sequence).arg(stamp.timestamp_ticks)
        .arg(stamp.discontinuity).arg(int(frame.status));
}
void read_preview(const signal_contracts::NumericView& numeric,RhythmComparisonValue& result,std::size_t count) {
    const auto shown=std::min(count,std::size_t(512));
    result.preview.reserve(shown);
    for(std::size_t i=0;i<shown;++i) {
        double value=0;
        if(!read_value(numeric,i,value)){result.status="Output error";result.preview.clear();return;}
        result.preview.push_back(value);
    }
}
QString preview_text(const std::vector<double>& values,std::size_t count,const QString& unit) {
    QStringList text;
    for(std::size_t i=0;i<std::min(values.size(),std::size_t(12));++i)text.push_back(QString::number(values[i],'g',7));
    return QStringLiteral("%1 %2 [%3%4]").arg(count).arg(unit,text.join(", "),count>12?QStringLiteral(", …"):QString{});
}
void scalar_value(const signal_contracts::NumericView& numeric,const RhythmComparisonOutput& output,
    RhythmComparisonValue& result) {
    double value=0;
    const auto index=output.scalar_index==-2?(numeric.actual[0]-1)*numeric.actual[1]:std::size_t(std::max(0,output.scalar_index));
    if(!read_value(numeric,index,value)){result.status="Output error";return;}
    result.preview={value};
    result.text=QString::number(value,'g',10);
    if(output.semantic=="bpm" && value<=0)result.status="No result";
}
void numeric_value(const signal_contracts::NumericView& numeric,const RhythmComparisonOutput& output,
    RhythmComparisonValue& result) {
    const auto count=numeric.actual[0]*numeric.actual[1];
    if(!count){result.status="Available empty";result.text="0";return;}
    if(output.scalar_index!=-1 || count==1){scalar_value(numeric,output,result);return;}
    read_preview(numeric,result,count);
    result.text=preview_text(result.preview,count,output.unit);
    result.details+=QStringLiteral("\nshape=%1×%2 planes=%3\nPreview: first %4 of %5 values")
        .arg(numeric.actual[0]).arg(numeric.actual[1]).arg(numeric.planes.size()).arg(result.preview.size()).arg(count);
}
void read_numeric_frame(const signal_contracts::DataFrameView& view,const RhythmComparisonOutput& output,
    RhythmComparisonValue& result) {
    const auto* numeric=std::get_if<signal_contracts::NumericView>(&view.payload);
    if(!numeric || !numeric->contract){result.status="Output error";return;}
    const auto& clock=numeric->contract->clock;
    result.details+=QStringLiteral("\nclock=%1 tick_seconds=%2/%3")
        .arg(QString::fromUtf8(clock.domain.data(),qsizetype(clock.domain.size()))).arg(clock.tick_seconds.numerator).arg(clock.tick_seconds.denominator);
    numeric_value(*numeric,output,result);
}
}
RhythmComparisonValue rhythm_comparison_value(const pipeline::DeliveredNumericFrame& frame,
    const RhythmComparisonOutput& output,qint64 received_ms) {
    RhythmComparisonValue result;
    result.received_ms=received_ms;result.delivery=frame.delivery;result.status=delivery_status(frame);
    if(!frame.frame)return result;
    const auto view=frame.frame.view();
    result.stamp=view.stamp;result.stamp.stream_id={};
    result.details=lineage(frame,view.stamp);
    if(result.status=="Available")read_numeric_frame(view,output,result);
    return result;
}
bool same_rhythm_publication(const signal_contracts::FrameStamp& a,const signal_contracts::FrameStamp& b) noexcept {
    return a.epoch==b.epoch && a.producer_epoch==b.producer_epoch && a.generation==b.generation &&
        a.graph_revision==b.graph_revision && a.sequence==b.sequence && a.source_sequence==b.source_sequence;
}
RhythmComparisonSourceFence::Event RhythmComparisonSourceFence::observe(const signal_contracts::FrameStamp& stamp) {
    if(latest_ && source_key(stamp)<source_key(*latest_))return Event::Stale;
    const bool changed=latest_ && source_key(stamp)!=source_key(*latest_);
    if(changed)clear();
    if(stamp.discontinuity && latest_ && publication_key(stamp)<publication_key(*latest_))return Event::Stale;
    const bool interrupted=stamp.discontinuity && (!discontinuity_ || !same_rhythm_publication(stamp,*discontinuity_));
    if(!latest_ || publication_key(stamp)>=publication_key(*latest_))own_stamp(latest_,stamp);
    if(interrupted)own_stamp(discontinuity_,stamp);
    return changed || interrupted?Event::Reset:Event::Accept;
}
void RhythmComparisonSourceFence::clear() noexcept {latest_.reset();discontinuity_.reset();}
void RhythmComparisonSnapshotPairing::add(Location location,pipeline::EndpointIdentity anchor) {
    if(anchor.node<0)return;
    routes_[anchor].push_back(location);pending_.emplace(location,Pending{std::move(anchor),{},0});
}
void RhythmComparisonSnapshotPairing::observe(const pipeline::EndpointIdentity& endpoint,RhythmComparisonWindow window) {
    if(!routes_.contains(endpoint) || !window.frames)return;
    const auto previous=windows_.find(endpoint);
    if(previous!=windows_.end() && publication_key(window.stamp)<publication_key(previous->second.stamp))return;
    window.stamp.stream_id={};windows_[endpoint]=std::move(window);
}
void RhythmComparisonSnapshotPairing::stage(Location location,RhythmComparisonValue value) {
    auto found=pending_.find(location);if(found==pending_.end())return;
    if(value.preview.size()>512)value.preview.resize(512);
    if(found->second.value && publication_key(value.stamp)<publication_key(found->second.value->stamp))return;
    if(found->second.value)++found->second.unmatched;
    value.stamp.stream_id={};found->second.value=std::move(value);
}
std::optional<RhythmComparisonValue> RhythmComparisonSnapshotPairing::take(Location location) {
    auto found=pending_.find(location);if(found==pending_.end() || !found->second.value)return {};
    const auto window=windows_.find(found->second.anchor);if(window==windows_.end())return {};
    const auto& pending=*found->second.value;
    if(pending.delivery!=window->second.delivery || !same_rhythm_publication(pending.stamp,window->second.stamp))return {};
    auto result=std::move(found->second.value);found->second.value.reset();result->window=window->second;return result;
}
std::uint64_t RhythmComparisonSnapshotPairing::unmatched(Location location) const {
    const auto found=pending_.find(location);return found==pending_.end()?0:found->second.unmatched;
}
void RhythmComparisonSnapshotPairing::clear() {
    windows_.clear();for(auto& [location,pending]:pending_){pending.value.reset();pending.unmatched=0;}
}
}
