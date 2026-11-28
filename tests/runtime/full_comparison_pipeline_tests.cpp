// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include <desktop/compute_workers.h>
#include <graph_core/graph_lifecycle.h>
#include <atomic>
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
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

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
};
struct Observed {
    PortIdentity port;
    std::uint64_t hash=1469598103934665603ULL,count=0,available=0,lineage=1469598103934665603ULL,history_hash=1469598103934665603ULL,history_count=0,mature_nonzero=0;
    bool causal=false,trace_history=false;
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
void collect_history(void* user,const NumericHistoryRowView& event){
    auto& values=*static_cast<std::vector<Observed>*>(user);
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& value){return value.port==event.endpoint.identity;});
    if(found==values.end())return;
    PublicationDigest scratch;auto& trace=receipt(found->history,found->history_count,scratch);
    record_stamp(trace,event.endpoint);
    ++found->history_count;mix(found->history_hash,unsigned(event.event));mix(found->history_hash,event.capacity);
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
void collect(void* user,const NumericPortFrameView& event) {
    auto& values=*static_cast<std::vector<Observed>*>(user);
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& value){return value.port==event.identity;});
    if(found==values.end())return;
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
bool include_ancestors(const NumericProcessingGraph& graph,std::set<NodeId>& retained) {
    const auto before=retained.size();
    for(const auto& edge:graph.edges)if(retained.contains(edge.to))retained.insert(edge.from);
    for(const auto& binding:graph.configuration_bindings)if(retained.contains(binding.to))retained.insert(binding.from);
    for(const auto& node:graph.nodes)if(retained.contains(node.id) && node.clock_node>=0)retained.insert(node.clock_node);
    return retained.size()!=before;
}
NumericProcessingGraph isolated(NumericProcessingGraph graph,const std::vector<Observed>& outputs) {
    std::set<NodeId> retained;for(const auto& output:outputs)retained.insert(output.port.node);
    while(include_ancestors(graph,retained)){}
    std::erase_if(graph.nodes,[&](const auto& node){return !retained.contains(node.id);});
    std::erase_if(graph.edges,[&](const auto& edge){return !retained.contains(edge.from) || !retained.contains(edge.to);});
    std::erase_if(graph.configuration_bindings,[&](const auto& binding){return !retained.contains(binding.from) || !retained.contains(binding.to);});return graph;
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
class Run {
    NumericRuntimeProfile profile_=offline_research_profile({});
    std::shared_ptr<const PreparedGraph> graph_;
    std::unique_ptr<RuntimeContext> context_;
    NumericContract source_;
    std::vector<float> packet_;
    std::size_t processed_=0;
    std::uint64_t sequence_=0;
    desktop::ComputeWorkers* workers_=nullptr;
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
    }
    void feed(std::span<const float> values,bool discontinuity=false) {
        std::copy(values.begin(),values.end(),packet_.begin());
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;stamp.sequence=stamp.source_sequence=++sequence_;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(processed_);stamp.sample_count=values.size();stamp.has_sample_interval=true;stamp.discontinuity=!processed_ || discontinuity;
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
            const auto status=graph_->process_numeric_ports(1,frame,*context_,{1,1},{collect,collect,collect_history,&observed});
            if(status!=Status::would_block || !workers_)return status;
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
        check(graph_->advance_unavailable_source(1,stamp,*context_,{1,1},{collect,collect,collect_history,&observed})==Status::ok,"Complete graph advances known-clock typed silence");
        check(allocations==before,"Complete graph unavailable-source progression does not allocate");processed_+=count;
    }
    void clear() {graph_->clear_ingress(1,*context_);}
    void commit_tasks() {
        const auto before=allocations.load();
        check(graph_->commit_ready_tasks(*context_,{1,1},{collect,collect,collect_history,&observed})==Status::ok,"Owner commits queued tempogram results");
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
void ready_tempogram_equivalence() {
    constexpr std::size_t packet_samples=4096;
    auto composition=full_comparison::make();
    const auto graph=composition.graph.finish();
    const auto outputs=declared_endpoints(graph,composition.configuration.frontend.sample_rate);
    const auto pcm=signal_samples(composition.configuration.source_rate,std::size_t(composition.configuration.source_rate)*12);
    const auto real=librosa_rhythm::endpoints().fourier_real;
    const PortIdentity fourier{real.node,real.port};
    Run sequential(graph,outputs,packet_samples,nullptr,1,composition.analysis_frame.node);
    sequential.input(pcm,packet_samples);
    require_method_ports(sequential,composition);
    QJsonArray modes{mature_mode(sequential,"serial",fourier)};
    for(const auto budget:{1u,2u,4u}){
        desktop::ComputeWorkers workers(budget);
        Run offloaded(graph,outputs,packet_samples,&workers,budget,composition.analysis_frame.node);
        offloaded.execution_inventory(graph,budget);
        offloaded.input(pcm,packet_samples);
        check(offloaded.available(fourier)>0,"Generic owner commit publishes Fourier output");
        // Match every method/output payload, dtype/geometry, coordinates, status,
        // sample interval, source lineage and per-output publication ordering.
        mature_equal(sequential.observed,offloaded.observed,budget,graph,composition);
        modes.append(mature_mode(offloaded,QString::number(budget),fourier));
        const auto frames=offloaded.statistics(composition.analysis_frame.node);
        const auto fft=offloaded.statistics(composition.frontend.real.node);
        check(fft.calls==frames.produced,"Generic parallel graph computes shared PCM FFT once per frame");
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
}
void* operator new(std::size_t size) {++allocations;if(auto* memory=std::malloc(size?size:1))return memory;throw std::bad_alloc();}
void operator delete(void* memory) noexcept {std::free(memory);}
void operator delete(void* memory,std::size_t) noexcept {std::free(memory);}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete[](void* memory) noexcept {std::free(memory);}
void operator delete[](void* memory,std::size_t) noexcept {std::free(memory);}
int main(int argc,char** argv) {
    check(desktop::ComputeWorkers::initialize_current_thread(),"serial oracle uses the declared worker numerical environment");
    if(argc>1 && std::string_view(argv[1])=="--apply-only") {
        auto composition=full_comparison::make();const auto graph=composition.graph.finish();const auto pcm=signal(48000,4.5);
        apply_progress(graph,endpoints(composition),pcm,201600,
            {composition.frontend.real.node,composition.frontend.real.port},{composition.analysis_frame.node,composition.analysis_frame.port});return 0;
    }
    source_boundaries();
    ready_tempogram_equivalence();
    const bool quick=argc>1;scenario({},quick?.4:8.4,!quick);
    rhythm_frontend::Profile alternate;alternate.hop_samples=450;alternate.grid_refresh_seconds=.125;scenario(alternate,.4,false);
    alternate.hop_samples=601;alternate.grid_refresh_seconds=.17;scenario(alternate,.4,false);
    full_comparison::Config invalid;invalid.frontend.hop_samples=0;
    bool rejected=false;try{full_comparison::make(invalid);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"Invalid profile rejected before graph mutation");return 0;
}
