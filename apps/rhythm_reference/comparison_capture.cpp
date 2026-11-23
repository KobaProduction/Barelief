// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_capture.h"
#include <core_app/numeric_snapshot_extent.h>
#include <QHash>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace signal_contracts;
using namespace dataflow_runtime;
constexpr std::size_t maximum_capture_bytes=268435456;
QString text(const std::string& value) {return QString::fromStdString(value);}
bool same(rhythm_frontend::Port port,const NumericPortFrameView& event) noexcept {
    return port.node==event.identity.node && port.port==event.identity.port;
}
template<class T> bool read_number(const NumericView& view,std::size_t row,double& value) noexcept {
    T actual{};if(load_element(view,{0,row,0},actual)!=Status::ok)return false;
    value=double(actual);return true;
}
bool number(const NumericView& view,std::size_t row,double& value) noexcept {
    if(!view.contract || row>=view.actual[0])return false;
    switch(view.contract->dtype) {
    case DType::Float32:return read_number<float>(view,row,value);
    case DType::Float64:return read_number<double>(view,row,value);
    case DType::UInt64:return read_number<std::uint64_t>(view,row,value);
    case DType::UInt32:return read_number<std::uint32_t>(view,row,value);
    case DType::UInt16:return read_number<std::uint16_t>(view,row,value);
    case DType::UInt8:return read_number<std::uint8_t>(view,row,value);
    case DType::Int64:return read_number<std::int64_t>(view,row,value);
    case DType::Int32:return read_number<std::int32_t>(view,row,value);
    case DType::Int16:return read_number<std::int16_t>(view,row,value);
    case DType::Int8:return read_number<std::int8_t>(view,row,value);
    default:return false;
    }
}
double seconds(const FrameStamp& stamp,const NumericContract& contract) noexcept {
    return double(stamp.timestamp_ticks)*double(contract.clock.tick_seconds.numerator)/double(contract.clock.tick_seconds.denominator);
}
struct EventRange {std::size_t begin=0,count=0;bool published=false;};
struct Record {
    FrameStamp stamp;
    FrameStamp observation_stamp;
    double observed=0,available=0,bpm=0,confidence=0,origin=0,end=0,published=0;
    EventRange onsets,beats;
    unsigned state=0;
    bool has_confidence=false,has_extent=false,has_publication=false;
    rhythm_frontend::SnapshotExtent geometry;
    std::uint64_t reset_id=0;
    double source_origin=0;
    bool current_publication=false,unobserved_packet_error=false;
};
struct Endpoint {
    full_comparison::Output specification;
    rhythm_frontend::SnapshotExtent extent;
    bool has_extent=false;
    std::array<double,16> diagnostic{};
    std::size_t diagnostic_count=0,publications=0,unavailable=0,errors=0;
    std::vector<double> pending;
    std::size_t pending_count=0;
    double gate=0,last_event=-1;
    bool pending_publication=false;
    bool authoritative=false;
    bool extent_fresh=false,pending_scalar=false;
    double scalar_value=0;
    FrameStamp pending_stamp;
    FrameStamp extent_stamp;
};
struct MethodState {
    full_comparison::Method specification;
    std::vector<Endpoint> endpoints;
    std::vector<Record> records;
    Record latest;
    bool seen=false,pending_error=false,pending_unavailable=false;
    bool ready=true;
    bool frame_published=false;
    bool accepts_delayed_tempogram=false;
};
QJsonObject lineage(const FrameStamp& stamp) {
    return {{"epoch",qint64(stamp.epoch)},{"producer_epoch",qint64(stamp.producer_epoch)},
        {"generation",qint64(stamp.generation)},{"graph_revision",qint64(stamp.graph_revision)},
        {"source_sequence",qint64(stamp.source_sequence)},{"publication_sequence",qint64(stamp.sequence)},
        {"timestamp_ticks",qint64(stamp.timestamp_ticks)},{"discontinuity",stamp.discontinuity}};
}
QString policy(const MethodState& method,const char* semantic) {
    for(const auto& endpoint:method.endpoints)
        if(endpoint.specification.semantic==semantic)return text(endpoint.specification.policy);
    return "unsupported";
}
bool accepted(const Record& record,double event) noexcept {
    return std::isfinite(event) && event>=std::max(0.,record.source_origin) && event<=record.available &&
        (!record.has_extent || (event>=record.origin && event<=record.end));
}
double event_coordinate(const Endpoint& endpoint,double value,std::size_t row,const Record& record,const rhythm_frontend::Profile& profile) noexcept {
    const auto& basis=endpoint.specification.time_basis;
    if(basis=="snapshot_seconds")return endpoint.extent.origin_seconds+value;
    if(basis=="snapshot_frames")return endpoint.extent.origin_seconds+value*double(profile.hop_samples)/profile.sample_rate;
    if(basis=="snapshot_mask")return value>0?endpoint.extent.origin_seconds+double(row)*profile.hop_samples/profile.sample_rate:-1;
    if(basis=="absolute_samples")return record.source_origin+value/profile.sample_rate;
    if(basis=="decision_flag")return value>0?record.observed:-1;
    return value;
}
double event_seconds(const Endpoint& endpoint,double value,std::size_t row,const Record& record,const rhythm_frontend::Profile& profile) noexcept {
    return event_coordinate(endpoint,value,row,record,profile)+endpoint.specification.event_offset_seconds;
}
QJsonArray event_json(std::span<const double> values,const Record& record,const QString& prefix) {
    QJsonArray result;
    const auto& source=record.observation_stamp;
    const auto identity=QString("%1/%2/%3/%4/").arg(source.epoch).arg(source.producer_epoch).arg(source.generation).arg(record.reset_id);
    QHash<QString,qsizetype> occurrences;
    for(const auto value:values){
        const auto coordinate=QString::number(value,'f',9);
        const auto occurrence=++occurrences[coordinate];
        // Sparse backtracking can map several detections to one minimum.
        auto id=prefix+identity+coordinate;
        if(occurrence>1)id+=QStringLiteral("/occurrence/")+QString::number(occurrence);
        result.append(QJsonObject{{"event_id",id},{"t_event_s",value},{"t_obs_s",record.observed},{"t_available_s",record.available}});
    }
    return result;
}
const char* status(unsigned value) {
    constexpr std::array<const char*,4> names{"unavailable","no_result","available","error"};
    return names[std::min(value,3u)];
}
bool same_source(const FrameStamp& a,const FrameStamp& b) noexcept {
    return a.epoch==b.epoch && a.producer_epoch==b.producer_epoch && a.generation==b.generation;
}
bool paired_publication(const FrameStamp& a,const FrameStamp& b) noexcept {
    return same_source(a,b) && a.graph_revision==b.graph_revision && a.sequence==b.sequence && a.source_sequence==b.source_sequence;
}
}

