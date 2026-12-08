// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include <desktop/compute_workers.h>
#include <graph_core/graph_lifecycle.h>
#include <atomic>
#include "comparison_capture.h"
#include "comparison_input.h"
#include "comparison_run.h"
#include "research_profile.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <source_location>
#include <stdexcept>
#include <new>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

namespace {
using namespace signal_contracts;using namespace dataflow_runtime;using namespace domain;
std::atomic_size_t allocations=0;
void check(bool value,const char* message,std::source_location where=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL FullComparison %u: %s\n",where.line(),message);std::exit(1);}
}
struct PublicationDigest {
    std::array<std::uint64_t,7> checkpoints{};
    std::uint64_t sequence=0,source_sequence=0,causal_sequence=0,causal_source_sequence=0;
    std::int64_t tick=0,causal_tick=0;
    unsigned status=0;
    bool operator==(const PublicationDigest&) const = default;
};
struct Observed {
    PortIdentity port;
    std::uint64_t hash=1469598103934665603ULL,count=0,available=0,lineage=1469598103934665603ULL,history_hash=1469598103934665603ULL,history_count=0,mature_nonzero=0;
    bool causal=false,trace_history=false;
    std::uint64_t history_rows=0;
    std::int64_t mature_after=0;
    std::vector<PublicationDigest> publications{},history{};
};
PublicationDigest& receipt(std::vector<PublicationDigest>& records,std::uint64_t ordinal,PublicationDigest& scratch) noexcept {
    return ordinal<records.size()?records[ordinal]:scratch;
}
void record_stamp(PublicationDigest& result,const NumericPortFrameView& event) noexcept {
    const auto& stamp=event.frame.stamp;const auto& causal=event.causal_frame;
    result.sequence=stamp.sequence;result.source_sequence=stamp.source_sequence;result.tick=stamp.timestamp_ticks;
    result.causal_sequence=causal.sequence;result.causal_source_sequence=causal.source_sequence;result.causal_tick=causal.timestamp_ticks;
    result.status=unsigned(event.status);
}
void mix(std::uint64_t& hash,std::uint64_t value) {hash=(hash^value)*1099511628211ULL;}
void hash_text(std::uint64_t& hash,std::string_view text){mix(hash,text.size());for(const auto value:text)mix(hash,std::uint8_t(value));}
void hash_ratio(std::uint64_t& hash,Ratio value){mix(hash,std::uint64_t(value.numerator));mix(hash,value.denominator);}
void hash_shape(std::uint64_t& hash,const ShapeContract& shape){
    mix(hash,unsigned(shape.rank));
    for(std::size_t axis=0;axis<2;++axis){mix(hash,unsigned(shape.axes[axis]));mix(hash,shape.extents[axis].minimum);mix(hash,shape.extents[axis].maximum);}
}
void hash_representation(std::uint64_t& hash,const RepresentationContract& value){
    for(const auto field:{unsigned(value.encoding),unsigned(value.valid_bits),unsigned(value.placement),unsigned(value.layout),unsigned(value.normalization)})mix(hash,field);
    mix(hash,value.alignment);
}
void contract_hash(std::uint64_t& hash,const NumericContract& value){
    for(const auto field:{unsigned(value.dtype),unsigned(value.semantic),unsigned(value.history_element),unsigned(value.quantity),unsigned(value.unit)})mix(hash,field);
    hash_shape(hash,value.shape);hash_representation(hash,value.representation);
    mix(hash,value.channel_order.size());for(const auto channel:value.channel_order)mix(hash,channel);
    for(const auto& axis:value.coordinates){mix(hash,unsigned(axis.mode));mix(hash,unsigned(axis.unit));hash_ratio(hash,axis.origin);hash_ratio(hash,axis.step);}
    hash_text(hash,value.clock.domain);hash_ratio(hash,value.clock.tick_seconds);mix(hash,value.clock.sample_rate);
}
void layout_hash(std::uint64_t& hash,const NumericView& view) {
    mix(hash,view.actual[0]);mix(hash,view.actual[1]);
    mix(hash,view.planes.size());for(const auto& plane:view.planes){mix(hash,plane.offset);mix(hash,plane.stride_bytes[0]);mix(hash,plane.stride_bytes[1]);}
    mix(hash,view.ring.capacity);mix(hash,view.ring.oldest);mix(hash,view.semantic_silence);
    mix(hash,view.ring.silence_mask.size());for(const auto byte:view.ring.silence_mask)mix(hash,std::to_integer<unsigned char>(byte));
    for(const auto axis:view.coordinates.axes){mix(hash,axis.size());for(const auto byte:axis)mix(hash,std::to_integer<unsigned char>(byte));}
}
bool nonzero_bits(DType dtype,std::uint64_t bits){
    if(dtype==DType::Float32)return (bits&0x7fffffffULL)!=0;
    if(dtype==DType::Float64)return (bits&0x7fffffffffffffffULL)!=0;
    return bits!=0;
}
std::optional<bool> hash_dense_float32(std::uint64_t& hash,const NumericView& view) {
    if(view.contract->dtype!=DType::Float32 || view.contract->representation.encoding!=StorageEncoding::Native ||
       view.planes.size()!=1 || view.ring.capacity || view.semantic_silence || view.contract->shape.rank==Rank::Scalar ||
       !view.contract->representation.alignment || sizeof(float)%view.contract->representation.alignment)return {};
    const auto& plane=view.planes.front();
    if(view.actual[1]>SIZE_MAX/sizeof(float))return {};
    const auto row=view.actual[1]*sizeof(float);
    if(!row || plane.stride_bytes[0]!=row ||
       (view.contract->shape.rank==Rank::Matrix && plane.stride_bytes[1]!=sizeof(float)))return {};
    check(plane.offset<=view.storage.size() && view.actual[0]<=(view.storage.size()-plane.offset)/row,"Read all bounded packed Float32 values");
    bool nonzero=false;
    const auto count=view.actual[0]*view.actual[1];
    std::uint64_t first=0;
    check(!count || load_bits(view,{},DType::Float32,first)==Status::ok,"Validate the packed Float32 origin and actual shape");
    for(std::size_t index=0;index<count;++index){
        std::uint32_t value=0;std::memcpy(&value,view.storage.data()+plane.offset+index*sizeof(value),sizeof(value));
        mix(hash,value);nonzero=nonzero || nonzero_bits(DType::Float32,value);
    }
    return nonzero;
}
bool payload_hash(std::uint64_t& hash,const NumericView& view) {
    contract_hash(hash,*view.contract);layout_hash(hash,view);
    if(const auto packed=hash_dense_float32(hash,view))return *packed;
    bool nonzero=false;
    const auto rows=view.contract->shape.rank==Rank::Scalar?1:view.actual[0];
    const auto columns=view.contract->shape.rank==Rank::Matrix?view.actual[1]:1;
    for(std::size_t plane=0;plane<view.planes.size();++plane)for(std::size_t i=0;i<rows;++i)for(std::size_t j=0;j<columns;++j){std::uint64_t value=0;
        check(load_bits(view,{plane,i,j},view.contract->dtype,value)==Status::ok,"Read every actual public value");mix(hash,value);nonzero=nonzero || nonzero_bits(view.contract->dtype,value);}
    return nonzero;
}
void stamp_hash(std::uint64_t&,const FrameStamp&);
void history_row_hash(std::uint64_t& hash,const NumericGatherRowInfo& row){
    for(const auto value:{std::uint64_t(row.logical_row),std::uint64_t(row.physical_row),std::uint64_t(row.filled_rows),std::uint64_t(row.capacity),
        std::uint64_t(row.history),std::uint64_t(row.silenced),std::uint64_t(row.mask_present)})mix(hash,value);
    mix(hash,unsigned(row.time_axis.mode));mix(hash,unsigned(row.time_axis.unit));hash_ratio(hash,row.time_axis.origin);hash_ratio(hash,row.time_axis.step);
    for(const auto bytes:{row.time_coordinate,row.selected_mask}){mix(hash,bytes.size());for(const auto byte:bytes)mix(hash,std::to_integer<unsigned char>(byte));}
}
void history_timing_hash(Observed& value,const NumericHistoryRowView& event) {
    stamp_hash(value.history_hash,event.endpoint.frame.stamp);mix(value.history_hash,event.endpoint.frame.stamp.source_sequence);
    stamp_hash(value.history_hash,event.compact.frame.stamp);mix(value.history_hash,event.compact.frame.stamp.source_sequence);
    if(value.causal){stamp_hash(value.history_hash,event.endpoint.causal_frame);mix(value.history_hash,event.endpoint.causal_frame.source_sequence);}
}
void record_history_row(Observed* found,const NumericHistoryRowView& event){
    if(!found)return;
    PublicationDigest scratch;auto& trace=receipt(found->history,found->history_count,scratch);
    record_stamp(trace,event.endpoint);
    ++found->history_count;mix(found->history_hash,unsigned(event.event));mix(found->history_hash,event.capacity);
    if(event.event==NumericHistoryEventKind::Row && event.compact.frame.stamp.available)++found->history_rows;
    mix(found->history_hash,event.filled_count);mix(found->history_hash,event.accepted_row_ordinal);
    trace.checkpoints[0]=found->history_hash;
    contract_hash(found->history_hash,event.history_contract);
    mix(found->history_hash,unsigned(event.endpoint.status));trace.checkpoints[1]=found->history_hash;
    history_timing_hash(*found,event);trace.checkpoints[2]=found->history_hash;
    history_row_hash(found->history_hash,event.compact.row);trace.checkpoints[3]=found->history_hash;
    if(event.event==NumericHistoryEventKind::Row && event.compact.frame.stamp.available)payload_hash(found->history_hash,std::get<NumericView>(event.compact.frame.payload));
    trace.checkpoints[4]=found->history_hash;
}
std::vector<Observed> endpoints(const full_comparison::Composition& c,std::string_view family={}) {
    std::vector<Observed> result;
    for(const auto& method:c.methods)if(family.empty() || method.family==family)for(const auto& output:method.outputs){
        const PortIdentity port{output.port.node,output.port.port};
        if(std::none_of(result.begin(),result.end(),[&](const auto& item){return item.port==port;}))result.push_back({port});}
    return result;
}
void stamp_hash(std::uint64_t& hash,const FrameStamp& stamp){
    for(const auto field:{stamp.sequence,stamp.epoch,stamp.graph_revision,stamp.producer_epoch,stamp.generation,
        std::uint64_t(stamp.timestamp_ticks),std::uint64_t(stamp.sample_begin),stamp.sample_count,stamp.latency_samples,
        std::uint64_t(stamp.has_sample_interval),std::uint64_t(stamp.available),std::uint64_t(stamp.discontinuity),std::uint64_t(stamp.frequency_dependent_latency)})mix(hash,field);
    hash_text(hash,stamp.stream_id);hash_ratio(hash,stamp.latency_seconds);
}
void observe_payload(Observed& found,const NumericPortFrameView& event,PublicationDigest& trace){
    const auto& value=std::get<NumericView>(event.frame.payload);layout_hash(found.hash,value);
    trace.checkpoints[5]=found.hash;
    if(event.status==Status::ok && event.frame.stamp.available){
        ++found.available;const bool nonzero=payload_hash(found.hash,value);
        if(found.causal && nonzero && event.causal_frame.timestamp_ticks>=found.mature_after)++found.mature_nonzero;
    }
    trace.checkpoints[6]=found.hash;
}
void record_port_frame(Observed* found,const NumericPortFrameView& event) {
    if(!found)return;
    PublicationDigest scratch;auto& trace=receipt(found->publications,found->count,scratch);
    record_stamp(trace,event);
    ++found->count;mix(found->hash,unsigned(event.status));mix(found->hash,event.frame.stamp.available);
    trace.checkpoints[0]=found->hash;
    const auto& stamp=event.frame.stamp;
    if(const auto* numeric=std::get_if<NumericContract>(&event.contract))contract_hash(found->hash,*numeric);
    trace.checkpoints[1]=found->hash;
    stamp_hash(found->hash,stamp);trace.checkpoints[2]=found->hash;
    if(found->causal){stamp_hash(found->hash,event.causal_frame);mix(found->lineage,event.causal_frame.source_sequence);}
    trace.checkpoints[3]=found->hash;
    mix(found->lineage,found->hash);mix(found->lineage,stamp.source_sequence);trace.checkpoints[4]=found->lineage;
    observe_payload(*found,event,trace);
}
Observed* comparison_observation(void* user,PortIdentity port) {
    auto& values=*static_cast<std::vector<Observed>*>(user);
    const auto found=std::ranges::find(values,port,&Observed::port);
    return found==values.end()?nullptr:&*found;
}
void collect(void* user,const NumericPortFrameView& event) {
    record_port_frame(comparison_observation(user,event.identity),event);
}
void collect_history(void* user,const NumericHistoryRowView& event) {
    record_history_row(comparison_observation(user,event.endpoint.identity),event);
}
NumericProcessingGraph isolated(NumericProcessingGraph graph,const std::vector<Observed>& outputs) {
    std::vector<NodeId> roots;roots.reserve(outputs.size());
    for(const auto& output:outputs)roots.push_back(output.port.node);
    full_comparison::retain_dependencies(graph,roots);
    return graph;
}
std::vector<float> signal_samples(std::uint32_t rate,std::size_t count) {
    std::vector<float> result(count);
    for(std::size_t i=0;i<result.size();++i){const auto time=double(i)/rate;double value=0;
        for(unsigned tone=0;tone<8;++tone)value+=std::sin((110.+tone*71.+3.*std::sin(time))*6.283185307179586*time)/(8.*(tone+1));
        result[i]=float(value*(.05+.7*std::exp(-30.*std::fmod(time*(time<4?2.:1.5),1.))));}
    return result;
}
std::vector<float> signal(std::uint32_t rate,double duration) {
    return signal_samples(rate,std::size_t(std::ceil(rate*duration)));
}
auto port_key(PortIdentity port) noexcept {
    return std::pair{port.node,port.port};
}
class Run {
    NumericRuntimeProfile profile_=offline_research_profile({});
    std::shared_ptr<const PreparedGraph> graph_;
    std::unique_ptr<RuntimeContext> context_;
    NumericContract source_;
    std::vector<float> packet_;
    std::size_t processed_=0;
    std::uint64_t sequence_=0;
    desktop::ComputeWorkers* workers_=nullptr;
    std::unique_ptr<ComparisonCapture> capture_;
    PortIdentity capture_marker_;
    std::uint32_t capture_rate_=0;
    std::vector<std::size_t> observation_index_;

