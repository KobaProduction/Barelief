// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_capture.h"
#include <core_app/numeric_snapshot_extent.h>
#include <QHash>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <stdexcept>
#include <chrono>
#include <utility>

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
struct EventRange {std::size_t begin=0,count=0;bool published=false;double available=0;};
struct Record {
    FrameStamp stamp;
    FrameStamp observation_stamp;
    double observed=0,available=0,bpm=0,confidence=0,origin=0,end=0,published=0;
    EventRange onsets,beats;
    unsigned state=0;
    bool has_confidence=false,has_extent=false,has_publication=false;
    rhythm_frontend::SnapshotExtent geometry;
    std::uint64_t reset_id=0;
    std::uint64_t publication_ns=0;
    double publication_available=0;
    std::uint64_t ingress_ticket=0,causal_ticket=0;
    domain::NodeId failing_node=-1;
    Status failure=Status::ok;
    std::size_t failures=0;
    double source_origin=0;
    bool current_publication=false,unobserved_packet_error=false,unpaired_snapshot=false,ready=true,seen=false;
};
struct EndpointContext {
    rhythm_frontend::SnapshotExtent extent;
    FrameStamp stamp;
    double gate=0;
    bool has_extent=false,fresh=false;
};
enum class SnapshotPart { Missing, Available, Unavailable, Error };
struct SnapshotResult {
    FrameStamp stamp;
    rhythm_frontend::SnapshotExtent extent;
    std::size_t begin=0,count=0;
    double scalar=0,frontier=0;
    SnapshotPart result=SnapshotPart::Missing,geometry=SnapshotPart::Missing;
};
struct SnapshotPair {
    // One declared snapshot per endpoint and observation. An unrelated stamp
    // can occupy the other candidate without replacing either half of the pair.
    std::array<SnapshotResult,2> candidates;
    SnapshotPart terminal=SnapshotPart::Missing;
    double frontier=0;
};
struct PacketFailure {
    domain::NodeId node=-1;
    Status status=Status::ok;
    std::size_t count=0;
    void observe(const NumericNodeFailure& event) noexcept {
        if(!count || std::pair{event.node,event.status}<std::pair{node,status}){
            node=event.node;status=event.status;
        }
        ++count;
    }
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
    std::vector<EndpointContext> contexts;
    std::vector<SnapshotPair> snapshots;
};
struct MethodState {
    full_comparison::Method specification;
    std::vector<Endpoint> endpoints;
    std::vector<Record> records;
    std::vector<std::uint64_t> packet_errors;
    Record latest;
    bool seen=false,pending_error=false,pending_unavailable=false;
    bool ready=true;
    bool frame_published=false;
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
QJsonArray event_json(std::span<const double> values,const Record& record,double available,const QString& prefix) {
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
        result.append(QJsonObject{{"event_id",id},{"t_event_s",value},{"t_obs_s",record.observed},{"t_available_s",available}});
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
bool affected(const MethodState& method,const RuntimeContext& context,domain::NodeId node) noexcept {
    return std::any_of(method.endpoints.begin(),method.endpoints.end(),[&](const auto& endpoint){
        const auto& output=endpoint.specification;
        return context.numeric_output_depends_on({output.port.node,output.port.port},node) ||
            context.numeric_output_depends_on({output.snapshot.node,output.snapshot.port},node) ||
            context.numeric_output_depends_on({output.gate.node,output.gate.port},node);
    });
}
bool packet_failed(const MethodState& method,std::uint64_t ticket) noexcept {
    if(!ticket)return false;
    const auto bit=ticket-1;
    return bit/64<method.packet_errors.size() && (method.packet_errors[bit/64] & (UINT64_C(1)<<(bit%64)));
}
std::span<const full_comparison::Method> recording_methods(const full_comparison::Composition& composition,
                                                           std::optional<std::size_t> index) {
    const std::span<const full_comparison::Method> methods=composition.methods;
    if(!index)return methods;
    if(*index>=methods.size())throw std::invalid_argument("Comparison selected capture index is outside the catalog");
    return methods.subspan(*index,1);
}
}

struct ComparisonCapture::Impl {
    rhythm_frontend::Profile profile;
    NumericContract marker_contract;
    std::vector<MethodState> methods;
    std::vector<double> events,costs;
    std::vector<PacketFailure> packet_receipts;
    std::size_t packet_error_words=0;
    std::size_t stored_events=0,used_events=0,count=0;
    std::size_t capture_reserved=0;
    double frontier=0;
    std::uint64_t reset_id=0,outside_deliveries=0,outside_errors=0;
    std::uint64_t marker_ingress=0,marker_causal=0,window_failures=0,packet_failures=0;
    FrameStamp marker;
    double source_origin=0;
    bool overflow=false,marker_error=false,active=false,frame_open=false;
    bool asynchronous=false;
    Impl(const full_comparison::Composition& composition,const PreparedGraph& plan,const rhythm_frontend::Profile& p,
        std::size_t maximum,bool delayed_tempogram,std::size_t maximum_source_events,std::optional<std::size_t> method_index)
        :profile(p),asynchronous(delayed_tempogram) {
        const auto contract=plan.port_contract(composition.frontend.unwindowed_pcm.node,domain::PortDirection::Output,composition.frontend.unwindowed_pcm.port);
        if(!contract || !std::holds_alternative<NumericContract>(*contract))throw std::invalid_argument("Missing comparison analysis marker");
        packet_error_words=maximum_source_events/64+(maximum_source_events%64!=0);
        if(maximum_source_events>maximum_capture_bytes/sizeof(PacketFailure))throw std::invalid_argument("Source error reservation overflow");
        reserve_capture(maximum_source_events*sizeof(PacketFailure));
        marker_contract=std::get<NumericContract>(*contract);allocate(recording_methods(composition,method_index),plan,maximum);
        packet_receipts.resize(maximum_source_events);
    }
    void allocate(std::span<const full_comparison::Method> recorded,const PreparedGraph& plan,std::size_t maximum) {
        const auto method_count=recorded.size();
        if(!maximum || !method_count || maximum>maximum_capture_bytes/method_count/sizeof(Record)/2)
            throw std::invalid_argument("Comparison frame capture exceeds bounded budget");
        reserve_capture(maximum*sizeof(double));methods.reserve(method_count);costs.resize(maximum);
        const auto event_count=std::min(maximum*method_count*32,maximum_capture_bytes/sizeof(double)/2);
        reserve_capture(event_count*sizeof(double));events.resize(event_count);
        for(const auto& method:recorded)prepare_method(method,plan,maximum);
    }
    void reserve_capture(std::size_t bytes) {
        if(bytes>maximum_capture_bytes-capture_reserved)throw std::invalid_argument("Comparison capture exceeds bounded prepared storage");
        capture_reserved+=bytes;
    }
    void reserve_method(const full_comparison::Method& method,std::size_t maximum) {
        reserve_capture(maximum*sizeof(Record)+packet_error_words*sizeof(std::uint64_t));
        if(asynchronous){
            if(method.outputs.size()>maximum_capture_bytes/maximum/sizeof(EndpointContext))throw std::invalid_argument("Comparison context reservation overflow");
            reserve_capture(method.outputs.size()*maximum*sizeof(EndpointContext));
        }
    }
    void prepare_method(const full_comparison::Method& method,const PreparedGraph& plan,std::size_t maximum) {
        reserve_method(method,maximum);
        MethodState state;state.specification=method;state.records.resize(maximum);
        state.packet_errors.resize(packet_error_words);
        prepare_endpoints(state,plan,maximum);
        methods.push_back(std::move(state));
    }
    void prepare_endpoints(MethodState& state,const PreparedGraph& plan,std::size_t maximum) {
        const auto& method=state.specification;
        state.endpoints.reserve(method.outputs.size());
        for(const auto& output:method.outputs){
            auto endpoint=prepare_endpoint(output,plan);reserve_capture(endpoint.pending.capacity()*sizeof(double));
            if(asynchronous)prepare_endpoint_contexts(endpoint,maximum);
            state.endpoints.push_back(std::move(endpoint));
        }
        if(std::all_of(method.outputs.begin(),method.outputs.end(),[](const auto& output){return output.semantic=="diagnostic";}) && !state.endpoints.empty())
            state.endpoints.front().authoritative=true;
    }
    void prepare_endpoint_contexts(Endpoint& endpoint,std::size_t maximum) {
        endpoint.contexts.resize(maximum);
        if(endpoint.specification.snapshot.node<0 || !(event_output(endpoint) || scalar_output(endpoint)))return;
        reserve_capture(maximum*sizeof(SnapshotPair));
        endpoint.snapshots.resize(maximum);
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
    void begin(const FrameStamp& next,std::uint64_t ingress,std::uint64_t causal) noexcept {
        if(frame_open)marker_error=true;
        const auto gap=active && !continuous(next);
        if(!active || !same_source(next,marker) || next.discontinuity || gap)reset_source(next);
        // Late callbacks can have updated the immediately preceding row since
        // finish_frame(). Event ranges belong only to their authored row.
        for(auto& method:methods)reset_frame(method);
        marker=next;marker.stream_id={};active=true;frame_open=true;
        marker_ingress=ingress;marker_causal=causal;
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
        method.latest.origin=std::max({0.,method.latest.source_origin,endpoint.extent.origin_seconds});
        method.latest.end=std::min(frontier,endpoint.extent.frame_grid_end_seconds);
        method.latest.has_extent=method.latest.origin<=method.latest.end;return method.latest.has_extent;
    }
    static void published(MethodState& method,const Endpoint& endpoint) noexcept {
        method.seen=true;method.latest.published=method.latest.observed;method.latest.stamp=endpoint.pending_stamp;method.latest.has_publication=true;
        method.frame_published=true;
        method.latest.publication_available=method.latest.available;
        method.latest.publication_ns=std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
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
        range={stored_events,0,true,method.latest.available};
        published(method,endpoint);
        if(endpoint.specification.gate.node>=0 && endpoint.gate<=0)return;
        for(std::size_t row=0;row<endpoint.pending_count;++row)append_event(method,endpoint,row,range);
    }
    std::optional<double> retained_event(const MethodState& method,const Endpoint& endpoint,std::size_t row,double raw) const noexcept {
        const auto event=event_seconds(endpoint,raw,row,method.latest,profile);
        if(!accepted(method.latest,event) || (endpoint.specification.policy=="incremental" && event<=endpoint.last_event))return {};
        return event;
    }
    void store_event(Endpoint& endpoint,EventRange& range,std::size_t position,double event) noexcept {
        events[position]=event;++used_events;++range.count;endpoint.last_event=event;
    }
    void append_event(MethodState& method,Endpoint& endpoint,std::size_t row,EventRange& range) noexcept {
        const auto event=retained_event(method,endpoint,row,endpoint.pending[row]);
        if(!event)return;
        if(stored_events==events.size()){overflow=true;return;}
        store_event(endpoint,range,stored_events++,*event);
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
        if(!scalar_output(endpoint))return;
        double value=0;const auto requested=endpoint.specification.scalar_index;
        const auto index=requested==-2 && view.actual[0]?view.actual[0]-1:std::size_t(std::max(0,requested));
        if(view.actual[0] && !number(view,index,value)){method.pending_error=true;return;}
        endpoint.scalar_value=value;endpoint.pending_scalar=true;
    }
    void apply_scalar(MethodState& method,Endpoint& endpoint) noexcept {
        if(!endpoint.pending_scalar)return;
        endpoint.pending_scalar=false;
        if(!snapshot_valid(method,endpoint))return;
        apply_scalar_value(method,endpoint,endpoint.scalar_value);
    }
    static void apply_scalar_value(MethodState& method,const Endpoint& endpoint,double value) noexcept {
        published(method,endpoint);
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
        if(!asynchronous)method.latest.observed=seconds(event.frame.stamp,marker_contract);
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
        if(asynchronous){observe_async(event,observation);return;}
        for(auto& method:methods)for(auto& endpoint:method.endpoints){
            if(!same(endpoint.specification.port,event))continue;
            ++outside_deliveries;
            if(event.status!=Status::ok && event.status!=Status::unavailable)++outside_errors;
        }
    }
    std::optional<std::size_t> observation_index(const FrameStamp& stamp) const noexcept {
        if(methods.empty())return {};
        const auto& records=methods.front().records;
        for(std::size_t i=count;i>0;--i){
            const auto& source=records[i-1].observation_stamp;
            if(same_source(source,stamp) && source.graph_revision==stamp.graph_revision &&
               source.source_sequence==stamp.source_sequence && source.timestamp_ticks==stamp.timestamp_ticks)return i-1;
        }
        return {};
    }
    std::optional<std::size_t> causal_observation(std::uint64_t ticket) const noexcept {
        if(!ticket)return {};
        const auto& records=methods.front().records;
        for(std::size_t i=count;i>0;--i)if(records[i-1].causal_ticket==ticket)return i-1;
        return {};
    }
    void observe_async(const NumericPortFrameView& event,std::optional<std::size_t> observation) noexcept {
        if(!observation || *observation>=count){observe_unmatched(event);return;}
        for(auto& method:methods)observe_async_method(method,event,*observation);
    }
    void observe_unmatched(const NumericPortFrameView& event) noexcept {
        for(auto& method:methods)for(auto& endpoint:method.endpoints){
            if(!same(endpoint.specification.port,event))continue;
            if(!count && event.status==Status::unavailable && !event.frame.stamp.available){
                ++endpoint.unavailable;continue;
            }
            ++outside_deliveries;
            if(event.status!=Status::ok && event.status!=Status::unavailable)++outside_errors;
        }
    }
    static void unobserved_source_error(Record& record) noexcept {
        if(record.current_publication || record.state==3)return;
        record.state=0;record.bpm=0;record.has_confidence=false;record.onsets={};record.beats={};record.unobserved_packet_error=true;
    }
    void observe_failure(const NumericNodeFailure& event,const RuntimeContext& context) noexcept {
        const auto row=causal_observation(event.causal_ticket);
        if(row && methods.front().records[*row].ingress_ticket==event.ingress_ticket){
            observe_window_failure(event,context,*row);
            return;
        }
        observe_packet_failure(event,context);
    }
    void observe_window_failure(const NumericNodeFailure& event,const RuntimeContext& context,std::size_t row) noexcept {
        ++window_failures;
        for(auto& method:methods)if(affected(method,context,event.node))mark_frame_failure(method.records[row],event);
    }
    void observe_packet_failure(const NumericNodeFailure& event,const RuntimeContext& context) noexcept {
        ++packet_failures;
        if(!event.ingress_ticket || event.ingress_ticket>packet_receipts.size()){overflow=true;return;}
        const auto bit=event.ingress_ticket-1;
        packet_receipts[bit].observe(event);
        for(auto& method:methods)if(affected(method,context,event.node))method.packet_errors[bit/64]|=UINT64_C(1)<<(bit%64);
    }
    void mark_frame_failure(Record& record,const NumericNodeFailure& event) const noexcept {
        if(!record.failures || std::pair{event.node,event.status}<std::pair{record.failing_node,record.failure}){
            record.failing_node=event.node;record.failure=event.status;
        }
        ++record.failures;
        record.available=std::max(record.available,frontier);
        record.state=3;record.bpm=0;clear_failed_record(record);
    }
    void observe_async_method(MethodState& method,const NumericPortFrameView& event,std::size_t index) noexcept {
        if(!observes(method,event))return;
        auto& record=method.records[index];
        const auto saved=method.latest;
        const auto saved_ready=method.ready,saved_seen=method.seen;
        method.ready=record.ready;method.seen=record.seen;
        method.latest=record;
        apply_async_observation(method,event,index,record);
        method.latest=index+1==count?record:saved;
        if(index+1!=count){method.ready=saved_ready;method.seen=saved_seen;}
    }
    static bool observes(const MethodState& method,const NumericPortFrameView& event) noexcept {
        return std::any_of(method.endpoints.begin(),method.endpoints.end(),[&](const auto& endpoint){
            return same(endpoint.specification.port,event) || same(endpoint.specification.snapshot,event) || same(endpoint.specification.gate,event);
        });
    }
    void apply_async_observation(MethodState& method,const NumericPortFrameView& event,std::size_t index,Record& record) noexcept {
        reset_pending(method);
        for(auto& endpoint:method.endpoints)observe_async_endpoint(method,endpoint,event,index);
        finish_async_record(method,record);
    }
    static void load_context(Endpoint& endpoint,std::size_t index) noexcept {
        const auto& context=endpoint.contexts[index];
        endpoint.extent=context.extent;endpoint.extent_stamp=context.stamp;endpoint.gate=context.gate;
        endpoint.has_extent=context.has_extent;endpoint.extent_fresh=context.fresh;
    }
    void observe_async_endpoint(MethodState& method,Endpoint& endpoint,const NumericPortFrameView& event,std::size_t index) noexcept {
        load_context(endpoint,index);gate(endpoint,event);
        if(!endpoint.snapshots.empty())observe_snapshot(method,endpoint,event,endpoint.snapshots[index]);
        else if(same(endpoint.specification.port,event)){
            publication(method,endpoint,event);append_events(method,endpoint);apply_scalar(method,endpoint);
        }
        endpoint.contexts[index]={endpoint.extent,endpoint.extent_stamp,endpoint.gate,endpoint.has_extent,endpoint.extent_fresh};
    }
    SnapshotResult* snapshot_candidate(SnapshotPair& pair,const FrameStamp& stamp) noexcept {
        SnapshotResult* empty=nullptr;
        for(auto& candidate:pair.candidates){
            const bool unused=candidate.result==SnapshotPart::Missing && candidate.geometry==SnapshotPart::Missing;
            if(!unused && paired_publication(candidate.stamp,stamp))return &candidate;
            if(unused && !empty)empty=&candidate;
        }
        if(empty){empty->stamp=stamp;empty->stamp.stream_id={};}
        return empty;
    }
    static SnapshotPart snapshot_status(const NumericPortFrameView& event) noexcept {
        if(event.status!=Status::ok && event.status!=Status::unavailable)return SnapshotPart::Error;
        if(event.status==Status::unavailable || !event.frame.stamp.available)return SnapshotPart::Unavailable;
        return SnapshotPart::Available;
    }
    void observe_snapshot(MethodState& method,Endpoint& endpoint,const NumericPortFrameView& event,SnapshotPair& pair) noexcept {
        if(pair.terminal!=SnapshotPart::Missing)return;
        const auto matched_result=same(endpoint.specification.port,event),matched_geometry=same(endpoint.specification.snapshot,event);
        if(!matched_result && !matched_geometry)return;
        const auto& stamp=event.frame.stamp;
        const auto& source=method.latest.observation_stamp;
        if(!same_source(source,stamp) || source.graph_revision!=stamp.graph_revision)return;
        auto* candidate=snapshot_candidate(pair,stamp);
        if(!candidate){overflow=true;return;}
        retain_snapshot_parts(endpoint,event,*candidate,matched_result,matched_geometry);
        resolve_snapshot(method,endpoint,pair,*candidate);
    }
    void retain_snapshot_parts(Endpoint& endpoint,const NumericPortFrameView& event,SnapshotResult& candidate,
                               bool matched_result,bool matched_geometry) noexcept {
        if(matched_result && candidate.result==SnapshotPart::Missing)retain_snapshot_result(endpoint,event,candidate);
        if(matched_geometry && candidate.geometry==SnapshotPart::Missing)retain_snapshot_geometry(event,candidate);
    }
    static bool event_output(const Endpoint& endpoint) noexcept {
        return endpoint.specification.semantic=="onsets" || endpoint.specification.semantic=="beats";
    }
    static bool scalar_output(const Endpoint& endpoint) noexcept {
        const auto& type=endpoint.specification.semantic;
        return type=="bpm" || type=="confidence" || type=="readiness";
    }
    void retain_snapshot_result(Endpoint& endpoint,const NumericPortFrameView& event,SnapshotResult& snapshot) noexcept {
        // The pairing key does not include signal time. Geometry can carry a
        // different timestamp, so publication always uses the result's stamp.
        snapshot.stamp=event.frame.stamp;snapshot.stamp.stream_id={};
        snapshot.frontier=frontier;
        snapshot.result=snapshot_status(event);
        if(snapshot.result!=SnapshotPart::Available){
            ++endpoint.unavailable;
            if(snapshot.result==SnapshotPart::Error)++endpoint.errors;
            return;
        }
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        if(!view || !retain_snapshot_payload(endpoint,*view,snapshot)){snapshot.result=SnapshotPart::Error;return;}
        diagnostic(endpoint,*view);
    }
    bool retain_snapshot_payload(const Endpoint& endpoint,const NumericView& view,SnapshotResult& snapshot) noexcept {
        if(!event_output(endpoint)){
            const auto requested=endpoint.specification.scalar_index;
            const auto index=requested==-2 && view.actual[0]?view.actual[0]-1:std::size_t(std::max(0,requested));
            return !view.actual[0] || number(view,index,snapshot.scalar);
        }
        return retain_snapshot_events(endpoint,view,snapshot);
    }
    bool retain_snapshot_events(const Endpoint& endpoint,const NumericView& view,SnapshotResult& snapshot) noexcept {
        if(view.actual[0]>endpoint.pending.size() || view.actual[0]>events.size()-stored_events){overflow=true;return false;}
        snapshot.begin=stored_events;snapshot.count=view.actual[0];
        // The borrowed port view expires on return. Retain raw values in the
        // final export arena, then compact this range in place when paired.
        for(std::size_t row=0;row<snapshot.count;++row)
            if(!number(view,row,events[snapshot.begin+row]))return false;
        stored_events+=snapshot.count;
        return true;
    }
    void retain_snapshot_geometry(const NumericPortFrameView& event,SnapshotResult& snapshot) const noexcept {
        snapshot.geometry=snapshot_status(event);
        if(snapshot.geometry!=SnapshotPart::Available)return;
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        if(!view || !snapshot_extent(*view,snapshot.extent))snapshot.geometry=SnapshotPart::Error;
    }
    void resolve_snapshot(MethodState& method,Endpoint& endpoint,SnapshotPair& pair,const SnapshotResult& snapshot) noexcept {
        if(snapshot.result==SnapshotPart::Missing || snapshot.geometry==SnapshotPart::Missing)return;
        pair.terminal=snapshot.result==SnapshotPart::Available?snapshot.geometry:snapshot.result;
        pair.frontier=snapshot.result==SnapshotPart::Available?frontier:snapshot.frontier;
        if(pair.terminal==SnapshotPart::Available)publish_snapshot(method,endpoint,pair,snapshot);
    }
    void publish_snapshot(MethodState& method,Endpoint& endpoint,SnapshotPair& pair,const SnapshotResult& snapshot) noexcept {
        endpoint.pending_stamp=snapshot.stamp;endpoint.extent=snapshot.extent;endpoint.has_extent=true;
        method.latest.available=frontier;
        if(!geometry(method,endpoint)){pair.terminal=SnapshotPart::Error;return;}
        if(event_output(endpoint)){publish_snapshot_events(method,endpoint,snapshot);return;}
        apply_scalar_value(method,endpoint,snapshot.scalar);
    }
    void publish_snapshot_events(MethodState& method,Endpoint& endpoint,const SnapshotResult& snapshot) noexcept {
        auto& range=endpoint.specification.semantic=="onsets"?method.latest.onsets:method.latest.beats;
        range={snapshot.begin,0,true,method.latest.available};
        published(method,endpoint);
        if(endpoint.specification.gate.node>=0 && endpoint.gate<=0)return;
        for(std::size_t row=0;row<snapshot.count;++row)
            if(const auto event=retained_event(method,endpoint,row,events[snapshot.begin+row]))
                store_event(endpoint,range,snapshot.begin+range.count,*event);
    }
    static bool unpaired_payload(const SnapshotResult& candidate) noexcept {
        return candidate.result==SnapshotPart::Available && (candidate.count || candidate.scalar!=0);
    }
    static bool snapshot_orphan(const SnapshotPair& pair) noexcept {
        if(pair.terminal!=SnapshotPart::Missing)return false;
        return std::any_of(pair.candidates.begin(),pair.candidates.end(),unpaired_payload);
    }
    bool has_snapshot_orphan() const noexcept {
        for(const auto& method:methods)for(const auto& endpoint:method.endpoints)
            for(const auto& pair:std::span(endpoint.snapshots).first(std::min(count,endpoint.snapshots.size())))
                if(snapshot_orphan(pair))return true;
        return false;
    }
    QJsonObject snapshot_coverage(const Endpoint& endpoint) const {
        std::array<std::size_t,4> geometry_only{};
        std::size_t unpaired_empty=0,unpaired_result=0;
        for(const auto& pair:std::span(endpoint.snapshots).first(count)){
            if(pair.terminal!=SnapshotPart::Missing)continue;
            unpaired_result+=snapshot_orphan(pair);
            for(const auto& candidate:pair.candidates){
                if(candidate.result==SnapshotPart::Missing)++geometry_only[std::size_t(candidate.geometry)];
                unpaired_empty+=candidate.result==SnapshotPart::Available && !candidate.count && candidate.scalar==0;
            }
        }
        const auto available=geometry_only[std::size_t(SnapshotPart::Available)];
        const auto unavailable=geometry_only[std::size_t(SnapshotPart::Unavailable)];
        const auto errors=geometry_only[std::size_t(SnapshotPart::Error)];
        return {{"unpaired_geometry",qint64(available+unavailable+errors)},
            {"unpaired_geometry_unavailable",qint64(unavailable)},{"unpaired_geometry_errors",qint64(errors)},
            {"unpaired_empty_or_zero_results",qint64(unpaired_empty)},
            {"unresolved_nonempty_results",qint64(unpaired_result)}};
    }
    static void note_snapshot_status(const SnapshotPair& pair,SnapshotPart& status,double& available) noexcept {
        if(pair.terminal!=SnapshotPart::Missing){
            status=std::max(status,pair.terminal);
            if(pair.terminal!=SnapshotPart::Available)available=std::max(available,pair.frontier);
            return;
        }
        for(const auto& candidate:pair.candidates){
            if(candidate.result>=SnapshotPart::Unavailable)status=std::max(status,candidate.result);
            if(candidate.result>=SnapshotPart::Unavailable || unpaired_payload(candidate))available=std::max(available,candidate.frontier);
        }
    }
    static void annotate_snapshot_status(const MethodState& method,std::size_t index,Record& record) noexcept {
        SnapshotPart status=SnapshotPart::Missing;
        for(const auto& endpoint:method.endpoints){
            if(endpoint.snapshots.empty())continue;
            const auto& pair=endpoint.snapshots[index];
            note_snapshot_status(pair,status,record.available);
            record.unpaired_snapshot|=snapshot_orphan(pair);
        }
        if(status==SnapshotPart::Error)record.state=3;
        if(record.state!=3 && (record.unpaired_snapshot || status==SnapshotPart::Unavailable))record.state=0;
        clear_failed_record(record);
    }
    void finish_async_record(MethodState& method,Record& record) noexcept {
        const auto published_now=method.frame_published;
        auto updated=method.latest;
        updated.ready=method.ready;updated.seen=method.seen;
        updated.state=record.state==3?3:record.state==0?0:state(method);
        updated.current_publication=record.current_publication || published_now;
        if(published_now)updated.published=record.observed;
        clear_failed_record(updated);record=std::move(updated);reset_pending(method);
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
        record.ready=method.ready;record.seen=method.seen;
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
        record.ingress_ticket=marker_ingress;record.causal_ticket=marker_causal;
        record.failing_node=-1;record.failure=Status::ok;record.failures=0;
    }
    void finish_endpoints(MethodState& method) noexcept {
        for(auto& endpoint:method.endpoints){append_events(method,endpoint);apply_scalar(method,endpoint);endpoint.extent_fresh=false;}
    }
    static void reset_frame(MethodState& method) noexcept {
        method.latest.onsets={};method.latest.beats={};reset_pending(method);
    }
    static void reset_pending(MethodState& method) noexcept {
        method.pending_error=false;method.pending_unavailable=false;method.frame_published=false;
    }
    void finish(const FrameStamp& stamp,std::uint64_t duration) noexcept {
        if(!frame_open || !same_source(marker,stamp) || marker.timestamp_ticks!=stamp.timestamp_ticks){marker_error=true;return;}
        frame_open=false;
        if(count==costs.size()){overflow=true;return;}
        const auto observed=seconds(stamp,marker_contract);
        for(auto& method:methods)finish_method(method,stamp,observed);
        costs[count++]=double(duration)/1000.;
    }
    QJsonObject record_json(const MethodState& method,const Record& record,std::size_t sequence,double observation_ready) const {
        const auto publication=record.has_publication?QJsonValue(lineage(record.stamp)):QJsonValue::Null;
        QJsonObject result{{"epoch",qint64(record.observation_stamp.epoch)},{"sequence",qint64(sequence)},
            {"t_obs_s",record.observed},{"t_available_s",record.available},{"status",status(record.state)},
            {"bpm",record.state==2 && record.bpm>0?QJsonValue(record.bpm):QJsonValue::Null},{"lineage",publication},
            {"observation_lineage",lineage(record.observation_stamp)},{"publication_lineage",publication},
            {"source_reset_id",qint64(record.reset_id)},{"source_origin_s",record.source_origin},
            {"published_this_frame",record.current_publication},
            {"t_observation_ready_s",observation_ready},
            {"t_publication_available_s",record.has_publication?QJsonValue(record.publication_available):QJsonValue::Null},
            {"commit_observed_monotonic_nanoseconds",record.has_publication?QJsonValue(QString::number(qulonglong(record.publication_ns))):QJsonValue::Null},
            {"last_publication_s",record.has_publication?QJsonValue(record.published):QJsonValue::Null},
            {"publication_age_s",record.has_publication?QJsonValue(std::max(0.,record.observed-record.published)):QJsonValue::Null}};
        append_record_failure(result,record);
        if(record.has_confidence)result.insert("confidence",QJsonObject{{"value",record.confidence},{"meaning",text(method.specification.confidence_meaning)}});
        append_event_json(result,method,record);return result;
    }
    static void append_record_failure(QJsonObject& result,const Record& record) {
        if(record.state==3)result.insert("reason","numeric publication error");
        if(record.unpaired_snapshot && record.state!=3)result.insert("reason","snapshot result has no matching geometry");
        if(record.failures){
            result.insert("reason","causal node execution error");
            result.insert("execution_error",QJsonObject{{"node",record.failing_node},{"status",int(record.failure)},
                {"count",qint64(record.failures)},
                {"ingress_ticket",QString::number(qulonglong(record.ingress_ticket))},{"causal_ticket",QString::number(qulonglong(record.causal_ticket))}});
        }
        if(record.unobserved_packet_error){
            result.insert("reason","not observed in packet containing a downstream execution error; exact failing frame is not inferred");
            result.insert("failed_ingress_ticket",QString::number(qulonglong(record.ingress_ticket)));
        }
    }
    void append_event_json(QJsonObject& result,const MethodState& method,const Record& record) const {
        const auto prefix=text(method.specification.family)+"/"+text(method.specification.variant)+"/";
        if(record.has_extent)result.insert("snapshot_extent_s",QJsonArray{record.origin,record.end});
        if(record.has_extent)result.insert("snapshot_geometry",QJsonObject{{"history_origin_s",record.geometry.origin_seconds},
            {"frame_grid_end_s",record.geometry.frame_grid_end_seconds},{"processed_until_s",record.geometry.processed_until_seconds},
            {"frames",qint64(record.geometry.frames)}});
        if(record.onsets.published)result.insert("onsets",event_json(std::span(events).subspan(record.onsets.begin,record.onsets.count),record,record.onsets.available,prefix+"onsets/"));
        if(record.beats.published)result.insert("beats",event_json(std::span(events).subspan(record.beats.begin,record.beats.count),record,record.beats.available,prefix+"beats/"));
    }
    QJsonArray diagnostics(const MethodState& method) const {
        QJsonArray result;
        for(const auto& endpoint:method.endpoints){
            QJsonArray values;
            for(std::size_t i=0;i<endpoint.diagnostic_count;++i)
                values.append(std::isfinite(endpoint.diagnostic[i])?QJsonValue(endpoint.diagnostic[i]):QJsonValue::Null);
            const auto& output=endpoint.specification;
            QJsonObject report{{"key",text(output.key)},{"node",output.port.node},{"port",output.port.port},
                {"semantic",text(output.semantic)},{"time_basis",text(output.time_basis)},{"unit",text(output.unit)},
                {"publications",qint64(endpoint.publications)},{"unavailable",qint64(endpoint.unavailable)},
                {"errors",qint64(endpoint.errors)},{"latest_first_16_values",values}};
            if(!endpoint.snapshots.empty())report.insert("snapshot_coverage",snapshot_coverage(endpoint));
            result.append(report);
        }
        return result;
    }
    QJsonArray records(const MethodState& method) const {
        QJsonArray result;
        Record previous;
        double stream_frontier=0;
        std::uint64_t stream_epoch=0;
        for(std::size_t i=0;i<count;++i){
            auto record=method.records[i];
            if(packet_failed(method,record.ingress_ticket))unobserved_source_error(record);
            const auto observation_ready=record.available;
            if(asynchronous)resolve_delayed_record(method,i,record,previous);
            advance_stream_frontier(record,stream_epoch,stream_frontier);
            result.append(record_json(method,record,i,observation_ready));
        }
        return result;
    }
    static void resolve_delayed_record(const MethodState& method,std::size_t index,Record& record,Record& previous) noexcept {
        annotate_snapshot_status(method,index,record);
        restore_delayed_publication(record,previous);
    }
    static void advance_stream_frontier(Record& record,std::uint64_t& epoch,double& frontier) noexcept {
        if(epoch!=record.observation_stamp.epoch){frontier=0;epoch=record.observation_stamp.epoch;}
        record.available=frontier=std::max(frontier,record.available);
    }
    QJsonObject packet_failure(std::uint64_t ticket) const {
        if(!ticket || ticket>packet_receipts.size())return {};
        const auto& receipt=packet_receipts[ticket-1];
        if(!receipt.count)return {};
        QJsonArray affected_methods;
        for(const auto& method:methods)if(packet_failed(method,ticket))
            affected_methods.append(QJsonObject{{"family",text(method.specification.family)},{"variant",text(method.specification.variant)}});
        return {{"ingress_ticket",QString::number(qulonglong(ticket))},{"node",receipt.node},{"status",int(receipt.status)},
            {"count",qint64(receipt.count)},{"affected_methods",affected_methods}};
    }
    static void restore_delayed_publication(Record& record,Record& previous) noexcept {
        if(record.current_publication && record.state!=3){previous=record;return;}
        if(record.state==0 || record.state==3)return;
        if(!previous.has_publication || previous.reset_id!=record.reset_id)return;
        inherit_delayed_publication(record,previous);
        record.available=std::max(record.available,previous.available);
        record.state=previous.state;
    }
    static void inherit_delayed_publication(Record& record,const Record& previous) noexcept {
        record.has_publication=true;
        record.published=previous.published;
        record.stamp=previous.stamp;
        record.publication_ns=previous.publication_ns;
        record.publication_available=previous.publication_available;
        record.bpm=previous.bpm;record.confidence=previous.confidence;record.has_confidence=previous.has_confidence;
        record.ready=previous.ready;record.seen=previous.seen;
        record.has_extent=previous.has_extent;record.origin=previous.origin;record.end=previous.end;record.geometry=previous.geometry;
    }
};

ComparisonCapture::ComparisonCapture(const full_comparison::Composition& composition,const PreparedGraph& plan,
    const rhythm_frontend::Profile& profile,std::size_t maximum,bool delayed_tempogram,std::size_t maximum_source_events,
    std::optional<std::size_t> method_index)
    :impl_(std::make_unique<Impl>(composition,plan,profile,maximum,delayed_tempogram,maximum_source_events,method_index)) {}
ComparisonCapture::~ComparisonCapture()=default;
void ComparisonCapture::set_frontier(double seconds) noexcept {impl_->frontier=seconds;}
void ComparisonCapture::begin_frame(const FrameStamp& stamp,std::uint64_t ingress,std::uint64_t causal) noexcept {impl_->begin(stamp,ingress,causal);}
std::optional<std::size_t> ComparisonCapture::current_frame() const noexcept {
    return impl_->frame_open?std::optional{impl_->count}:std::nullopt;
}
std::optional<std::size_t> ComparisonCapture::observation(const FrameStamp& stamp) const noexcept {
    return impl_->observation_index(stamp);
}
std::optional<std::size_t> ComparisonCapture::observation(std::uint64_t ticket) const noexcept {return impl_->causal_observation(ticket);}
void ComparisonCapture::observe(const NumericPortFrameView& event,std::optional<std::size_t> delayed_observation) noexcept {
    impl_->observe(event,delayed_observation);
}
void ComparisonCapture::observe_publication(const NumericPortFrameView& event,const domain::PortIdentity& frame_marker,
    const RuntimeContext& context) noexcept {
    if(event.direction==domain::PortDirection::Output && event.identity==frame_marker &&
        event.status==Status::ok && event.frame.stamp.available){
        const auto ingress=context.numeric_publication_ingress(event.publication);
        begin_frame(event.frame.stamp,ingress,event.causal_ticket);
        finish_frame(event.frame.stamp,0);
    }
    observe(event,observation(event.causal_ticket));
}
void ComparisonCapture::finish_frame(const FrameStamp& stamp,std::uint64_t elapsed) noexcept {impl_->finish(stamp,elapsed);}
void ComparisonCapture::add_kernel_time(const FrameStamp& stamp,std::uint64_t elapsed) noexcept {
    if(const auto index=impl_->observation_index(stamp))impl_->costs[*index]+=double(elapsed)/1000.;
}
void ComparisonCapture::observe_failure(const NumericNodeFailure& event,const RuntimeContext& context) noexcept {impl_->observe_failure(event,context);}
bool ComparisonCapture::complete() const noexcept {
    return !impl_->overflow && !impl_->marker_error && !impl_->frame_open && impl_->count>0 && !impl_->has_snapshot_orphan();
}
std::size_t ComparisonCapture::frames() const noexcept {return impl_->count;}
std::size_t ComparisonCapture::reserved_bytes() const noexcept {
    auto result=sizeof(Impl)+impl_->methods.capacity()*sizeof(MethodState)+
        impl_->events.capacity()*sizeof(double)+impl_->costs.capacity()*sizeof(double)+impl_->packet_receipts.capacity()*sizeof(PacketFailure);
    for(const auto& method:impl_->methods){result+=method.records.capacity()*sizeof(Record)+method.endpoints.capacity()*sizeof(Endpoint)+
        method.specification.outputs.capacity()*sizeof(full_comparison::Output)+method.packet_errors.capacity()*sizeof(std::uint64_t);
        for(const auto& endpoint:method.endpoints)result+=endpoint.pending.capacity()*sizeof(double)+endpoint.contexts.capacity()*sizeof(EndpointContext)+
            endpoint.snapshots.capacity()*sizeof(SnapshotPair);}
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
QJsonObject ComparisonCapture::packet_failure(std::uint64_t ticket) const {return impl_->packet_failure(ticket);}
QJsonArray ComparisonCapture::frame_timings() const {
    QJsonArray result;
    for(std::size_t i=0;i<impl_->count;++i)result.append(QJsonObject{{"epoch",qint64(impl_->methods.front().records[i].observation_stamp.epoch)},
        {"sequence",qint64(i)},{"stage_id","analysis-frame"},{"scope","graph"},{"kind",impl_->asynchronous?"kernel_elapsed_sum":"inclusive"},{"cost_us",impl_->costs[i]}});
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
        {"analysis_window_execution_failures",qint64(impl_->window_failures)},{"packet_execution_failures",qint64(impl_->packet_failures)},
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