struct ComparisonCapture::Impl {
    rhythm_frontend::Profile profile;
    NumericContract marker_contract;
    std::vector<MethodState> methods;
    std::vector<double> events,costs;
    std::size_t used_events=0,count=0;
    double frontier=0;
    std::uint64_t reset_id=0,outside_deliveries=0,outside_errors=0;
    FrameStamp marker;
    double source_origin=0;
    bool overflow=false,marker_error=false,active=false,frame_open=false;
    domain::NodeId delayed_node=-1;
    Impl(const full_comparison::Composition& composition,const PreparedGraph& plan,const rhythm_frontend::Profile& p,
        std::size_t maximum,bool delayed_tempogram):profile(p),delayed_node(delayed_tempogram?composition.ready_tempogram:-1) {
        const auto contract=plan.port_contract(composition.frontend.unwindowed_pcm.node,domain::PortDirection::Output,composition.frontend.unwindowed_pcm.port);
        if(!contract || !std::holds_alternative<NumericContract>(*contract))throw std::invalid_argument("Missing comparison analysis marker");
        marker_contract=std::get<NumericContract>(*contract);allocate(composition,plan,maximum);
    }
    void allocate(const full_comparison::Composition& composition,const PreparedGraph& plan,std::size_t maximum) {
        const auto method_count=composition.methods.size();
        if(!maximum || !method_count || maximum>maximum_capture_bytes/method_count/sizeof(Record)/2)
            throw std::invalid_argument("Comparison frame capture exceeds bounded budget");
        methods.reserve(method_count);costs.resize(maximum);
        events.resize(std::min(maximum*method_count*32,maximum_capture_bytes/sizeof(double)/2));
        for(const auto& method:composition.methods)prepare_method(method,plan,maximum);
    }
    void prepare_method(const full_comparison::Method& method,const PreparedGraph& plan,std::size_t maximum) {
        MethodState state;state.specification=method;state.records.resize(maximum);
        state.endpoints.reserve(method.outputs.size());
        for(const auto& output:method.outputs)state.endpoints.push_back(prepare_endpoint(output,plan));
        if(std::all_of(method.outputs.begin(),method.outputs.end(),[](const auto& output){return output.semantic=="diagnostic";}) && !state.endpoints.empty())
            state.endpoints.front().authoritative=true;
        state.accepts_delayed_tempogram=delayed_node>=0 && !method.outputs.empty() &&
            std::all_of(method.outputs.begin(),method.outputs.end(),[this](const auto& output){
                return output.port.node==delayed_node && output.semantic=="diagnostic";
            });
        methods.push_back(std::move(state));
    }
    static Endpoint prepare_endpoint(const full_comparison::Output& output,const PreparedGraph& plan) {
        Endpoint endpoint;endpoint.specification=output;endpoint.authoritative=output.semantic!="diagnostic";
        if(output.semantic!="onsets" && output.semantic!="beats")return endpoint;
        const auto contract=plan.port_contract(output.port.node,domain::PortDirection::Output,output.port.port);
        if(!contract || !std::holds_alternative<NumericContract>(*contract))throw std::invalid_argument("Missing event endpoint");
        const auto maximum=std::get<NumericContract>(*contract).shape.extents[0].maximum;
        if(maximum>65536)throw std::invalid_argument("Event endpoint exceeds bounded measurement width");
        endpoint.pending.resize(std::size_t(maximum));return endpoint;
    }
    void reset_source(const FrameStamp& next) noexcept {
        for(auto& method:methods){method.latest={};method.seen=false;method.ready=true;reset_frame(method);
            for(auto& endpoint:method.endpoints)reset_endpoint(endpoint);}
        source_origin=seconds(next,marker_contract);++reset_id;
    }
    void begin(const FrameStamp& next) noexcept {
        if(frame_open)marker_error=true;
        const auto gap=active && !continuous(next);
        if(!active || !same_source(next,marker) || next.discontinuity || gap)reset_source(next);
        marker=next;marker.stream_id={};active=true;frame_open=true;
    }
    bool continuous(const FrameStamp& next) const noexcept {
        const auto hop=std::int64_t(profile.hop_samples);
        if(marker.has_sample_interval && next.has_sample_interval)
            return marker.sample_begin<=std::numeric_limits<std::int64_t>::max()-hop && next.sample_begin==marker.sample_begin+hop;
        const auto interval=double(profile.hop_samples)/profile.sample_rate;
        return std::abs(seconds(next,marker_contract)-seconds(marker,marker_contract)-interval)<=1e-9;
    }
    static void reset_endpoint(Endpoint& endpoint) noexcept {
        endpoint.has_extent=false;endpoint.extent_fresh=false;endpoint.gate=0;endpoint.last_event=-1;
        endpoint.pending_publication=false;endpoint.pending_scalar=false;
    }
    void extent(Endpoint& endpoint,const NumericPortFrameView& event) noexcept {
        if(!same(endpoint.specification.snapshot,event))return;
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        rhythm_frontend::SnapshotExtent candidate;
        if(event.status!=Status::ok || !event.frame.stamp.available || !view || !snapshot_extent(*view,candidate))return;
        endpoint.extent=candidate;endpoint.has_extent=true;endpoint.extent_fresh=true;
        endpoint.extent_stamp=event.frame.stamp;endpoint.extent_stamp.stream_id={};
    }
    bool snapshot_extent(const NumericView& view,rhythm_frontend::SnapshotExtent& out) const noexcept {
        if(!view.contract || (view.contract->shape.rank!=Rank::Vector && view.contract->shape.rank!=Rank::Matrix))return false;
        const auto& axis=view.contract->coordinates[0];
        return axis.mode==CoordinateMode::ExplicitFloat64LE && axis.unit==NumericUnit::Seconds &&
            rhythm_frontend::snapshot_extent(view.coordinates.axes[0],view.actual[0],profile,out);
    }
    bool geometry(MethodState& method,const Endpoint& endpoint) noexcept {
        if(!endpoint.has_extent)return false;
        method.latest.geometry=endpoint.extent;
        method.latest.origin=std::max({0.,source_origin,endpoint.extent.origin_seconds});
        method.latest.end=std::min(frontier,endpoint.extent.frame_grid_end_seconds);
        method.latest.has_extent=method.latest.origin<=method.latest.end;return method.latest.has_extent;
    }
    static void published(MethodState& method,const Endpoint& endpoint) noexcept {
        method.seen=true;method.latest.published=method.latest.observed;method.latest.stamp=endpoint.pending_stamp;method.latest.has_publication=true;
        method.frame_published=true;
    }
    bool snapshot_valid(MethodState& method,const Endpoint& endpoint) noexcept {
        if(endpoint.specification.snapshot.node<0)return true;
        if(!endpoint.extent_fresh)return false;
        if(!paired_publication(endpoint.extent_stamp,endpoint.pending_stamp) || !geometry(method,endpoint)){
            method.pending_error=true;return false;
        }
        return true;
    }
    void append_events(MethodState& method,Endpoint& endpoint) noexcept {
        if(!endpoint.pending_publication)return;
        endpoint.pending_publication=false;
        if(!snapshot_valid(method,endpoint))return;
        auto& range=endpoint.specification.semantic=="onsets"?method.latest.onsets:method.latest.beats;
        range={used_events,0,true};
        published(method,endpoint);
        if(endpoint.specification.gate.node>=0 && endpoint.gate<=0)return;
        for(std::size_t row=0;row<endpoint.pending_count;++row)append_event(method,endpoint,row,range);
    }
    void append_event(MethodState& method,Endpoint& endpoint,std::size_t row,EventRange& range) noexcept {
        const auto value=endpoint.pending[row];
        const auto event=event_seconds(endpoint,value,row,method.latest,profile);
        if(!accepted(method.latest,event))return;
        if(endpoint.specification.policy=="incremental" && event<=endpoint.last_event)return;
        if(used_events==events.size()){overflow=true;return;}
        events[used_events++]=event;++range.count;endpoint.last_event=event;
    }
    void pending_events(MethodState& method,Endpoint& endpoint,const NumericView& view) noexcept {
        if(view.actual[0]>endpoint.pending.size()){overflow=true;return;}
        endpoint.pending_count=view.actual[0];endpoint.pending_publication=true;
        for(std::size_t i=0;i<view.actual[0];++i)
            if(!number(view,i,endpoint.pending[i]))method.pending_error=true;
    }
    static void gate(Endpoint& endpoint,const NumericPortFrameView& event) noexcept {
        if(!same(endpoint.specification.gate,event))return;
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        endpoint.gate=0;
        if(event.status==Status::ok && event.frame.stamp.available && view)number(*view,0,endpoint.gate);
    }
    void scalar(MethodState& method,Endpoint& endpoint,const NumericView& view) noexcept {
        if(endpoint.specification.semantic!="bpm" && endpoint.specification.semantic!="confidence" && endpoint.specification.semantic!="readiness")return;
        double value=0;const auto requested=endpoint.specification.scalar_index;
        const auto index=requested==-2 && view.actual[0]?view.actual[0]-1:std::size_t(std::max(0,requested));
        if(view.actual[0] && !number(view,index,value)){method.pending_error=true;return;}
        endpoint.scalar_value=value;endpoint.pending_scalar=true;
    }
    void apply_scalar(MethodState& method,Endpoint& endpoint) noexcept {
        if(!endpoint.pending_scalar)return;
        endpoint.pending_scalar=false;
        if(!snapshot_valid(method,endpoint))return;
        const auto value=endpoint.scalar_value;published(method,endpoint);
        if(endpoint.specification.semantic=="bpm")method.latest.bpm=std::isfinite(value) && value>0?value:0;
        if(endpoint.specification.semantic=="readiness")method.ready=std::isfinite(value) && value>0;
        if(endpoint.specification.semantic=="confidence"){
            method.latest.confidence=value;method.latest.has_confidence=std::isfinite(value);
        }
    }
    void diagnostic(Endpoint& endpoint,const NumericView& view) noexcept {
        ++endpoint.publications;endpoint.diagnostic_count=std::min(view.actual[0],endpoint.diagnostic.size());
        for(std::size_t i=0;i<endpoint.diagnostic_count;++i)
            if(!number(view,i,endpoint.diagnostic[i]))endpoint.diagnostic[i]=std::numeric_limits<double>::quiet_NaN();
    }
    void publication(MethodState& method,Endpoint& endpoint,const NumericPortFrameView& event) noexcept {
        if(!same(endpoint.specification.port,event))return;
        if(event.status!=Status::ok || !event.frame.stamp.available){
            ++endpoint.unavailable;
            if(endpoint.authoritative && endpoint.specification.policy!="latest_snapshot")unavailable(method,event);
            if(event.status!=Status::ok && event.status!=Status::unavailable){++endpoint.errors;method.pending_error=true;}
            return;
        }
        available_publication(method,endpoint,event);
    }
    void available_publication(MethodState& method,Endpoint& endpoint,const NumericPortFrameView& event) noexcept {
        endpoint.pending_stamp=event.frame.stamp;endpoint.pending_stamp.stream_id={};method.latest.available=frontier;
        method.latest.observed=seconds(event.frame.stamp,marker_contract);
        if(endpoint.authoritative && endpoint.specification.semantic=="diagnostic"){
            published(method,endpoint);
        }
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        if(!view){method.pending_error=true;return;}
        diagnostic(endpoint,*view);
        if(endpoint.specification.semantic=="onsets" || endpoint.specification.semantic=="beats")pending_events(method,endpoint,*view);
        else scalar(method,endpoint,*view);
    }
    static void unavailable(MethodState& method,const NumericPortFrameView& event) noexcept {
        if(event.status!=Status::ok && event.status!=Status::unavailable)method.pending_error=true;
        else method.pending_unavailable=true;
    }
    void observe(const NumericPortFrameView& event,std::optional<std::size_t> delayed_observation) noexcept {
        if(event.direction!=domain::PortDirection::Output)return;
        if(!frame_open){observe_outside(event,delayed_observation);return;}
        observe_frame(event);
    }
    void observe_frame(const NumericPortFrameView& event) noexcept {
        for(auto& method:methods)for(auto& endpoint:method.endpoints){extent(endpoint,event);gate(endpoint,event);}
        for(auto& method:methods)for(auto& endpoint:method.endpoints)publication(method,endpoint,event);
    }
    void observe_outside(const NumericPortFrameView& event,std::optional<std::size_t> observation) noexcept {
        for(auto& method:methods)for(auto& endpoint:method.endpoints){
            if(!same(endpoint.specification.port,event))continue;
            if(method.accepts_delayed_tempogram){observe_delayed(method,endpoint,event,observation);continue;}
            ++outside_deliveries;
            if(event.status!=Status::ok && event.status!=Status::unavailable)++outside_errors;
        }
    }
    Record* delayed_record(MethodState& method,const FrameStamp& stamp,std::optional<std::size_t> observation) noexcept {
        if(!observation || *observation>=count)return nullptr;
        auto& record=method.records[*observation];
        const auto& source=record.observation_stamp;
        if(!same_source(source,stamp) || source.graph_revision!=stamp.graph_revision || source.source_sequence!=stamp.source_sequence)return nullptr;
        return &record;
    }
    void delayed_available(Record& record,const FrameStamp& stamp) const noexcept {
        record.stamp=stamp;
        record.stamp.stream_id={};
        record.has_publication=record.current_publication=true;
        record.published=record.observed;
        record.available=frontier;
        if(record.state!=3)record.state=2;
    }
    static void delayed_unavailable(Endpoint& endpoint,Record* record,Status status) noexcept {
        ++endpoint.unavailable;
        if(status!=Status::ok && status!=Status::unavailable){
            ++endpoint.errors;
            if(record)record->state=3;
        }else if(record && endpoint.authoritative){
            record->state=0;
        }
    }
    void observe_delayed(MethodState& method,Endpoint& endpoint,const NumericPortFrameView& event,
        std::optional<std::size_t> observation) noexcept {
        auto* record=delayed_record(method,event.frame.stamp,observation);
        if(event.status!=Status::ok || !event.frame.stamp.available){
            delayed_unavailable(endpoint,record,event.status);
            return;
        }
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        if(!record || !view){marker_error=true;return;}
        diagnostic(endpoint,*view);
        if(endpoint.authoritative)delayed_available(*record,event.frame.stamp);
    }
    unsigned state(const MethodState& method) const noexcept {
        if(method.pending_error)return 3;
        if(method.pending_unavailable)return 0;
        if(!method.ready)return 1;
        if(!method.seen)return 1;
        if(method.latest.bpm>0 || method.latest.onsets.published || method.latest.beats.published)return 2;
        return method.specification.tempo_supported?1:2;
    }
    void finish_method(MethodState& method,const FrameStamp& stamp,double observed) noexcept {
        method.latest.observed=observed;
        method.latest.source_origin=source_origin;
        finish_endpoints(method);
        if(method.frame_published)method.latest.published=observed;
        auto record=method.latest;record.state=state(method);record.available=frontier;record.observed=observed;
        observation(record,stamp,method.frame_published);
        if(record.state!=2)record.bpm=0;
        clear_failed_record(record);
        method.records[count]=record;reset_frame(method);
    }
    static void clear_failed_record(Record& record) noexcept {
        if(record.state!=0 && record.state!=3)return;
        record.onsets={};record.beats={};record.has_confidence=false;
    }
    void observation(Record& record,const FrameStamp& stamp,bool published) const noexcept {
        record.observation_stamp=stamp;record.observation_stamp.stream_id={};record.reset_id=reset_id;
        record.current_publication=published;record.unobserved_packet_error=false;
    }
    void finish_endpoints(MethodState& method) noexcept {
        for(auto& endpoint:method.endpoints){append_events(method,endpoint);apply_scalar(method,endpoint);endpoint.extent_fresh=false;}
    }
    static void reset_frame(MethodState& method) noexcept {
        method.latest.onsets={};method.latest.beats={};method.pending_error=false;method.pending_unavailable=false;method.frame_published=false;
    }
    void finish(const FrameStamp& stamp,std::uint64_t duration) noexcept {
        if(!frame_open || !same_source(marker,stamp) || marker.timestamp_ticks!=stamp.timestamp_ticks){marker_error=true;return;}
        frame_open=false;
        if(count==costs.size()){overflow=true;return;}
        const auto observed=seconds(stamp,marker_contract);
        for(auto& method:methods)finish_method(method,stamp,observed);
        costs[count++]=double(duration)/1000.;
    }
    void packet_error(std::size_t first) noexcept {
        for(auto& method:methods)for(auto i=first;i<count;++i){auto& record=method.records[i];
            if(record.current_publication || record.state==3)continue;
            record.state=0;record.bpm=0;record.has_confidence=false;record.onsets={};record.beats={};record.unobserved_packet_error=true;
        }
    }
    QJsonObject record_json(const MethodState& method,const Record& record,std::size_t sequence) const {
        const auto publication=record.has_publication?QJsonValue(lineage(record.stamp)):QJsonValue::Null;
        QJsonObject result{{"epoch",qint64(record.observation_stamp.epoch)},{"sequence",qint64(sequence)},
            {"t_obs_s",record.observed},{"t_available_s",record.available},{"status",status(record.state)},
            {"bpm",record.bpm>0?QJsonValue(record.bpm):QJsonValue::Null},{"lineage",publication},
            {"observation_lineage",lineage(record.observation_stamp)},{"publication_lineage",publication},
            {"source_reset_id",qint64(record.reset_id)},{"source_origin_s",record.source_origin},
            {"published_this_frame",record.current_publication},
            {"last_publication_s",record.has_publication?QJsonValue(record.published):QJsonValue::Null},
            {"publication_age_s",record.has_publication?QJsonValue(std::max(0.,record.observed-record.published)):QJsonValue::Null}};
        if(record.state==3)result.insert("reason","numeric publication error");
        if(record.unobserved_packet_error)result.insert("reason","not observed in packet containing a downstream execution error; exact failing frame is not inferred");
        if(record.has_confidence)result.insert("confidence",QJsonObject{{"value",record.confidence},{"meaning",text(method.specification.confidence_meaning)}});
        append_event_json(result,method,record);return result;
    }
    void append_event_json(QJsonObject& result,const MethodState& method,const Record& record) const {
        const auto prefix=text(method.specification.family)+"/"+text(method.specification.variant)+"/";
        if(record.has_extent)result.insert("snapshot_extent_s",QJsonArray{record.origin,record.end});
        if(record.has_extent)result.insert("snapshot_geometry",QJsonObject{{"history_origin_s",record.geometry.origin_seconds},
            {"frame_grid_end_s",record.geometry.frame_grid_end_seconds},{"processed_until_s",record.geometry.processed_until_seconds},
            {"frames",qint64(record.geometry.frames)}});
        if(record.onsets.published)result.insert("onsets",event_json(std::span(events).subspan(record.onsets.begin,record.onsets.count),record,prefix+"onsets/"));
        if(record.beats.published)result.insert("beats",event_json(std::span(events).subspan(record.beats.begin,record.beats.count),record,prefix+"beats/"));
    }
    QJsonArray diagnostics(const MethodState& method) const {
        QJsonArray result;
        for(const auto& endpoint:method.endpoints){
            QJsonArray values;
            for(std::size_t i=0;i<endpoint.diagnostic_count;++i)
                values.append(std::isfinite(endpoint.diagnostic[i])?QJsonValue(endpoint.diagnostic[i]):QJsonValue::Null);
            const auto& output=endpoint.specification;
            result.append(QJsonObject{{"key",text(output.key)},{"node",output.port.node},{"port",output.port.port},
                {"semantic",text(output.semantic)},{"time_basis",text(output.time_basis)},{"unit",text(output.unit)},
                {"publications",qint64(endpoint.publications)},{"unavailable",qint64(endpoint.unavailable)},
                {"errors",qint64(endpoint.errors)},{"latest_first_16_values",values}});
        }
        return result;
    }
    QJsonArray records(const MethodState& method) const {
        QJsonArray result;
        Record previous;
        for(std::size_t i=0;i<count;++i){
            auto record=method.records[i];
            if(method.accepts_delayed_tempogram)restore_delayed_publication(record,previous);
            result.append(record_json(method,record,i));
        }
        return result;
    }
    static void restore_delayed_publication(Record& record,Record& previous) noexcept {
        if(record.current_publication){previous=record;return;}
        if(!previous.has_publication || previous.reset_id!=record.reset_id)return;
        record.has_publication=true;
        record.published=previous.published;
        record.stamp=previous.stamp;
        record.available=std::max(record.available,previous.available);
        if(record.state==1)record.state=2;
    }
};