    void index_observations() {
        observation_index_.reserve(observed.size());
        for(std::size_t i=0;i<observed.size();++i)observation_index_.push_back(i);
        std::ranges::sort(observation_index_,{},[&](std::size_t i){return port_key(observed[i].port);});
    }

    Observed* find_observation(PortIdentity port) noexcept {
        const auto key=port_key(port);
        const auto position=std::ranges::lower_bound(observation_index_,key,{},
            [&](std::size_t i){return port_key(observed[i].port);});
        if(position==observation_index_.end() || observed[*position].port!=port)return nullptr;
        return &observed[*position];
    }

    static void publish(void* user,const NumericPortFrameView& event) {
        auto& run=*static_cast<Run*>(user);
        record_port_frame(run.find_observation(event.identity),event);
        if(run.capture_)run.capture_->observe_publication(event,run.capture_marker_,*run.context_);
    }
    static void record_input(void* user,const NumericPortFrameView& event) {
        record_port_frame(static_cast<Run*>(user)->find_observation(event.identity),event);
    }
    static void record_history(void* user,const NumericHistoryRowView& event) {
        record_history_row(static_cast<Run*>(user)->find_observation(event.endpoint.identity),event);
    }
    NumericRuntimeCallbacks callbacks() {
        return {publish,record_input,record_history,this};
    }
    void capture_frontier(std::size_t samples) noexcept {
        if(capture_)capture_->set_frontier(double(samples)/capture_rate_);
    }
public:
    std::vector<Observed> observed;
    Run(const NumericProcessingGraph& definition,std::vector<Observed> outputs,std::size_t packet,
        desktop::ComputeWorkers* executor=nullptr,unsigned workers=1,NodeId analysis=-1):packet_(4096),workers_(executor),observed(std::move(outputs)) {
        profile_.ready_task_executor=executor;
        profile_.ready_task_workers=workers;
        profile_.analysis_frame_node=analysis;
        profile_.ready_task_slots=ReadyTaskQueue::maximum_slots;
        check(PreparedGraph::prepare_numeric(definition,profile_,graph_,context_)==Status::ok,"Prepare joint or isolated actual graph");
        source_=std::get<NumericContract>(*graph_->port_contract(1,PortDirection::Output,0));check(packet<=packet_.size(),"Prepared packet bound");
        for(auto& output:observed)if(output.causal){
            output.publications.resize(1024);
            if(output.trace_history)output.history.resize(1024);
        }
        index_observations();
    }
    void record_madmom(const full_comparison::Composition& composition,std::size_t samples,std::size_t packet) {
        const auto method=std::ranges::find_if(composition.methods,[](const auto& candidate){
            return candidate.family=="madmom" && candidate.variant=="activation-peaks";
        });
        check(method!=composition.methods.end(),"The full graph exposes Madmom Activation Peaks");
        const auto& config=composition.configuration;
        capture_rate_=config.source_rate;
        capture_marker_={composition.analysis_frame.node,composition.analysis_frame.port};
        const auto frames=std::size_t(std::ceil(double(samples)*config.frontend.sample_rate/capture_rate_/config.frontend.hop_samples))+16;
        capture_=std::make_unique<ComparisonCapture>(composition,*graph_,config.frontend,frames,true,samples/packet+1,
            std::size_t(method-composition.methods.begin()));
    }
    QJsonObject madmom_stream() const {
        check(capture_ && capture_->complete(),"Madmom capture completes after draining the shared run");
        const auto streams=capture_->streams("madmom","activation-peaks");
        check(streams.size()==1,"One Madmom stream is captured from the full graph");
        return streams.first().toObject();
    }
    void feed(std::span<const float> values,bool discontinuity=false) {
        std::copy(values.begin(),values.end(),packet_.begin());
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;stamp.sequence=stamp.source_sequence=++sequence_;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(processed_);stamp.sample_count=values.size();stamp.has_sample_interval=true;stamp.discontinuity=!processed_ || discontinuity;
        stamp.stream_id="comparison-native-pcm";
        const PlaneLayout plane{0,{sizeof(float),0}};const NumericView view{&source_,std::as_bytes(std::span(packet_)),{&plane,1},{values.size(),1}};
        const auto before=allocations.load();
        const auto status=feed_frame({stamp,view});
        check(allocations==before,"Composed processing and synchronous public collector do not allocate C++ storage");
        if(status!=Status::ok){std::fprintf(stderr,"process status=%u processed=%zu\n",unsigned(status),processed_);
            for(const auto& node:graph_->numeric_definition()->nodes){const auto stats=graph_->node_stats(node.id,*context_);
                if(stats && stats->errors)std::fprintf(stderr,"error node=%d kind=%s errors=%llu\n",node.id,node.kind.c_str(),static_cast<unsigned long long>(stats->errors));}}
        check(status==Status::ok,"All active families process actual PCM");processed_+=values.size();
    }
    void input(std::span<const float> values,std::size_t packet) {
        for(std::size_t i=0;i<values.size();i+=packet)feed(values.subspan(i,std::min(packet,values.size()-i)));
        if(workers_)drain();
    }
    Status feed_frame(const DataFrameView& frame) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
        for(;;){
            const auto prior=workers_?workers_->completions():0;
            if(workers_)commit_tasks();
            capture_frontier(processed_+frame.stamp.sample_count);
            const auto status=graph_->process_numeric_ports(1,frame,*context_,{1,1},callbacks());
            if(status!=Status::would_block || !workers_)return status;
            capture_frontier(processed_);
            if(context_->has_ready_completions())continue;
            check(workers_->wait_after(prior,deadline),"offline waits for acceptance capacity without resubmitting accepted packets");
        }
    }
    void drain() {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(120);
        while(context_->has_pending_tasks()){
            const auto prior=workers_->completions();commit_tasks();
            if(!context_->has_pending_tasks())break;
            if(context_->has_ready_completions())continue;
            check(workers_->wait_after(prior,deadline),"EOF drains every accepted continuation");
        }
    }
    void clone_state() {context_=std::make_unique<RuntimeContext>(*context_);}
    void advance(std::size_t count) {
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;stamp.sequence=1;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(processed_);stamp.sample_count=count;stamp.has_sample_interval=true;
        const auto before=allocations.load();
        check(graph_->advance_unavailable_source(1,stamp,*context_,{1,1},callbacks())==Status::ok,"Complete graph advances known-clock typed silence");
        check(allocations==before,"Complete graph unavailable-source progression does not allocate");processed_+=count;
    }
    void clear() {graph_->clear_ingress(1,*context_);}
    void commit_tasks() {
        const auto before=allocations.load();
        check(graph_->commit_ready_tasks(*context_,{1,1},callbacks())==Status::ok,"Owner commits queued tempogram results");
        check(allocations==before,"Ready publication and collector over prepared storage are bounded");
    }
    std::uint64_t available(PortIdentity port) const {
        const auto found=std::find_if(observed.begin(),observed.end(),[&](const auto& value){return value.port==port;});
        check(found!=observed.end(),"Observed boundary port exists");return found->available;
    }
    void apply(const NumericProcessingGraph& definition) {
        std::shared_ptr<const PreparedGraph> next;std::unique_ptr<RuntimeContext> context;
        check(PreparedGraph::prepare_numeric(definition,profile_,next,context,graph_.get(),context_.get())==Status::ok,"Real compatible Apply prepares complete common graph");
        graph_=std::move(next);context_=std::move(context);source_=std::get<NumericContract>(*graph_->port_contract(1,PortDirection::Output,0));
    }
    void diagnostics(const NumericProcessingGraph& definition) const {
        unsigned fft=0;
        for(const auto& node:definition.nodes){if(node.kind=="RealFourier")++fft;
            const auto stats=graph_->node_stats(node.id,*context_);check(!stats || !stats->errors,"No hidden errored active method");}
        check(fft==1,"Exactly one physical PCM RFFT in joint graph");
    }
    void execution_inventory(const NumericProcessingGraph& definition,unsigned workers) const {
        graph_core::ProcessingPreparationDefinition resolved;NumericProcessingGraph typed,executable;
        const graph_core::NumericRuntimeLimits limits{profile_.admission,profile_.resources,profile_.preparation_values};
        check(bool(graph_core::resolve_processing_graph(definition,limits,resolved)),"Resolve the canonical bindings and metadata aliases");
        check(bool(lower_dtype_edges(resolved.lowered(),profile_.admission,typed)),"Resolve executable dtype conversions");
        std::vector<RoutingAlias> routing;
        check(bool(lower_routing_points(typed,profile_.admission,executable,routing)),"Resolve executable route aliases");
        const auto admitted=graph_->numeric_admission();
        check(admitted && admitted->node_count==executable.nodes.size(),"Every admitted executable node is in the expected inventory");
        for(const auto& node:executable.nodes){
            const auto capability=graph_->node_execution_capability(node.id);
            if(!capability || !execution_parallel_compatible(*capability,workers))
                std::fprintf(stderr,"Invalid execution capability node=%d kind=%s\n",int(node.id),node.kind.c_str());
            check(capability && execution_parallel_compatible(*capability,workers),"Every actual registered reference binding declares bounded worker capability");
        }
        for(const auto& node:definition.nodes){
            if(graph_->node_execution_capability(node.id))continue;
            const auto alias=std::ranges::find(routing,node.id,&RoutingAlias::node);
            check(node.kind=="Reroute" && alias!=routing.end() && alias->include_input &&
                graph_->node_execution_capability(alias->source) && graph_->port_contract(node.id,PortDirection::Output,alias->port),
                "Every omitted configured node has a compiled alias to an actual executable endpoint");
        }
    }
    NodeStats statistics(NodeId node) const {
        const auto result=graph_->node_stats(node,*context_);check(bool(result),"Actual prepared physical stage statistics exist");return *result;
    }
};
void equal(const std::vector<Observed>& joint,const std::vector<Observed>& alone,bool same_packets=false) {
    for(const auto& value:alone){const auto found=std::find_if(joint.begin(),joint.end(),[&](const auto& candidate){return candidate.port==value.port;});
        if(found==joint.end() || found->count!=value.count || found->hash!=value.hash)std::fprintf(stderr,"joint mismatch node=%d port=%u counts=%llu/%llu hashes=%llu/%llu\n",value.port.node,value.port.port,
            static_cast<unsigned long long>(found==joint.end()?0:found->count),static_cast<unsigned long long>(value.count),
            static_cast<unsigned long long>(found==joint.end()?0:found->hash),static_cast<unsigned long long>(value.hash));
        check(found!=joint.end() && value.count && found->count==value.count && found->hash==value.hash,"Every public signal/status/provenance equals isolated family");}
    if(same_packets)for(const auto& value:alone){const auto found=std::find_if(joint.begin(),joint.end(),[&](const auto& candidate){return candidate.port==value.port;});
        check(found!=joint.end() && found->lineage==value.lineage,"Identical packets preserve every publication's source sequence as well as event clock/epochs/coordinates");}
}
void catalog(const full_comparison::Composition& c) {
    std::set<NodeId> ids;std::set<std::pair<std::string,std::string>> methods;std::array<unsigned,5> counts{};
    constexpr std::array<std::string_view,5> names{"librosa","aubio","btrack","madmom","essentia"};
    for(const auto& node:c.graph.graph.nodes)check(ids.insert(node.id).second,"Disjoint stable composed node IDs");
    for(const auto& m:c.methods){check(methods.emplace(m.family,m.variant).second,"Stable unique family/variant identity");
        for(std::size_t i=0;i<names.size();++i)if(m.family==names[i])++counts[i];}
    check(counts==std::array<unsigned,5>{6,10,10,19,28},"All 73 classical observations retained");
    check(c.observer.history.node>=0,"Compact observer active and independent");
}
std::vector<Observed> declared_endpoints(const NumericProcessingGraph& graph,std::uint32_t rate){
    std::vector<Observed> result;
    for(const auto& node:graph.nodes){
        const auto ports=node.outputs.empty()?domain::data_inputs(node):domain::data_outputs(node);
        for(const auto& port:ports){
            const auto contract=port.contract.view();const auto* numeric=std::get_if<NumericContract>(&contract);
            check(numeric,"FullComparison declares numeric public port contracts");
            Observed output{{node.id,port.id}};output.causal=true;output.mature_after=std::int64_t(rate)*8;
            output.trace_history=numeric->semantic==Semantic::History || numeric->shape.rank==Rank::Matrix;
            result.push_back(std::move(output));
        }
    }
    return result;
}
void require_method_ports(const Run& run,const full_comparison::Composition& composition){
    check(composition.methods.size()==73,"Mature parity covers every current method");
    for(const auto& method:composition.methods)for(const auto& port:method.outputs){
        const auto found=std::find_if(run.observed.begin(),run.observed.end(),[&](const auto& value){return value.port==PortIdentity{port.port.node,port.port.port};});
        check(found!=run.observed.end() && found->count>0,"Every method-declared port has actual status or data publications");
    }
}
QJsonObject digest_json(const PublicationDigest& item,std::uint64_t hash) {
    const auto decimal=[](std::uint64_t value){return QString::number(qulonglong(value));};
    return {{"sequence",decimal(item.sequence)},{"source_sequence",decimal(item.source_sequence)},
        {"causal_sequence",decimal(item.causal_sequence)},{"causal_source_sequence",decimal(item.causal_source_sequence)},
        {"tick",QString::number(qlonglong(item.tick))},{"causal_tick",QString::number(qlonglong(item.causal_tick))},
        {"status",int(item.status)},{"checkpoint",decimal(hash)}};
}
QJsonObject first_difference(const Observed& left,const Observed& right,bool history) {
    constexpr std::array output_fields{"status/availability","contract","publication_stamp","causal_stamp","source_lineage","layout/coordinates","payload"};
    constexpr std::array history_fields{"event/counters","history_contract/status","publication/causal_stamp","row/layout/coordinates","row_payload"};
    const auto fields=history?std::span<const char* const>(history_fields):std::span<const char* const>(output_fields);
    const auto& expected=history?left.history:left.publications;
    const auto& actual=history?right.history:right.publications;
    const auto first_count=history?left.history_count:left.count,second_count=history?right.history_count:right.count;
    const auto captured=std::min({std::uint64_t(expected.size()),std::uint64_t(actual.size()),first_count,second_count});
    for(std::size_t i=0;i<captured;++i)for(std::size_t j=0;j<fields.size();++j){
        const auto a=expected[i].checkpoints[j],b=actual[i].checkpoints[j];
        if(a!=b)return {{"ordinal",qint64(i+1)},{"field",fields[j]},{"serial",digest_json(expected[i],a)},{"worker",digest_json(actual[i],b)}};
    }
    const auto field=captured<std::min(first_count,second_count)?"beyond_bounded_diagnostic":"count_or_maturity";
    return {{"ordinal",qint64(captured+1)},{"field",field}};
}
void report_mature_difference(const Observed& left,const Observed& right,bool history,unsigned workers,
    const NumericProcessingGraph& graph,const full_comparison::Composition& composition) {
    auto detail=first_difference(left,right,history);
    const auto node=std::ranges::find(graph.nodes,left.port.node,&ConfiguredProcessingNode::id);
    if(node!=graph.nodes.end())detail.insert("kind",QString::fromStdString(node->kind));
    QJsonArray methods;
    for(const auto& method:composition.methods)for(const auto& output:method.outputs)
        if(left.port==PortIdentity{output.port.node,output.port.port})methods.append(QString::fromStdString(method.family+"/"+method.variant+"/"+output.key));
    detail.insert("methods",methods);
    detail.insert("workers",int(workers));detail.insert("node",left.port.node);detail.insert("port",int(left.port.port));
    detail.insert("channel",history?"history":"publication");
    detail.insert("serial_count",qint64(history?left.history_count:left.count));detail.insert("worker_count",qint64(history?right.history_count:right.count));
    detail.insert("serial_available",qint64(left.available));detail.insert("worker_available",qint64(right.available));
    detail.insert("serial_mature_nonzero",qint64(left.mature_nonzero));detail.insert("worker_mature_nonzero",qint64(right.mature_nonzero));
    std::fprintf(stderr,"MATURE_ALL_PORT_MISMATCH %s\n",QJsonDocument(detail).toJson(QJsonDocument::Compact).constData());
}
void mature_equal(const std::vector<Observed>& expected,const std::vector<Observed>& actual,unsigned workers,
    const NumericProcessingGraph& graph,const full_comparison::Composition& composition) {
    check(expected.size()==actual.size(),"Same complete declared-port inventory");std::uint64_t history=0;std::size_t mismatches=0;
    for(std::size_t at=0;at<expected.size();++at){
        const auto& left=expected[at];const auto& right=actual[at];history+=right.history_count;
        const bool same_port=left.port==right.port && left.count==right.count && left.available==right.available && left.hash==right.hash && left.lineage==right.lineage;
        const bool same_history=left.history_count==right.history_count && left.history_hash==right.history_hash && left.mature_nonzero==right.mature_nonzero;
        if(!same_port && mismatches++<24)report_mature_difference(left,right,false,workers,graph,composition);
        if(!same_history && mismatches++<24)report_mature_difference(left,right,true,workers,graph,composition);
    }
    if(mismatches)std::fprintf(stderr,"Mature parity differences: %zu (first 24 above)\n",mismatches);
    check(!mismatches,"Mature all-port payload/contract/status/time/causal lineage/count/order and History exact parity");
    check(history>0,"Mature all-port parity actually exercises History counter publications");
}
QJsonObject mature_mode(const Run& run,const QString& mode,PortIdentity tempogram){
    const auto found=std::find_if(run.observed.begin(),run.observed.end(),[&](const auto& value){return value.port==tempogram;});
    const auto stats=run.statistics(tempogram.node);
    check(found!=run.observed.end() && found->mature_nonzero>0 && stats.calls>0,"Real nonzero FourierTempogram results exist after eight seconds of source time");
    return {{"mode",mode},{"tempogram_outputs",qint64(found->mature_nonzero)},{"tempogram_calls",qint64(stats.calls)}};
}
void verify_madmom_peaks(const QJsonObject& frame,const rhythm_frontend::Profile& profile) {
    const auto geometry=frame.value("snapshot_geometry").toObject();
    check(geometry.value("frames").toInt()==397 && geometry.value("history_origin_s").toDouble(-1)==0,
          "Madmom observation 396 keeps its original snapshot window");
    const auto peaks=frame.value("onsets").toArray();
    check(peaks.size()==12,"Madmom observation 396 retains all twelve peaks from the controlled PCM");
    for(qsizetype i=0;i<peaks.size();++i){
        const auto index=26+30*i;
        const auto coordinate=double(index)*profile.hop_samples/profile.sample_rate;
        check(peaks[i].toObject().value("t_event_s").toDouble()==coordinate,"Madmom retains the archived peak coordinate");
    }
}
void verify_madmom_capture(const QJsonObject& stream,const rhythm_frontend::Profile& profile) {
    const auto diagnostics=stream.value("diagnostics").toArray();
    const auto onset=std::find_if(diagnostics.begin(),diagnostics.end(),[](const auto row){return row.toObject().value("key")=="onsets";});
    check(onset!=diagnostics.end(),"Madmom onset publication diagnostics are present");
    const auto physical=(*onset).toObject();
    int publications=0;
    QJsonObject reference;
    for(const auto item:stream.value("frames").toArray()){
        const auto frame=item.toObject();
        if(!frame.value("published_this_frame").toBool())continue;
        check(frame.value("status")=="available" && !frame.value("publication_lineage").toObject().isEmpty() &&
              frame.value("onsets").isArray(),"Actual Madmom snapshots retain available payload and lineage");
        ++publications;
        if(frame.value("sequence").toInt()==396)reference=frame;
    }
    check(publications==60 && physical.value("publications").toInt()==publications &&
          physical.value("unavailable").toInt(-1)==0 && physical.value("errors").toInt(-1)==0,
          "Each physical Madmom snapshot has exactly one available capture receipt");
    verify_madmom_peaks(reference,profile);
    std::puts("MADMOM_CAPTURE_PARITY observation=396 publications=60 peaks=12");
}
void verify_controlled_reference(const QByteArray& input_hash) {
    const auto reference=comparison_synthetic_reference("changing-eight-tones",12,input_hash);
    const auto epoch=reference.value("epochs").toArray().first().toObject();
    const auto onsets=epoch.value("onsets_s").toArray();
    check(!onsets.isEmpty() && std::none_of(onsets.begin(),onsets.end(),[](const auto onset){
        return onset.toDouble()>=6 && onset.toDouble()<7;
    }),"The muted interval does not contribute to the independent onset reference");
    const auto beats=epoch.value("beats_s").toArray();
    const auto next=std::find_if(beats.begin(),beats.end(),[](const auto beat){return beat.toDouble()>=10;});
    check(next!=beats.end() && (*next).toDouble()==10.5,"The phase advance shifts the reference beat after ten seconds");
}
void ready_tempogram_equivalence() {
    constexpr std::size_t packet_samples=4096;
    auto composition=full_comparison::make();
    const auto graph=composition.graph.finish();
    const auto outputs=declared_endpoints(graph,composition.configuration.frontend.sample_rate);
    ComparisonInput input({},12,0);
    check(input.sample_rate()==composition.configuration.source_rate,"Controlled comparison PCM uses the graph's native rate");
    std::vector<float> pcm(std::size_t(input.length()));
    check(input.read(pcm)==pcm.size(),"Read the controlled comparison PCM once for all worker modes");
    verify_controlled_reference(input.hash());
    const auto real=librosa_rhythm::endpoints().fourier_real;
    const PortIdentity fourier{real.node,real.port};
    Run sequential(graph,outputs,packet_samples,nullptr,1,composition.analysis_frame.node);
    sequential.input(pcm,packet_samples);
    require_method_ports(sequential,composition);
    QJsonArray modes{mature_mode(sequential,"serial",fourier)};
    for(const auto budget:{1u,4u}){
        desktop::ComputeWorkers workers(budget);
        Run offloaded(graph,outputs,packet_samples,&workers,budget,composition.analysis_frame.node);
        offloaded.execution_inventory(graph,budget);
        if(budget==4)offloaded.record_madmom(composition,pcm.size(),packet_samples);
        offloaded.input(pcm,packet_samples);
        check(offloaded.available(fourier)>0,"Generic owner commit publishes Fourier output");
        // Match every method/output payload, dtype/geometry, coordinates, status,
        // sample interval, source lineage and per-output publication ordering.
        mature_equal(sequential.observed,offloaded.observed,budget,graph,composition);
        modes.append(mature_mode(offloaded,QString::number(budget),fourier));
        const auto frames=offloaded.statistics(composition.analysis_frame.node);
        const auto fft=offloaded.statistics(composition.frontend.real.node);
        check(fft.calls==frames.produced,"Generic parallel graph computes shared PCM FFT once per frame");
        if(budget==4)verify_madmom_capture(offloaded.madmom_stream(),composition.configuration.frontend);
    }
    const QJsonArray proof{"payload","dtype","full_contract","layout","coordinates","status","source_time","lineage","port_order","history_counters","ring_metadata"};
    const QJsonObject receipt{{"duration_samples",qint64(pcm.size())},{"rate",int(composition.configuration.source_rate)},
        {"methods",int(composition.methods.size())},{"ports",int(outputs.size())},{"modes",modes},{"proof",proof}};
    std::fprintf(stdout,"MATURE_ALL_PORT_PARITY %s\n",QJsonDocument(receipt).toJson(QJsonDocument::Compact).constData());
}
void progressed(const std::vector<Observed>& before,const std::vector<Observed>& after) {
    check(before.size()==after.size(),"Apply retains every subscribed public endpoint");
    for(std::size_t i=0;i<before.size();++i)
        check(before[i].port==after[i].port && after[i].count>before[i].count,"Every actual public endpoint publishes after Apply, including empty/unavailable outputs");
}
void fft_progress(const Run& run,PortIdentity fft,PortIdentity frame,const NodeStats& before_fft,const NodeStats& before_frame) {
    const auto after_fft=run.statistics(fft.node),after_frame=run.statistics(frame.node);
    check(after_fft.calls>before_fft.calls,"Returned shared PCM RFFT makes actual post-Apply progress");
    check(after_fft.calls-before_fft.calls==after_frame.produced-before_frame.produced,"Exactly one shared RFFT invocation per actual post-Apply FrameBuffer publication");
}
void apply_progress(const NumericProcessingGraph& graph,std::vector<Observed> outputs,std::span<const float> pcm,std::size_t midpoint,PortIdentity fft,PortIdentity frame) {
    if(std::none_of(outputs.begin(),outputs.end(),[&](const auto& value){return value.port==fft;}))outputs.push_back({fft});
    Run applied(graph,std::move(outputs),4096);applied.input(pcm.first(midpoint),4096);
    const auto before=applied.observed;
    applied.apply(graph);
    const auto before_fft=applied.statistics(fft.node),before_frame=applied.statistics(frame.node);
    applied.input(pcm.subspan(midpoint),4096);applied.diagnostics(graph);
    progressed(before,applied.observed);fft_progress(applied,fft,frame,before_fft,before_frame);
}
void lifecycle(const NumericProcessingGraph& graph,const std::vector<Observed>& outputs,std::span<const float> pcm,const std::vector<Observed>& reference,
               PortIdentity fft,PortIdentity frame) {
    const auto midpoint=pcm.size()/2;
    std::fprintf(stderr,"FullComparison lifecycle clone\n");
    Run clone(graph,outputs,4096);clone.input(pcm.first(midpoint),4096);clone.clone_state();clone.input(pcm.subspan(midpoint),4096);
    equal(reference,clone.observed);
    std::fprintf(stderr,"FullComparison lifecycle Apply\n");
    apply_progress(graph,outputs,pcm,midpoint,fft,frame);
    // Declared reset-on-reprepare operations may revise their snapshots. Apply
    // is checked for actual continuation/errors, not universal bitwise equality.
}
void scenario(rhythm_frontend::Profile profile,double duration,bool families) {
    full_comparison::Config config;config.frontend=profile;
    auto composition=full_comparison::make(config);catalog(composition);const auto graph=composition.graph.finish();
    const auto pcm=signal(config.source_rate,duration);const auto outputs=endpoints(composition);
    Run joint(graph,outputs,4096);joint.input(pcm,4096);joint.diagnostics(graph);
    Run partitioned(graph,outputs,97);partitioned.input(pcm,97);equal(joint.observed,partitioned.observed);
    if(families)lifecycle(graph,outputs,pcm,joint.observed,
        {composition.frontend.real.node,composition.frontend.real.port},{composition.analysis_frame.node,composition.analysis_frame.port});
    if(families)for(const auto family:{"librosa","aubio","btrack","madmom","essentia"}){
        const auto selected=endpoints(composition,family);Run standalone(isolated(graph,selected),selected,4096);standalone.input(pcm,4096);equal(joint.observed,standalone.observed,true);}
    std::printf("FullComparison Fs=%u hop=%u methods=%zu nodes=%zu outputs=%zu duration=%.3f PASS\n",profile.sample_rate,profile.hop_samples,composition.methods.size(),graph.nodes.size(),outputs.size(),duration);
}
void source_boundaries() {
    full_comparison::Config config;config.source_rate=36000;auto composition=full_comparison::make(config);
    const auto graph=composition.graph.finish();auto outputs=endpoints(composition);
    const PortIdentity fft{composition.frontend.real.node,composition.frontend.real.port};outputs.push_back({fft});
    Run run(graph,outputs,4096);const std::array<float,4096> zeros{};
    run.feed(std::span(zeros).first(4095));check(run.available(fft)==0,"Short EOF4095 produces no FFT");
    run.advance(1);check(run.available(fft)==1,"Known-clock missing1 completes real4095 without a fabricated gap");
    run.advance(599);check(run.available(fft)==1,"Consecutive partial known-clock silence retains window");
    run.advance(1);check(run.available(fft)==2,"Consecutive silence completes exact600 hop");
    run.clear();run.feed(std::span(zeros).first(4095));check(run.available(fft)==2,"Clear requires fresh4096 samples");
    run.feed(std::span(zeros).first(1));check(run.available(fft)==3,"Clear recovery4095+1 produces one frame");
    run.feed(std::span(zeros).first(4095),true);check(run.available(fft)==3,"Explicit source gap requires a fresh complete frame");
    run.feed(std::span(zeros).first(1));check(run.available(fft)==4,"Gap recovery4095+1 reaches all families");run.diagnostics(graph);
}

