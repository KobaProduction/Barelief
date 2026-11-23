#include <dataflow_runtime/runtime.h>
#include <domain/numeric/contracts.h>
#include <array>
#include <cstdio>

namespace {
using namespace dataflow_runtime;
using namespace signal_contracts;
using namespace domain;
class Hooks final:public ReadyTaskExecutor {
public:
    unsigned wakes=0,completions=0;
    std::array<ReadyTaskEvent,12> events{};
    std::size_t count=0;
    void ready(ReadyTaskQueue&) noexcept override {++wakes;}
    void completed() noexcept override {++completions;}
    void trace(ReadyTaskEvent event,const ReadyTaskIdentity&) noexcept override {
        if(count<events.size())events[count++]=event;
    }
};
struct Work {
    ReadyTaskQueue& queue;
    bool nested_completion=false;
    bool ran_second=false;
    static void first(void* value) noexcept {
        auto& self=*static_cast<Work*>(value);
        self.nested_completion=self.queue.run_one() && !self.queue.next_completed();
    }
    static void second(void* value) noexcept {static_cast<Work*>(value)->ran_second=true;}
};

bool fifo_publication_after_out_of_order_completion() {
    Hooks hooks;
    ReadyTaskQueue queue(2,hooks);
    Work work{queue};
    ReadyTaskIdentity first,second;
    first.stamp.sequence=10;
    second.stamp.sequence=11;
    queue.submit(*queue.next_slot(),first,Work::first,&work);
    queue.submit(*queue.next_slot(),second,Work::second,&work);
    if(queue.next_slot() || !queue.run_one() || !work.nested_completion || !work.ran_second)return false;
    const auto head=queue.next_completed();
    if(!head || queue.identity(*head).stamp.sequence!=10)return false;
    queue.release(*head,true);
    const auto tail=queue.next_completed();
    if(!tail || queue.identity(*tail).stamp.sequence!=11)return false;
    queue.release(*tail,false);
    return queue.empty() && queue.available()==2 && hooks.wakes==2 && hooks.completions==2 &&
        hooks.events[6]==ReadyTaskEvent::Commit && hooks.events[7]==ReadyTaskEvent::Discard;
}

class Echo final:public PreparedNumericOperation {
public:
    std::unique_ptr<PreparedNumericOperation> clone() const override {return std::make_unique<Echo>();}
    Status copy_state_from(const PreparedNumericOperation&) noexcept override {return Status::ok;}
    void reset() noexcept override {}
    bool owned_resources(ProcessingResources& out) const noexcept override {out={sizeof(Echo),0,0,0};return true;}
    Status process(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out,
                   NumericOperationControl) noexcept override {
        float value=0;
        if(load_element(in.front().value,{},value)!=Status::ok)return Status::invalid_argument;
        if(value<0)return Status::overflow;
        auto& output=out.front();
        output.status=store_element(output.value,{},value);
        output.origin=in.front().origin;
        return output.status;
    }
};

class EchoFactory final:public NumericOperationFactory {
public:
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& out) const override {
        NumericOperationPolicy policy;
        policy.inputs={{0,NumericInputUse::Frame,true,ValueDomain::FiniteOnly}};
        policy.stream_input=0;
        policy.offload_independent_batch=true;
        return own_numeric_operation_descriptor(node,std::move(policy),out,this);
    }
    ProcessingSupport assess(const NumericOperationNodeView&,const NumericOperationProfile&) const noexcept override {
        return {true,{sizeof(Echo),0,0,0}};
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor>,const NumericOperationProfile&,
                   std::unique_ptr<PreparedNumericOperation>& out) const override {
        out=std::make_unique<Echo>();
        return Status::ok;
    }
};

NumericRuntimeProfile runtime_profile(Hooks& hooks) {
    NumericRuntimeProfile profile{{8,8,4,8,64,65536,{1,128,1024,8192,64,1024}},
        {{1024*1024,1024*1024,1024*1024,65536},0,4*1024*1024},
        {128,1,1024,1024,1024},{true,true,true}};
    profile.operation_factory=std::make_shared<EchoFactory>();
    profile.ready_task_node=2;
    profile.ready_task_executor=&hooks;
    profile.drop_packet_on_ready_task_overload=true;
    return profile;
}

