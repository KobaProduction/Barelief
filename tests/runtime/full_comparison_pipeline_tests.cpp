// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include "research_profile.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <source_location>
#include <stdexcept>
#include <new>

namespace {
using namespace signal_contracts;using namespace dataflow_runtime;using namespace domain;
std::size_t allocations=0;
void check(bool value,const char* message,std::source_location where=std::source_location::current()) {
    if(!value){std::fprintf(stderr,"FAIL FullComparison %u: %s\n",where.line(),message);std::exit(1);}
}
struct Observed {PortIdentity port;std::uint64_t hash=1469598103934665603ULL,count=0,available=0,lineage=1469598103934665603ULL;};
void mix(std::uint64_t& hash,std::uint64_t value) {hash=(hash^value)*1099511628211ULL;}
void payload_hash(std::uint64_t& hash,const NumericView& view) {
    mix(hash,view.actual[0]);mix(hash,view.actual[1]);
    for(const auto axis:view.coordinates.axes)for(const auto byte:axis)mix(hash,std::to_integer<unsigned char>(byte));
    const auto rows=view.contract->shape.rank==Rank::Scalar?1:view.actual[0];
    const auto columns=view.contract->shape.rank==Rank::Matrix?view.actual[1]:1;
    for(std::size_t i=0;i<rows;++i)for(std::size_t j=0;j<columns;++j){std::uint64_t value=0;
        check(load_bits(view,{0,i,j},view.contract->dtype,value)==Status::ok,"Read every actual public value");mix(hash,value);}
}
std::vector<Observed> endpoints(const full_comparison::Composition& c,std::string_view family={}) {
    std::vector<Observed> result;
    for(const auto& method:c.methods)if(family.empty() || method.family==family)for(const auto& output:method.outputs){
        const PortIdentity port{output.port.node,output.port.port};
        if(std::none_of(result.begin(),result.end(),[&](const auto& item){return item.port==port;}))result.push_back({port});}
    return result;
}
void collect(void* user,const NumericPortFrameView& event) {
    auto& values=*static_cast<std::vector<Observed>*>(user);
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& value){return value.port==event.identity;});
    if(found==values.end())return;
    ++found->count;mix(found->hash,unsigned(event.status));mix(found->hash,event.frame.stamp.available);
    mix(found->hash,event.frame.stamp.sequence);mix(found->hash,event.frame.stamp.producer_epoch);mix(found->hash,event.frame.stamp.generation);
    const auto& stamp=event.frame.stamp;
    for(const auto field:{stamp.epoch,stamp.graph_revision,std::uint64_t(stamp.timestamp_ticks),std::uint64_t(stamp.sample_begin),stamp.sample_count,
                         std::uint64_t(stamp.has_sample_interval),std::uint64_t(stamp.discontinuity)})mix(found->hash,field);
    mix(found->lineage,found->hash);mix(found->lineage,stamp.source_sequence);
    if(event.status==Status::ok && event.frame.stamp.available){++found->available;payload_hash(found->hash,std::get<NumericView>(event.frame.payload));}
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
public:
    std::vector<Observed> observed;
    Run(const NumericProcessingGraph& definition,std::vector<Observed> outputs,std::size_t packet,
        ReadyTaskExecutor* executor=nullptr,NodeId ready_node=-1):packet_(4096),observed(std::move(outputs)) {
        profile_.ready_task_node=ready_node;
        profile_.ready_task_executor=executor;
        profile_.ready_task_slots=ReadyTaskQueue::maximum_slots;
        check(PreparedGraph::prepare_numeric(definition,profile_,graph_,context_)==Status::ok,"Prepare joint or isolated actual graph");
        source_=std::get<NumericContract>(*graph_->port_contract(1,PortDirection::Output,0));check(packet<=packet_.size(),"Prepared packet bound");
    }
    void feed(std::span<const float> values,bool discontinuity=false) {
        std::copy(values.begin(),values.end(),packet_.begin());
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;stamp.sequence=stamp.source_sequence=++sequence_;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(processed_);stamp.sample_count=values.size();stamp.has_sample_interval=true;stamp.discontinuity=!processed_ || discontinuity;
        const PlaneLayout plane{0,{sizeof(float),0}};const NumericView view{&source_,std::as_bytes(std::span(packet_)),{&plane,1},{values.size(),1}};
        const auto before=allocations;
        const auto status=graph_->process_numeric_ports(1,{stamp,view},*context_,{1,1},{collect,nullptr,nullptr,&observed});
        check(allocations==before,"Composed processing and synchronous public collector do not allocate C++ storage");
        if(status!=Status::ok){std::fprintf(stderr,"process status=%u processed=%zu\n",unsigned(status),processed_);
            for(const auto& node:graph_->numeric_definition()->nodes){const auto stats=graph_->node_stats(node.id,*context_);
                if(stats && stats->errors)std::fprintf(stderr,"error node=%d kind=%s errors=%llu\n",node.id,node.kind.c_str(),static_cast<unsigned long long>(stats->errors));}}
        check(status==Status::ok,"All active families process actual PCM");processed_+=values.size();
    }
    void input(std::span<const float> values,std::size_t packet) {
        for(std::size_t i=0;i<values.size();i+=packet)feed(values.subspan(i,std::min(packet,values.size()-i)));
    }
    void clone_state() {context_=std::make_unique<RuntimeContext>(*context_);}
    void advance(std::size_t count) {
        FrameStamp stamp;stamp.epoch=stamp.producer_epoch=stamp.generation=stamp.graph_revision=1;stamp.sequence=1;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(processed_);stamp.sample_count=count;stamp.has_sample_interval=true;
        const auto before=allocations;
        check(graph_->advance_unavailable_source(1,stamp,*context_,{1,1},{collect,nullptr,nullptr,&observed})==Status::ok,"Complete graph advances known-clock typed silence");
        check(allocations==before,"Complete graph unavailable-source progression does not allocate");processed_+=count;
    }
    void clear() {graph_->clear_ingress(1,*context_);}
    void commit_tasks() {
        const auto before=allocations;
        check(graph_->commit_ready_tasks(*context_,{1,1},{collect,nullptr,nullptr,&observed})==Status::ok,"Owner commits queued tempogram results");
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
struct DeferredTempogram final:ReadyTaskExecutor {
    std::shared_ptr<ReadyTaskQueue> queue;
    std::size_t committed=0;
    void ready(ReadyTaskQueue& available) noexcept override {queue=available.lease();}
    void completed() noexcept override {}
    void trace(ReadyTaskEvent event,const ReadyTaskIdentity&) noexcept override {
        if(event==ReadyTaskEvent::Commit)++committed;
    }
};
void ready_tempogram_equivalence() {
    constexpr std::size_t packet_samples=4096,packet_count=4;
    auto composition=full_comparison::make();
    const auto graph=composition.graph.finish();
    const auto outputs=endpoints(composition,"librosa");
    const auto pcm=signal_samples(composition.configuration.source_rate,packet_count*packet_samples);
    const auto real=librosa_rhythm::endpoints().fourier_real;
    const PortIdentity fourier{real.node,real.port};
    Run sequential(graph,outputs,packet_samples);
    sequential.input(pcm,packet_samples);
    DeferredTempogram deferred;
    Run offloaded(graph,outputs,packet_samples,&deferred,composition.ready_tempogram);
    offloaded.input(pcm,packet_samples);
    check(deferred.queue && !deferred.queue->empty() && offloaded.available(fourier)==0,"PCM proceeds while workers retain queued snapshots without publishing");
    while(deferred.queue->run_one()){}
    check(offloaded.available(fourier)==0,"Worker completion alone publishes no borrowed view");
    offloaded.commit_tasks();
    check(deferred.queue->empty() && deferred.committed==2,"EOF drain commits both independent batches on the owner");
    check(offloaded.available(fourier)>0,"Owner commit publishes the subscribed Fourier-real output");
    equal(sequential.observed,offloaded.observed,true);
    const auto frames=offloaded.statistics(composition.analysis_frame.node);
    const auto fft=offloaded.statistics(composition.frontend.real.node);
    check(fft.calls==frames.produced,"Ready tempogram shares exactly one PCM FFT per frame");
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
