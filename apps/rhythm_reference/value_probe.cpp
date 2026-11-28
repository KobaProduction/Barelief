// SPDX-License-Identifier: AGPL-3.0-or-later
#include "value_probe.h"
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdexcept>

namespace {
pipeline::EndpointIdentity endpoint(const domain::NumericProcessingGraph& graph,const QString& text) {
    const auto parts=text.split(':');bool node_ok=false,port_ok=false;
    if(parts.size()!=2)throw std::invalid_argument("observe expects node:port");
    const auto node=parts[0].toInt(&node_ok);const auto port=parts[1].toUInt(&port_ok);
    const auto found=std::find_if(graph.nodes.begin(),graph.nodes.end(),[=](const auto& value){return value.id==node;});
    if(!node_ok || !port_ok || port>65535 || found==graph.nodes.end())throw std::invalid_argument("unknown observed node");
    if(std::none_of(found->outputs.begin(),found->outputs.end(),[=](const auto& value){return value.id==port;}))throw std::invalid_argument("unknown observed output");
    return {graph.graph_id,node,pipeline::PortDirection::Output,domain::PortId(port)};
}
QJsonValue first_value(const pipeline::SessionFrame& frame,pipeline::SessionDType dtype) {
    using DType=pipeline::SessionDType;
    const auto sample=frame.number(0);
    if(!sample)return "unsupported dtype";
    if(dtype==DType::UInt64)return QString::number(std::get<std::uint64_t>(*sample));
    if(dtype!=DType::Float32 && dtype!=DType::Float64)return "unsupported dtype";
    const auto value=std::visit([](auto number){return double(number);},*sample);
    return std::isfinite(value)?QJsonValue(value):QJsonValue(QString::number(value));
}
QJsonObject stamp_json(const pipeline::SessionFrameStamp& stamp) {
    return {{"sequence",QString::number(stamp.sequence)},{"source_sequence",QString::number(stamp.source_sequence)},
        {"generation",QString::number(stamp.generation)},{"producer_epoch",QString::number(stamp.producer_epoch)},
        {"sample_begin",qint64(stamp.sample_begin)},{"sample_count",QString::number(stamp.sample_count)}};
}
}
void ValueProbe::Lineage::observe(const pipeline::DeliveredNumericFrame& frame) noexcept {
    auto stamp=frame.frame.stamp();stamp.stream_id={};
    if(!count){first=stamp;fence=frame.delivery;}
    else {
        const auto step=std::uint64_t(stamp.sample_begin)-std::uint64_t(last.sample_begin);
        if(count==1)sample_step=step;
        continuous=continuous && !stamp.discontinuity && stamp.sequence==last.sequence+1 && stamp.sample_begin>last.sample_begin && step==sample_step &&
            stamp.source_sequence>=last.source_sequence && stamp.sample_count==first.sample_count;
    }
    continuous=continuous && frame.delivery==fence && stamp.graph_revision==fence.graph_revision && stamp.epoch==fence.epoch &&
        stamp.has_sample_interval && stamp.sample_count && stamp.generation==first.generation && stamp.producer_epoch==first.producer_epoch;
    last=stamp;++count;
}
QJsonObject ValueProbe::Lineage::report() const {
    return {{"count",qint64(count)},{"graph_revision",QString::number(fence.graph_revision)},{"epoch",QString::number(fence.epoch)},
        {"continuous",continuous},{"sample_step",QString::number(sample_step)},{"first",stamp_json(first)},{"last",stamp_json(last)}};
}
struct ValueProbe::State {
    explicit State(bool capture):capture_lineage(capture) {}
    mutable std::mutex mutex;
    const bool capture_lineage;
    std::uint64_t available=0,unavailable=0,nonempty=0;
    QString selected;
    domain::NodeId node=-1;
    QJsonArray shape;
    QJsonValue value;
    Lineage lineage;
    void observe(const pipeline::DeliveredNumericFrame& frame) {
        std::lock_guard lock(mutex);
        if(frame.status!=pipeline::SessionStatus::ok || !frame.frame.stamp().available){++unavailable;return;}
        ++available;
        const auto view=frame.frame.description();
        if(!view || !view->dtype || !view->extents[0] || !view->extents[1])return;
        ++nonempty;shape={int(view->extents[0]),int(view->extents[1])};value=first_value(frame.frame,*view->dtype);
        if(capture_lineage)lineage.observe(frame);
    }
};
ValueProbe::ValueProbe(pipeline::NumericEngine& engine,const domain::NumericProcessingGraph& graph,const QString& text,bool capture_lineage)
    :ValueProbe(engine,text.isEmpty()?pipeline::EndpointIdentity{}:endpoint(graph,text),capture_lineage) {
    if(state_)state_->selected=text;
}
ValueProbe::ValueProbe(pipeline::NumericEngine& engine,pipeline::EndpointIdentity selected,bool capture_lineage):engine_(engine) {
    if(selected.node<0)return;
    state_=std::make_shared<State>(capture_lineage);state_->node=selected.node;
    state_->selected=QStringLiteral("%1:%2").arg(selected.node).arg(selected.port);
    token_=engine_.subscribe_numeric_tap({selected},[state=state_](auto frame){state->observe(frame);},{});
    if(!token_)throw std::runtime_error("observed output subscription rejected");
}
ValueProbe::~ValueProbe(){if(token_)engine_.unsubscribe_numeric_tap(token_);}
bool ValueProbe::satisfied() const {
    if(!state_)return true;
    std::lock_guard lock(state_->mutex);return state_->nonempty!=0;
}
domain::NodeId ValueProbe::node() const {return state_?state_->node:-1;}
ValueProbe::Lineage ValueProbe::lineage() const {
    if(!state_)return {};
    std::lock_guard lock(state_->mutex);return state_->lineage;
}
QJsonObject ValueProbe::report(bool with_lineage) const {
    if(!state_)return {{"enabled",false}};
    std::lock_guard lock(state_->mutex);
    QJsonObject result{{"enabled",true},{"endpoint",state_->selected},{"available",qint64(state_->available)},{"unavailable",qint64(state_->unavailable)},
        {"nonempty",qint64(state_->nonempty)},{"last_shape",state_->shape},{"first_value",state_->value}};
    if(with_lineage)result.insert("lineage",state_->lineage.report());
    return result;
}