NumericProcessingGraph echo_graph(const FrameLimits& limits) {
    static constexpr std::array<std::uint32_t,1> mono{0};
    NumericContract contract;
    contract.channel_order=mono;
    contract.clock={"pilot",{1,48000},48000};
    contract.semantic=Semantic::PCM;
    contract.shape={Rank::Vector,{Axis::Sample,Axis::None},{ExtentBounds{1,1},ExtentBounds{}}};
    OwnedProcessingContract owned;
    if(own_processing_contract(contract,limits,limits.max_metadata_bytes,owned)!=Status::ok)return {};
    ConfiguredProcessingNode source{1,"AudioSource",EndpointProcessingParameters{}, {}, {{0,PortDirection::Output,owned},{1,PortDirection::Output,owned}}};
    ConfiguredProcessingNode echo{2,"mir.test.echo",TransformProcessingParameters{},
        {{0,PortDirection::Input,owned}},{{0,PortDirection::Output,owned}}};
    return {"pilot",{}, {source,echo},{{1,2,1,0}}};
}

struct Output {
    float value=0;
    bool discontinuity=false;
    std::size_t count=0,unavailable=0;
    static void next(void* user,const NumericPortFrameView& frame) {
        if(frame.identity.node!=2)return;
        auto& self=*static_cast<Output*>(user);
        if(!frame.frame.stamp.available){++self.unavailable;return;}
        if(frame.status!=Status::ok)return;
        if(load_element(std::get<NumericView>(frame.frame.payload),{},self.value)!=Status::ok)return;
        self.discontinuity=frame.frame.stamp.discontinuity;
        ++self.count;
    }
};

struct RuntimeFixture {
    Hooks hooks;
    NumericRuntimeProfile profile=runtime_profile(hooks);
    NumericProcessingGraph graph=echo_graph(profile.admission.frame);
    GraphExecutor executor{profile};
    Output output;
    NumericRuntimeCallbacks callbacks{Output::next,nullptr,nullptr,&output};
    graph_core::PreparedExecution candidate;
    bool prepare() {
        const auto status=executor.prepare_numeric(graph,{profile.admission,profile.resources},candidate);
        if(status!=Status::ok)std::fprintf(stderr,"Ready-task fixture prepare status=%u\n",unsigned(status));
        return status==Status::ok;
    }
    Status push(std::uint64_t sequence,float value,PortId port=1,std::uint64_t producer=1,bool available=true) {
        const auto contract=std::get<NumericContract>(graph.nodes[0].outputs[port].contract.view());
        const PlaneLayout plane{0,{sizeof(float),0}};
        FrameStamp stamp;
        stamp.sequence=stamp.source_sequence=sequence;
        stamp.generation=1;stamp.producer_epoch=producer;
        stamp.has_sample_interval=true;
        stamp.sample_begin=std::int64_t(sequence)-1;
        stamp.sample_count=1;
        stamp.timestamp_ticks=stamp.sample_begin;
        stamp.available=available;
        const auto bytes=available?std::as_bytes(std::span(&value,1)):std::span<const std::byte>{};
        const NumericView payload{&contract,bytes,std::span(&plane,1),{1,1}};
        const auto result=executor.process_numeric_ports(1,port,{stamp,payload},{1,1},callbacks);
        value=-99;
        return result;
    }
    bool drain() {
        auto* queue=executor.context()->ready_task_queue();
        if(!queue)return false;
        while(queue->run_one()){}
        return executor.commit_ready_tasks({1,1},callbacks)==Status::ok && queue->empty();
    }
};