constexpr NodeId broad_view=11003,note_view=11004,quantized_row=11006,compact_history=11007,btrack_onset=14048;
constexpr NodeId separate_frontend=30000,frame_marker=10002;
constexpr std::size_t sharing_max_rows=2048;

void add_sharing_port(std::vector<Observed>& result,rhythm_frontend::Port port) {
    const PortIdentity identity{port.node,port.port};
    if(port.node<0 || std::ranges::any_of(result,[&](const auto& item){return item.port==identity;}))return;
    Observed row{identity};row.causal=true;result.push_back(std::move(row));
}
std::vector<Observed> sharing_ports(const full_comparison::Composition& composition) {
    auto result=endpoints(composition);
    for(auto& row:result)row.causal=true;
    for(const auto& method:composition.methods)for(const auto& output:method.outputs){
        add_sharing_port(result,output.gate);
        add_sharing_port(result,output.snapshot);
    }
    if(composition.observer.history.node>=0)
        for(const auto port:{rhythm_frontend::Port{broad_view,0},{note_view,0},composition.observer.history})
            add_sharing_port(result,port);
    add_sharing_port(result,composition.analysis_frame);
    return result;
}
void redirect_sharing_input(NumericProcessingGraph& graph,NodeId consumer,rhythm_frontend::Port old_port,
                            rhythm_frontend::Port replacement) {
    auto edge=std::ranges::find_if(graph.edges,[&](const auto& item){
        return item.to==consumer && item.from==old_port.node && item.output_port==old_port.port;
    });
    check(edge!=graph.edges.end(),"Existing consumer uses the predeclared frontend port");
    edge->from=replacement.node;edge->output_port=replacement.port;
}
void separate_sharing_inputs(full_comparison::Composition& composition) {
    auto& builder=composition.graph;
    const auto& profile=composition.configuration.frontend;
    const auto other=rhythm_frontend::append(builder,{1,0},{1,sample_rate_output},profile,separate_frontend);
    const auto& first=composition.frontend;
    // Both spectral heads start from the same materialized Hann window and controls.
    redirect_sharing_input(builder.graph,other.real.node,other.windowed_pcm,first.windowed_pcm);
    redirect_sharing_input(builder.graph,other.real.node,other.fft_size,first.fft_size);
    redirect_sharing_input(builder.graph,other.magnitude.node,other.fft_size,first.fft_size);
    redirect_sharing_input(builder.graph,other.magnitude.node,other.coefficients,first.coefficients);
    redirect_sharing_input(builder.graph,other.magnitude.node,other.sample_rate,first.sample_rate);
    redirect_sharing_input(builder.graph,btrack_onset,first.magnitude,other.magnitude);
    redirect_sharing_input(builder.graph,btrack_onset,first.phase,other.phase);
}
void verify_sharing_topology(const NumericProcessingGraph& graph,bool separate) {
    std::set<NodeId> added;
    for(const auto& node:graph.nodes)if(node.id>=separate_frontend)added.insert(node.id);
    const auto other=rhythm_frontend::endpoints(separate_frontend);
    check(added==(separate?std::set<NodeId>{other.real.node,other.magnitude.node}:std::set<NodeId>{}),
        "Only the used RealFourier and AmplitudePhase stages may be duplicated");
    check(std::ranges::count_if(graph.nodes,[](const auto& node){return node.kind=="PcmResampler";})==1 &&
        std::ranges::count_if(graph.nodes,[](const auto& node){return node.kind=="FrameBuffer";})==1,
        "Both arms have one actual resampler and one analysis-window owner");
}
full_comparison::Composition sharing_composition(std::uint32_t rate,bool separate,
    full_comparison::AubioAcfArm acf=full_comparison::AubioAcfArm::EveryWindow) {
    full_comparison::Config config;config.source_rate=rate;config.aubio_btrack_pair=true;config.aubio_acf=acf;
    auto result=full_comparison::make(config);
    check(result.methods.size()==2,"Exactly the two pinned rhythm consumers remain");
    check(result.graph.node(broad_view).kind=="BroadbandFeatures" && result.graph.node(note_view).kind=="NoteSpectrum" &&
        result.graph.node(btrack_onset).kind=="AdaptedBTrackOnset","Explicit pre-concat A1 consumers and BTrack input exist");
    if(separate){
        const auto outputs=sharing_ports(result);
        separate_sharing_inputs(result);
        result.graph.graph=isolated(std::move(result.graph.graph),outputs);
        result.configuration.aubio_btrack_pair=false;
    }
    verify_sharing_topology(result.graph.graph,separate);
    return result;
}
QJsonObject sharing_report(const QString& directory) {
    QFile file(QDir(directory).filePath("measurements.json"));
    check(file.open(QIODevice::ReadOnly),"Read the retained comparison result");
    const auto report=QJsonDocument::fromJson(file.readAll()).object();
    check(report.value("complete").toBool(),"Finite comparison reaches accepted EOF and drain");
    return report;
}
struct SharingResult {
    QJsonObject report;
    std::vector<Observed> ports;
};
struct SharingChecks {
    bool passed=true;
    void expect(bool condition,const char* scope,const char* message) {
        if(condition)return;
        passed=false;
        std::fprintf(stderr,"Sharing %s: %s\n",scope,message);
    }
};
std::vector<Observed> sharing_capture(const full_comparison::Composition& composition,std::uint32_t rate) {
    auto outputs=sharing_ports(composition);
    for(auto& port:outputs){
        port.mature_after=std::int64_t(rate)*8;
        port.publications.resize(sharing_max_rows);
        port.history.resize(sharing_max_rows);
    }
    return outputs;
}
SharingResult run_sharing_composition(const ComparisonArguments& args,std::uint32_t rate,full_comparison::Composition composition) {
    auto outputs=sharing_capture(composition,rate);
    check(run_comparison(args,std::move(composition),{collect,collect_history,&outputs})==0,
          "Execute and save the complete bounded graph through the comparison entry point");
    return {sharing_report(args.output),std::move(outputs)};
}
SharingResult run_sharing_arm(const ComparisonArguments& args,std::uint32_t rate,bool separate) {
    return run_sharing_composition(args,rate,sharing_composition(rate,separate));
}
void verify_sharing_coverage(const SharingResult& arm,const char* scope,SharingChecks& checks) {
    for(const auto& port:arm.ports){
        const auto count=port.port==PortIdentity{compact_history,0}?port.history_count:port.count;
        const auto complete=count && port.count<=port.publications.size() && port.history_count<=port.history.size();
        if(!complete)std::fprintf(stderr,"Sharing %s node=%d/%u output=%llu history=%llu\n",
            scope,port.port.node,port.port.port,static_cast<unsigned long long>(port.count),
            static_cast<unsigned long long>(port.history_count));
        checks.expect(complete,scope,"Each declared raw port publishes within its bounded trace");
    }
}
qint64 sharing_calls(const QJsonObject& report,NodeId node) {
    const auto stages=report.value("telemetry").toObject().value("physical_stage_ledger").toArray();
    for(const auto item:stages){
        const auto stage=item.toObject();
        if(stage.value("node").toInt(-1)==node)return stage.value("measured").toObject().value("calls").toInteger();
    }
    return 0;
}
qint64 sharing_pcm(const QJsonObject& report,qint64 expected,const char* scope,SharingChecks& checks) {
    qint64 accepted=0;
    const auto packets=report.value("packet_timings").toArray();
    for(const auto item:packets){
        const auto row=item.toObject();
        const auto count=row.value("accepted_sample_count").toInteger();
        checks.expect(row.value("sample_begin").toInteger()==accepted && count>0 && count<=4096 &&
            row.value("sample_count").toInteger()==count,scope,"Contiguous original PCM without padding or failed input");
        accepted+=count;
    }
    checks.expect(accepted==expected && !packets.isEmpty() &&
        packets.last().toObject().value("accepted_sample_count").toInteger()==expected%4096,
        scope,"Accepted PCM includes exactly the declared final partial source packet");
    return accepted;
}
const Observed* sharing_view(const SharingResult& arm,PortIdentity port) {
    const auto view=std::ranges::find(arm.ports,port,&Observed::port);
    return view!=arm.ports.end()?&*view:nullptr;
}
void verify_sharing_work(const SharingResult& arm,bool separate,const char* scope,SharingChecks& checks) {
    const auto common=rhythm_frontend::endpoints(),copy=rhythm_frontend::endpoints(separate_frontend);
    const auto first=sharing_calls(arm.report,common.real.node),second=sharing_calls(arm.report,copy.real.node);
    const auto broad=sharing_view(arm,{broad_view,0});
    const auto note=sharing_view(arm,{note_view,0});
    const auto history=sharing_view(arm,{compact_history,0});
    checks.expect(first>600 && second==(separate?first:0),scope,"Each active physical RFFT executes once per actual window");
    checks.expect(sharing_calls(arm.report,common.magnitude.node)==2*first &&
        sharing_calls(arm.report,copy.magnitude.node)==2*second,
        scope,"Both real lanes of each active magnitude/phase stage run on the common window");
    checks.expect(broad && broad->mature_nonzero && qint64(broad->count)==first,scope,"Broadband publishes every actual analysis window and nonzero mature data");
    checks.expect(note && note->mature_nonzero && qint64(note->count)==first,scope,"NoteSpectrum publishes every actual analysis window and nonzero mature data");
    checks.expect(history && qint64(history->history_rows)==first,scope,"Dedicated compact History publishes every actual analysis row");
    checks.expect(sharing_calls(arm.report,quantized_row)==first,scope,"Internal compact quantizer executes once per actual window");
    checks.expect(broad && note && broad->available==note->available && broad->hash!=note->hash,scope,"Distinct active A1 views retain their own payload and availability");
    const auto streams=arm.report.value("streams").toArray();
    checks.expect(streams.size()==2,scope,"Exactly two measured rhythm streams");
    for(const auto item:streams){
        const auto frames=item.toObject().value("frames").toArray();
        checks.expect(frames.size()==first,scope,"Each actual rhythm stream covers every analysis window");
        checks.expect(std::any_of(frames.begin(),frames.end(),[](const auto frame){return !frame.toObject().value("beats").toArray().isEmpty();}),
            scope,"Each actual rhythm stream produces a beat event");
    }
    for(const auto item:arm.report.value("catalog").toObject().value("methods").toArray())
        for(const auto output:item.toObject().value("outputs").toArray()){
            const auto port=output.toObject();
            if(port.value("semantic")=="bpm")
                checks.expect(sharing_calls(arm.report,port.value("node").toInt(-1))>0,scope,"Actual rhythm decision stage executes");
        }
}
void verify_sharing_port(const Observed& a,const Observed& b,SharingChecks& checks) {
    const auto same_reading=a.port==b.port && a.available==b.available && a.mature_nonzero==b.mature_nonzero &&
        a.count==b.count && a.hash==b.hash && a.lineage==b.lineage && a.publications==b.publications;
    const auto same_history=a.history_count==b.history_count && a.history_rows==b.history_rows &&
        a.history_hash==b.history_hash && a.history==b.history;
    if(!same_reading || !same_history)std::fprintf(stderr,"Sharing difference node=%d/%u: %s\n",a.port.node,a.port.port,
        QJsonDocument(first_difference(a,b,same_reading)).toJson(QJsonDocument::Compact).constData());
    checks.expect(same_reading,"pair",
        "Same raw signed values, full frame contract, status, ordered timestamps and accepted-source lineage per output");
    checks.expect(same_history,"pair","Same compact History row, readiness, coordinates and order");
}
void verify_sharing_rows(const SharingResult& shared,const SharingResult& separate,SharingChecks& checks) {
    checks.expect(shared.ports.size()==separate.ports.size(),"pair","Identical logical sink inventory");
    for(std::size_t i=0;i<std::min(shared.ports.size(),separate.ports.size());++i)
        verify_sharing_port(shared.ports[i],separate.ports[i],checks);
}
void frontend_sharing_parity(ComparisonArguments args,const QDir& directory,const SharingResult& shared) {
    args.output=directory.filePath("separate");
    const auto separate=run_sharing_arm(args,48000,true);
    SharingChecks checks;
    sharing_pcm(separate.report,534000,"separate",checks);
    checks.expect(shared.report.value("input_sha256")==separate.report.value("input_sha256"),"pair","Same accepted generated PCM");
    verify_sharing_coverage(separate,"separate",checks);
    verify_sharing_work(separate,true,"separate",checks);
    verify_sharing_rows(shared,separate,checks);
    check(checks.passed,"Shared/Separate raw parity and active scope");
    std::printf("FRONTEND_SHARING_PARITY ports=%zu raw_samples=534000 windows=%lld\n",shared.ports.size(),
        static_cast<long long>(sharing_calls(shared.report,rhythm_frontend::endpoints().real.node)));
}
void aubio_pair_acf_parity(ComparisonArguments args,const QDir& directory,const SharingResult& external) {
    using Arm=full_comparison::AubioAcfArm;
    args.output=directory.filePath("automatic");
    const auto automatic=run_sharing_composition(args,48000,sharing_composition(48000,false,Arm::Automatic));
    SharingChecks checks;
    sharing_pcm(automatic.report,534000,"automatic",checks);
    checks.expect(external.report.value("input_sha256")==automatic.report.value("input_sha256"),"pair","Same accepted PCM");
    checks.expect(external.ports.size()==60 && automatic.ports.size()==60,"pair","Same sixty required receiver ports");
    verify_sharing_coverage(automatic,"automatic",checks);
    verify_sharing_work(automatic,false,"automatic",checks);
    checks.expect(sharing_calls(external.report,13032)>0 && !sharing_calls(automatic.report,13032),
        "pair","Automatic Aubio omits the private per-window correlation stage");
    verify_sharing_rows(external,automatic,checks);
    check(checks.passed,"Aubio automatic due-only ACF preserves exact raw parity");
    std::printf("AUBIO_PAIR_ACF_PARITY ports=%zu raw_samples=534000\n",automatic.ports.size());
}
void isolate_family(full_comparison::Composition& composition,std::string_view family,bool observer) {
    std::erase_if(composition.methods,[&](const auto& method){return method.family!=family;});
    check(composition.methods.size()==1,"Exact declared single consumer in the private session");
    composition.configuration.aubio_btrack_pair=false;
    if(!observer){composition.observer={};composition.configuration.observer=false;}
    composition.graph.graph=isolated(std::move(composition.graph.graph),sharing_ports(composition));
    verify_sharing_topology(composition.graph.graph,false);
    check(composition.analysis_frame.node==frame_marker && composition.analysis_frame.port==0,
        "Each private graph publishes its actual prepared frame marker");
}
constexpr std::array separated_roles{"aubio-observer","btrack"};
std::array<SharingResult,2> run_separated_arm(const ComparisonArguments& args,std::uint32_t rate,const QDir& directory) {
    auto primary=sharing_composition(rate,false),secondary=primary;
    isolate_family(primary,"aubio",true);isolate_family(secondary,"btrack",false);
    std::array<SharingResult,2> results;
    results[0].ports=sharing_capture(primary,rate);results[1].ports=sharing_capture(secondary,rate);
    const auto left=directory.filePath(separated_roles[0]),right=directory.filePath(separated_roles[1]);
    check(run_split_comparison(args,{{
        {std::move(primary),left,{collect,collect_history,&results[0].ports}},
        {std::move(secondary),right,{collect,collect_history,&results[1].ports}}}})==0,
        "Both separately prepared sessions finish one common decoder input");
    results[0].report=sharing_report(left);results[1].report=sharing_report(right);
    return results;
}
QJsonObject comparable_stream(QJsonObject stream) {
    QJsonArray frames;
    for(const auto value:stream.value("frames").toArray()){
        auto frame=value.toObject();
        frame.remove("commit_observed_monotonic_nanoseconds");
        frames.append(frame);
    }
    stream.insert("frames",frames);
    return stream;
}
void verify_separated_role(const SharingResult& shared,const SharingResult& lane,unsigned index,SharingChecks& checks) {
    const auto scope=index==0?"Aubio/A1":"BTrack";
    sharing_pcm(lane.report,534000,scope,checks);
    verify_sharing_coverage(lane,scope,checks);
    const auto input=lane.report.value("input_feeder").toObject();
    const auto resources=lane.report.value("process_resources");
    const auto front=rhythm_frontend::endpoints();
    const auto windows=sharing_calls(shared.report,front.real.node);
    const auto w=sharing_view(lane,{frame_marker,0});
    checks.expect(input.value("session_index").toInt(-1)==int(index) && input.value("session_complete").toBool() &&
        lane.report.value("input_sha256")==shared.report.value("input_sha256"),scope,"Exact own completed source and session receipt");
    checks.expect(index==0?(input.value("shared_input_packet_bytes").toInt()==4096*sizeof(float) && resources.isObject()):
        (input.value("shared_input_packet_bytes").isNull() && resources.isNull()),scope,"One shared input buffer and one process measurement");
    checks.expect(w && qint64(w->count)==windows && sharing_calls(lane.report,front.real.node)==windows &&
        sharing_calls(lane.report,front.magnitude.node)==2*windows &&
        sharing_calls(lane.report,front.pcm.node)==131,scope,"Each private frontend prep consumes the whole source and local W");
    const auto a1=sharing_calls(lane.report,quantized_row);
    checks.expect(a1==(index==0?windows:0),scope,"Compact history computation remains with its original Broadband and Note views");
    const auto own=lane.report.value("streams").toArray(),reference=shared.report.value("streams").toArray();
    checks.expect(own.size()==1 && reference.size()==2 && comparable_stream(own[0].toObject())==comparable_stream(reference[index].toObject()),
        scope,"Actual projected publications, availability, timestamps and events equal the shared role");
}
void verify_separated_ports(const SharingResult& shared,const std::array<SharingResult,2>& lanes,SharingChecks& checks) {
    std::set<std::pair<NodeId,PortId>> observed;
    for(const auto& lane:lanes)for(const auto& port:lane.ports){
        const auto original=sharing_view(shared,port.port);
        checks.expect(original,"pair","Every private endpoint has an exact shared logical counterpart");
        if(original)verify_sharing_port(*original,port,checks);
        observed.emplace(port.port.node,port.port.port);
    }
    checks.expect(observed.size()==shared.ports.size() &&
        lanes[0].ports.size()+lanes[1].ports.size()==shared.ports.size()+1,
        "pair","Complete shared endpoint union and two independently published window markers");
}
void frontend_separated_parity(const ComparisonArguments& args,const QDir& directory,const SharingResult& shared) {
    const auto lanes=run_separated_arm(args,48000,directory);
    SharingChecks checks;
    for(unsigned i=0;i<lanes.size();++i)verify_separated_role(shared,lanes[i],i,checks);
    verify_separated_ports(shared,lanes,checks);
    check(checks.passed,"Shared/Separate full canonical frontend parity");
    std::printf("FRONTEND_SEPARATED_PARITY ports=%zu raw_samples=534000 windows_each=%lld\n",shared.ports.size(),
        static_cast<long long>(sharing_calls(shared.report,rhythm_frontend::endpoints().real.node)));
}
enum class FrontendCheck { All, Sharing, Separated, AubioAcf };
std::optional<FrontendCheck> frontend_mode(std::string_view option) {
    if(option=="--frontend-parity")return FrontendCheck::All;
    if(option=="--frontend-sharing-parity")return FrontendCheck::Sharing;
    if(option=="--frontend-separated-parity")return FrontendCheck::Separated;
    if(option=="--aubio-pair-acf-parity")return FrontendCheck::AubioAcf;
    return std::nullopt;
}
void frontend_parity(FrontendCheck mode) {
    QTemporaryDir temporary;
    check(temporary.isValid(),"Isolated frontend parity directory");
    const QDir directory(temporary.path());
    ComparisonArguments args;
    args.synthetic=true;
    args.synthetic_seconds=11.125;
    args.serial_oracle=true;
    args.output=directory.filePath("shared");
    const auto shared=run_sharing_arm(args,48000,false);
    SharingChecks checks;
    sharing_pcm(shared.report,534000,"shared",checks);
    verify_sharing_coverage(shared,"shared",checks);
    verify_sharing_work(shared,false,"shared",checks);
    check(checks.passed,"Shared frontend with per-window Aubio autocorrelation covers the exact source and endpoints");
    if(mode==FrontendCheck::All || mode==FrontendCheck::Sharing)frontend_sharing_parity(args,directory,shared);
    if(mode==FrontendCheck::All || mode==FrontendCheck::Separated)frontend_separated_parity(args,directory,shared);
    if(mode==FrontendCheck::All || mode==FrontendCheck::AubioAcf)aubio_pair_acf_parity(args,directory,shared);
}
QJsonArray sharing_trace(std::span<const PublicationDigest> rows) {
    QJsonArray result;
    for(const auto& row:rows){
        auto item=digest_json(row,row.checkpoints.back());
        QJsonArray checkpoints;
        for(const auto value:row.checkpoints)checkpoints.append(QString::number(qulonglong(value)));
        item.insert("checkpoints",checkpoints);result.append(item);
    }
    return result;
}
QJsonObject sharing_port_receipt(const Observed& port) {
    const auto normal=std::span(port.publications).first(port.count);
    const auto history=std::span(port.history).first(port.history_count);
    return {{"node",port.port.node},{"port",port.port.port},{"available",qint64(port.available)},
        {"mature_nonzero",qint64(port.mature_nonzero)},{"history_rows",qint64(port.history_rows)},
        {"content_digest",QString::number(qulonglong(port.hash))},{"lineage_digest",QString::number(qulonglong(port.lineage))},
        {"history_digest",QString::number(qulonglong(port.history_hash))},
        {"publications",sharing_trace(normal)},{"history",sharing_trace(history)}};
}
void write_sharing_receipt(const ComparisonArguments& args,const SharingResult& arm,const char* scope,qint64 accepted) {
    QJsonArray ports;std::size_t row_capacity_bytes=0;
    for(const auto& port:arm.ports){
        ports.append(sharing_port_receipt(port));
        row_capacity_bytes+=(port.publications.capacity()+port.history.capacity())*sizeof(PublicationDigest);
    }
    const auto execution=arm.report.value("telemetry").toObject().value("execution_context").toObject();
    const QJsonObject receipt{{"schema","comparison-frontend-sharing-proof.v1"},{"arm",scope},
        {"process_id",execution.value("process_id")},{"input_sha256",arm.report.value("input_sha256")},
        {"processing_graph_sha256",arm.report.value("processing_graph_sha256")},{"accepted_source_samples",accepted},
        {"analysis_windows",sharing_calls(arm.report,rhythm_frontend::endpoints().real.node)},
        {"owned_audit_row_capacity_bytes",qint64(row_capacity_bytes)},{"ports",ports}};
    const auto bytes=QJsonDocument(receipt).toJson(QJsonDocument::Compact);
    QFile file(QDir(args.output).filePath("sharing-proof.json"));
    check(file.open(QIODevice::WriteOnly|QIODevice::NewOnly) && file.write(bytes)==bytes.size() && file.flush(),
        "Retain the ordered raw endpoint receipt in the same process as the original input");
}
ComparisonArguments rock_arguments(const char* wave,const char* output) {
    ComparisonArguments args;args.input=QString::fromLocal8Bit(wave);args.output=QString::fromLocal8Bit(output);
    args.track_id="MusicDelta_Rock";args.maximum_seconds=12.;args.serial_oracle=true;
    return args;
}
ComparisonArguments rock_sharing_arguments(int argc,char** argv) {
    check(argc==5,"Supply shared|separate, original.wav and fresh-output-folder");
    const std::string_view arm_name{argv[2]};
    check(arm_name=="shared" || arm_name=="separate","Explicit comparison arm");
    return rock_arguments(argv[3],argv[4]);
}
void aubio_acf_arm(int argc,char** argv) {
    check(argc==5 || (argc==6 && std::string_view(argv[5])=="--comparison-aubio-context-timing"),
        "Supply s1|s2|s3, original.wav and fresh-output-folder with optional Aubio context timing");
    const std::string_view mode{argv[2]};
    check(mode=="s1" || mode=="s2" || mode=="s3","Explicit Aubio correlation arm");
    auto args=rock_arguments(argv[3],argv[4]);
    args.causal_metrics=args.aubio_context_timing=argc==6;
    check(!QDir(args.output).exists(),"A correlation arm requires a fresh output directory");
    using Arm=full_comparison::AubioAcfArm;
    const auto arm=mode=="s1"?Arm::EveryWindow:mode=="s2"?Arm::DueOnly:Arm::Progressive;
    auto composition=sharing_composition(44100,false,arm);
    const auto result=run_sharing_composition(args,44100,std::move(composition));
    SharingChecks checks;
    const auto accepted=sharing_pcm(result.report,529200,argv[2],checks);
    verify_sharing_coverage(result,argv[2],checks);verify_sharing_work(result,false,argv[2],checks);
    check(checks.passed,"Single completed Aubio arm with unchanged raw output scope");
    write_sharing_receipt(args,result,argv[2],accepted);
}
void frontend_sharing_arm(int argc,char** argv) {
    const auto args=rock_sharing_arguments(argc,argv);
    const std::string_view arm_name{argv[2]};
    const auto result=run_sharing_arm(args,44100,arm_name=="separate");
    SharingChecks checks;
    const auto accepted=sharing_pcm(result.report,529200,argv[2],checks);
    verify_sharing_coverage(result,argv[2],checks);verify_sharing_work(result,arm_name=="separate",argv[2],checks);
    check(checks.passed,"Single-arm exact extent and required-output scope");
    write_sharing_receipt(args,result,argv[2],accepted);
}
void verify_rock_separated_lane(const SharingResult& lane,unsigned index,SharingChecks& checks) {
    const auto scope=separated_roles[index];
    verify_sharing_coverage(lane,scope,checks);
    const auto input=lane.report.value("input_feeder").toObject();
    const auto front=rhythm_frontend::endpoints();
    const auto marker=sharing_view(lane,{frame_marker,0});
    const auto history=sharing_view(lane,{compact_history,0});
    checks.expect(input.value("session_index").toInt(-1)==int(index) && input.value("session_complete").toBool(),
        scope,"Private session owns its complete ingress and reports under its declared role");
    checks.expect(marker && marker->count==714 && sharing_calls(lane.report,front.pcm.node)==130 &&
        sharing_calls(lane.report,front.real.node)==714 && sharing_calls(lane.report,front.magnitude.node)==1428,
        scope,"Each complete spectral graph consumes and frames the original RAW prefix");
    checks.expect(index==0?(history && history->history_rows==714 && sharing_calls(lane.report,quantized_row)==714):!history,
        scope,"Only the primary actual A1 branch owns the complete compact history");
    const auto streams=lane.report.value("streams").toArray();
    const auto frames=streams.isEmpty()?QJsonArray{}:streams[0].toObject().value("frames").toArray();
    checks.expect(streams.size()==1 && frames.size()==714 &&
        std::any_of(frames.begin(),frames.end(),[](const auto frame){return !frame.toObject().value("beats").toArray().isEmpty();}),
        scope,"The declared rhythm method produces real publications and beats");
}
void frontend_separated_arm(int argc,char** argv) {
    auto args=rock_sharing_arguments(argc,argv);
    if(std::string_view(argv[2])=="shared"){frontend_sharing_arm(argc,argv);return;}
    const QDir output(args.output);
    check(!output.exists(),"A fully separate arm requires a fresh output directory");
    const auto lanes=run_separated_arm(args,44100,output);
    SharingChecks checks;
    for(unsigned i=0;i<lanes.size();++i){
        sharing_pcm(lanes[i].report,529200,separated_roles[i],checks);
        verify_rock_separated_lane(lanes[i],i,checks);
    }
    check(checks.passed,"Both private Sessions reach the exact source extent and scope");
    for(unsigned i=0;i<lanes.size();++i){
        args.output=output.filePath(separated_roles[i]);
        write_sharing_receipt(args,lanes[i],argv[2],529200);
    }
}
}
void* operator new(std::size_t size) {++allocations;if(auto* memory=std::malloc(size?size:1))return memory;throw std::bad_alloc();}
void operator delete(void* memory) noexcept {std::free(memory);}
void operator delete(void* memory,std::size_t) noexcept {std::free(memory);}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete[](void* memory) noexcept {std::free(memory);}
void operator delete[](void* memory,std::size_t) noexcept {std::free(memory);}
int main(int argc,char** argv) {
    const auto mode=argc>1?std::string_view(argv[1]):std::string_view{};
    if(const auto check_mode=argc==2?frontend_mode(mode):std::nullopt){
        QCoreApplication app(argc,argv);frontend_parity(*check_mode);return 0;
    }
    if(mode=="--aubio-acf-arm"){
        QCoreApplication app(argc,argv);aubio_acf_arm(argc,argv);return 0;
    }
    if(mode=="--frontend-separated-arm"){
        QCoreApplication app(argc,argv);frontend_separated_arm(argc,argv);return 0;
    }
    if(mode=="--frontend-sharing-arm"){
        QCoreApplication app(argc,argv);frontend_sharing_arm(argc,argv);return 0;
    }
    const bool apply_only=argc==2 && mode=="--apply-only";
    if(argc!=1 && !apply_only){
        std::fprintf(stderr,"Unknown FullComparison test mode: %s\n",argv[1]);
        return 2;
    }
    check(desktop::ComputeWorkers::initialize_current_thread(),"serial oracle uses the declared worker numerical environment");
    if(apply_only) {
        auto composition=full_comparison::make();const auto graph=composition.graph.finish();const auto pcm=signal(48000,4.5);
        apply_progress(graph,endpoints(composition),pcm,201600,
            {composition.frontend.real.node,composition.frontend.real.port},{composition.analysis_frame.node,composition.analysis_frame.port});return 0;
    }
    source_boundaries();
    ready_tempogram_equivalence();
    scenario({},8.4,true);
    rhythm_frontend::Profile alternate;alternate.hop_samples=450;alternate.grid_refresh_seconds=.125;scenario(alternate,.4,false);
    alternate.hop_samples=601;alternate.grid_refresh_seconds=.17;scenario(alternate,.4,false);
    full_comparison::Config invalid;invalid.frontend.hop_samples=0;
    bool rejected=false;try{full_comparison::make(invalid);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"Invalid profile rejected before graph mutation");return 0;
}