ComparisonCapture::ComparisonCapture(const full_comparison::Composition& composition,const PreparedGraph& plan,
    const rhythm_frontend::Profile& profile,std::size_t maximum,bool delayed_tempogram)
    :impl_(std::make_unique<Impl>(composition,plan,profile,maximum,delayed_tempogram)) {}
ComparisonCapture::~ComparisonCapture()=default;
void ComparisonCapture::set_frontier(double seconds) noexcept {impl_->frontier=seconds;}
void ComparisonCapture::begin_frame(const FrameStamp& stamp) noexcept {impl_->begin(stamp);}
std::optional<std::size_t> ComparisonCapture::current_frame() const noexcept {
    return impl_->frame_open?std::optional{impl_->count}:std::nullopt;
}
void ComparisonCapture::observe(const NumericPortFrameView& event,std::optional<std::size_t> delayed_observation) noexcept {
    impl_->observe(event,delayed_observation);
}
void ComparisonCapture::finish_frame(const FrameStamp& stamp,std::uint64_t elapsed) noexcept {impl_->finish(stamp,elapsed);}
void ComparisonCapture::mark_packet_error(std::size_t first) noexcept {impl_->packet_error(first);}
bool ComparisonCapture::complete() const noexcept {return !impl_->overflow && !impl_->marker_error && !impl_->frame_open && impl_->count>0;}
std::size_t ComparisonCapture::frames() const noexcept {return impl_->count;}
std::size_t ComparisonCapture::reserved_bytes() const noexcept {
    auto result=sizeof(Impl)+impl_->methods.capacity()*sizeof(MethodState)+
        impl_->events.capacity()*sizeof(double)+impl_->costs.capacity()*sizeof(double);
    for(const auto& method:impl_->methods){result+=method.records.capacity()*sizeof(Record)+method.endpoints.capacity()*sizeof(Endpoint)+
        method.specification.outputs.capacity()*sizeof(full_comparison::Output);
        for(const auto& endpoint:method.endpoints)result+=endpoint.pending.capacity()*sizeof(double);}
    return result;
}
QJsonArray ComparisonCapture::streams(const QString& family_filter,const QString& variant_filter) const {
    QJsonArray result;
    for(const auto& method:impl_->methods){
        const auto& specification=method.specification;
        result.append(QJsonObject{{"family",text(specification.family)},{"variant",text(specification.variant)},
            {"declared_status","supported"},{"tempo_supported",specification.tempo_supported},
            {"event_policy",QJsonObject{{"onsets",policy(method,"onsets")},{"beats",policy(method,"beats")}}},
            {"selected",(family_filter.isEmpty() || family_filter==text(specification.family)) && (variant_filter.isEmpty() || variant_filter==text(specification.variant))},
            {"configuration",text(specification.configuration)},{"diagnostics",impl_->diagnostics(method)},{"frames",impl_->records(method)}});
    }
    return result;
}
QJsonArray ComparisonCapture::frame_timings() const {
    QJsonArray result;
    for(std::size_t i=0;i<impl_->count;++i)result.append(QJsonObject{{"epoch",qint64(impl_->methods.front().records[i].observation_stamp.epoch)},
        {"sequence",qint64(i)},{"stage_id","analysis-frame"},{"scope","graph"},{"kind","inclusive"},{"cost_us",impl_->costs[i]}});
    return result;
}
QJsonObject ComparisonCapture::telemetry() const {
    std::vector<double> lag;lag.reserve(impl_->count);
    for(std::size_t i=0;i<impl_->count;++i){const auto& r=impl_->methods.front().records[i];lag.push_back((r.available-r.observed)*1e6);}
    const auto interval=1e6*impl_->profile.hop_samples/impl_->profile.sample_rate;
    const auto costs=std::span(impl_->costs).first(impl_->count);
    return {{"analysis_frames",qint64(impl_->count)},{"event_values",qint64(impl_->used_events)},
        {"bounded_capture_overflow",impl_->overflow},{"frame_cpu_us",comparison_distribution(std::span(impl_->costs).first(impl_->count))},
        {"frame_marker_error",impl_->marker_error},{"source_resets",qint64(impl_->reset_id)},
        {"outside_frame_method_deliveries",qint64(impl_->outside_deliveries)},{"outside_frame_method_errors",qint64(impl_->outside_errors)},
        {"outside_frame_scope","out-of-frame endpoint deliveries excluding the declared ready tempogram; unmatched deliveries are not attributed to source frames"},
        {"availability_vs_observation_us",comparison_distribution(lag)},{"analysis_interval_us",interval},
        {"cpu_exceeds_analysis_interval",qint64(std::count_if(costs.begin(),costs.end(),[&](double value){return value>interval;}))},
        {"gui_delivery_lag_us",QJsonValue::Null},
        {"availability_clock","accepted PCM frontier at synchronous publication or ordered ready-task commit"}};
}
QJsonObject comparison_distribution(std::span<const double> values) {
    if(values.empty())return {{"count",0},{"p50",QJsonValue::Null},{"p95",QJsonValue::Null},{"p99",QJsonValue::Null},{"max",QJsonValue::Null},{"strict_over_15000_us",0}};
    std::vector<double> ordered(values.begin(),values.end());std::sort(ordered.begin(),ordered.end());
    const auto percentile=[&](double fraction){return ordered[std::size_t(std::ceil(fraction*double(ordered.size())))-1];};
    return {{"count",qint64(values.size())},{"p50",percentile(.5)},{"p95",percentile(.95)},{"p99",percentile(.99)},
        {"max",ordered.back()},{"strict_over_15000_us",qint64(std::count_if(values.begin(),values.end(),[](double value){return value>15000.;}))}};
}