bool graph_publishes_owned_payload_and_fences_apply() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,12)!=Status::ok || run.push(2,24)!=Status::ok || run.output.count)return false;
    if(run.push(1,99,0,2)!=Status::ok || run.executor.context()->dropped_ready_task_packets()!=0)return false;
    if(run.push(3,36)!=Status::would_block || run.executor.context()->dropped_ready_task_packets()!=1)return false;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::would_block || !run.candidate)return false;
    if(!run.drain() || run.output.count!=2 || run.output.value!=24)return false;
    if(run.push(4,48)!=Status::ok || !run.drain() || run.output.count!=3 || !run.output.discontinuity)return false;
    if(run.push(5,60)!=Status::ok)return false;
    run.executor.cancel_ready_tasks();
    return run.drain() && run.output.count==3 && run.executor.apply(std::move(run.candidate))==Status::ok;
}
bool deferred_error_is_separate_from_pcm_drop() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,-1)!=Status::ok)return false;
    const auto* context=run.executor.context();
    if(context->failed_ready_task_commits()!=0 || run.output.count!=0)return false;
    auto* queue=run.executor.context()->ready_task_queue();
    if(!queue->run_one())return false;
    const auto status=run.executor.commit_ready_tasks({1,1},run.callbacks);
    return status==Status::overflow && queue->empty() && context->failed_ready_task_commits()==1 &&
        context->last_ready_task_commit_error()==Status::overflow && context->dropped_ready_task_packets()==0;
}
NumericProcessingGraph concat_graph(const FrameLimits& limits) {
    auto graph=echo_graph(limits);
    auto pair=std::get<NumericContract>(graph.nodes.front().outputs.front().contract.view());
    pair.shape={Rank::Vector,{Axis::Declared,Axis::None},{ExtentBounds{2,2},ExtentBounds{}}};
    pair.semantic=Semantic::Numeric;
    OwnedProcessingContract input;
    if(own_processing_contract(pair,limits,limits.max_metadata_bytes,input)!=Status::ok)return {};
    ConfiguredProcessingNode join{3,"ArrayConcat",TransformProcessingParameters{},
        {{0,PortDirection::Input,input},{1,PortDirection::Input,input}},{}};
    OwnedProcessingContract joined;
    if(array_concat_output_contract(join,joined)!=Status::ok)return {};
    join.outputs={{0,PortDirection::Output,joined}};
    graph.nodes.front().kind="NetworkInput";
    graph.nodes.front().outputs={{0,PortDirection::Output,input}};
    auto right=graph.nodes.front();
    right.id=4;
    graph.nodes[1].inputs[0].contract=graph.nodes[1].outputs[0].contract=joined;
    graph.nodes.push_back(std::move(join));
    graph.nodes.push_back(std::move(right));
    graph.edges={{1,3,0,0},{4,3,0,1},{3,2,0,0}};
    return graph;
}
bool ready_preparation_requires_one_trigger_endpoint() {
    Hooks hooks;
    auto profile=runtime_profile(hooks);
    auto graph=concat_graph(profile.admission.frame);
    if(graph.nodes.empty())return false;
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    auto synchronous=profile;
    synchronous.ready_task_executor=nullptr;
    if(PreparedGraph::prepare_numeric(graph,synchronous,plan,context)!=Status::ok)return false;
    if(PreparedGraph::prepare_numeric(graph,profile,plan,context)!=Status::incompatible_contract)return false;
    graph.edges[1].from=1; // Two lanes, both triggered by the same source port.
    return PreparedGraph::prepare_numeric(graph,profile,plan,context)==Status::ok && context->ready_task_queue();
}
bool product_factors_do_not_increase_frame_cadence() {
    RuntimeFixture run;
    const auto contract=run.graph.nodes.front().outputs[1].contract;
    ConfiguredProcessingNode product{3,"ArrayMultiply",TransformProcessingParameters{},
        {{0,PortDirection::Input,contract},{1,PortDirection::Input,contract},{2,PortDirection::Input,contract}},{}};
    OwnedProcessingContract result;
    if(array_product_output_contract(product,result)!=Status::ok)return false;
    product.outputs={{0,PortDirection::Output,result}};
    run.graph.nodes[1].inputs[0].contract=run.graph.nodes[1].outputs[0].contract=result;
    run.graph.nodes.push_back(std::move(product));
    run.graph.edges={{1,3,1,0},{1,3,1,1},{1,3,1,2},{3,2,0,0}};
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,2)!=Status::ok || !run.drain() || run.output.count!=1 || run.output.value!=8)return false;
    run.graph.edges[2].output_port=0; // An independent coefficient can release retained PCM.
    return run.executor.prepare_numeric(run.graph,{run.profile.admission,run.profile.resources},run.candidate)==
        Status::incompatible_contract && !run.candidate;
}
bool unavailable_markers_do_not_use_worker_slots() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    auto* queue=run.executor.context()->ready_task_queue();
    if(run.push(1,2)!=Status::ok || queue->available()!=1)return false;
    if(run.push(2,0,1,1,false)!=Status::ok || queue->available()!=1 || run.output.unavailable!=1)return false;
    if(!run.drain() || run.output.count!=0)return false;
    return run.push(3,4)==Status::ok && run.drain() && run.output.count==1 && run.output.value==4;
}
}

int main() {
    if(!fifo_publication_after_out_of_order_completion()) {
        std::fputs("ReadyTaskQueue failed to publish completed slots in submission order.\n",stderr);
        return 1;
    }
    if(!graph_publishes_owned_payload_and_fences_apply()) {
        std::fputs("GraphExecutor failed ready-task ownership, overload, or Apply fencing.\n",stderr);
        return 1;
    }
    if(!deferred_error_is_separate_from_pcm_drop()) {
        std::fputs("GraphExecutor conflated deferred commit failure with ingress drop.\n",stderr);
        return 1;
    }
    if(!ready_preparation_requires_one_trigger_endpoint()) {
        std::fputs("Ready preparation did not validate the paired operation's source endpoints.\n",stderr);
        return 1;
    }
    if(!product_factors_do_not_increase_frame_cadence()) {
        std::fputs("ArrayMultiply scheduled factors as frames or admitted independent coefficient ingress.\n",stderr);
        return 1;
    }
    if(unavailable_markers_do_not_use_worker_slots())return 0;
    std::fputs("An unavailable marker consumed a worker slot or let stale output through.\n",stderr);
    return 1;
}
