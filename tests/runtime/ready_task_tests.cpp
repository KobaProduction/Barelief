#include <dataflow_runtime/runtime.h>
#include <domain/numeric/contracts.h>
#include <graph_core/detail/frame_bridge.h>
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

bool stale_notice_cannot_release_reused_completion_credit() {
    Hooks hooks;
    ReadyTaskQueue queue(1,hooks,1,ReadyTaskOrder::Completion);
    Work work{queue};
    queue.submit(*queue.next_slot(),{},Work::second,&work);
    if(!queue.run_one() || !work.ran_second || queue.next_slot())return false;
    const auto old=queue.completion();
    if(!old || !queue.release_completed(*old,true))return false;
    queue.submit(*queue.next_slot(),{},Work::second,&work);
    const auto generation=queue.identity(old->slot).slot_generation;
    if(queue.cancel(old->slot,old->generation)!=ReadyTaskCancel::Unknown || !queue.run_one())return false;
    if(queue.release_completed(*old,false) || queue.next_slot())return false;
    const auto current=queue.completion();
    return current && current->slot==old->slot && current->generation==generation && generation!=old->generation &&
        queue.release_completed(*current,true) && !queue.has_completions() && queue.available()==1;
}

class Echo final:public PreparedNumericOperation {
    bool accumulate_=false;
    float accumulated_=0;
public:
    explicit Echo(bool accumulate=false):accumulate_(accumulate){}
    std::unique_ptr<PreparedNumericOperation> clone() const override {return std::make_unique<Echo>(*this);}
    Status copy_state_from(const PreparedNumericOperation& before) noexcept override {accumulated_=static_cast<const Echo&>(before).accumulated_;return Status::ok;}
    void reset() noexcept override {accumulated_=0;}
    bool owned_resources(ProcessingResources& out) const noexcept override {out={sizeof(Echo),0,0,0};return true;}
    Status process(std::span<const NumericOperationInput> in,std::span<NumericOperationOutput> out,
                   NumericOperationControl) noexcept override {
        float value=0;
        if(load_element(in.front().value,{},value)!=Status::ok)return Status::invalid_argument;
        if(value<0)return Status::overflow;
        if(accumulate_){accumulated_+=value;value=accumulated_;}
        auto& output=out.front();
        output.status=store_element(output.value,{},value);
        output.origin=in.front().origin;
        return output.status;
    }
};

class EchoFactory final:public NumericOperationFactory {
    NumericOperationFailure failure_;
    bool accumulate_;
public:
    explicit EchoFactory(NumericOperationFailure failure=NumericOperationFailure::ResetState,bool accumulate=false):failure_(failure),accumulate_(accumulate){}
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& out) const override {
        NumericOperationPolicy policy;
        policy.execution=execution_capability(ProcessingOperation::Transform);
        policy.arithmetic_failure=failure_;
        if(accumulate_)policy.mode=NumericOperationMode::ContinuingStream;
        policy.inputs={{0,NumericInputUse::Frame,true,ValueDomain::FiniteOnly}};
        policy.stream_input=0;
        policy.offload_independent_batch=!accumulate_;
        return own_numeric_operation_descriptor(node,std::move(policy),out,this);
    }
    ProcessingSupport assess(const NumericOperationNodeView&,const NumericOperationProfile&) const noexcept override {
        return {true,{sizeof(Echo),0,0,0}};
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor>,const NumericOperationProfile&,
                   std::unique_ptr<PreparedNumericOperation>& out) const override {
        out=std::make_unique<Echo>(accumulate_);
        return Status::ok;
    }
};

NumericRuntimeProfile runtime_profile(Hooks& hooks,NumericOperationFailure failure=NumericOperationFailure::ResetState,bool accumulate=false,std::size_t projections=0) {
    NumericRuntimeProfile profile{{8,8,4,8,64,65536,{1,128,1024,8192,64,1024}},
        {{1024*1024,1024*1024,1024*1024,65536},0,4*1024*1024},
        {128,1,1024,1024,1024},{true,true,true}};
    profile.operation_factory=std::make_shared<EchoFactory>(failure,accumulate);
    profile.ready_task_node=2;
    profile.ready_task_executor=&hooks;
    profile.projection_slots=projections;
    if(projections)profile.resources.retained_working_bytes=graph_core::frames::Pool::reservation_bytes(2,{1,128,1024,8192,64,1024}).value_or(SIZE_MAX);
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
    explicit RuntimeFixture(NumericOperationFailure failure=NumericOperationFailure::ResetState,bool accumulate=false,std::size_t projections=0)
        :profile(runtime_profile(hooks,failure,accumulate,projections)){}
    bool prepare() {
        const auto status=executor.prepare_numeric(graph,{profile.admission,profile.resources},candidate);
        if(status!=Status::ok)std::fprintf(stderr,"Ready-task fixture prepare status=%u\n",unsigned(status));
        return status==Status::ok;
    }
    Status push(std::uint64_t sequence,float value,PortId port=1,std::uint64_t producer=1,bool available=true,
                IngressDelivery policy=IngressDelivery::Retryable) {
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
        const auto result=policy==IngressDelivery::Retryable?executor.process_numeric_ports(1,port,{stamp,payload},{1,1},callbacks):
            executor.submit_numeric_ports(1,port,{stamp,payload},{1,1},callbacks,policy).status;
        value=-99;
        return result;
    }
    bool drain() {
        auto* queue=executor.context()->ready_task_queue();
        if(!queue)return false;
        for(unsigned turn=0;executor.has_pending_tasks() && turn<128;++turn) {
            while(queue->run_one()){}
            if(executor.commit_ready_tasks({1,1},callbacks)!=Status::ok)return false;
        }
        return !executor.has_pending_tasks() && queue->empty();
    }
};

namespace frames=graph_core::frames;
struct ProjectionProbe {
    GraphExecutor& executor;
    frames::Pool pool{2,{1,128,1024,8192,64,1024}};
    frames::OwnedFrame retained;
    std::weak_ptr<ProjectionProbe> lifetime;
    frames::PublicationToken token;
    frames::Status admission=frames::Status::invalid_argument,completion=frames::Status::invalid_argument,pressure=frames::Status::invalid_argument;
    frames::ProjectionDisposition disposition=frames::ProjectionDisposition::Publish;
    unsigned accepted=0,projected=0,completed=0;
    bool in_worker=false,wrong_lane=false;
    explicit ProjectionProbe(GraphExecutor& owner):executor(owner){}
    static frames::Status project(void* raw,const frames::PortFrame& event) noexcept {
        auto& self=*static_cast<ProjectionProbe*>(raw);self.wrong_lane|=!self.in_worker;++self.projected;
        return self.pool.retain(event.frame,self.retained);
    }
    static void finish(void* raw,frames::ProjectionResult result) noexcept {
        auto& self=*static_cast<ProjectionProbe*>(raw);self.wrong_lane|=self.in_worker;
        self.completion=result.status;self.disposition=result.disposition;++self.completed;
    }
    static void output(void* raw,const frames::PortFrame& event) {
        if(event.node!=2)return;
        auto& self=*static_cast<ProjectionProbe*>(raw);
        frames::ProjectionRequest request{event,&self,project,nullptr,finish,self.lifetime.lock()};
        self.token=event.publication;self.admission=self.executor.defer_projection(request);
        self.pressure=self.executor.defer_projection(request);
        if(self.admission==frames::Status::ok)++self.accepted;
    }
    frames::Callbacks callbacks() noexcept {return {output,nullptr,nullptr,this};}
    bool step() {
        in_worker=true;executor.context()->ready_task_queue()->run_one();in_worker=false;
        return executor.commit_frames({1,1},callbacks())==frames::Status::ok;
    }
    bool drain() {
        for(unsigned turn=0;executor.has_pending_tasks() && turn<128;++turn)if(!step())return false;
        return !executor.has_pending_tasks();
    }
    bool until_accepted(unsigned count) {
        for(unsigned turn=0;accepted<count && turn<128;++turn)if(!step())return false;
        return accepted==count;
    }
};
bool committed_projection_uses_budget_and_releases_dsp_before_consumers() {
    RuntimeFixture run(NumericOperationFailure::ResetState,false,1);
    auto probe=std::make_shared<ProjectionProbe>(run.executor);probe->lifetime=probe;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,12)!=Status::ok || !probe->until_accepted(1) || probe->projected)return false;
    if(probe->pressure!=frames::Status::would_block)return false;
    if(run.executor.scheduler_diagnostics().active_projections!=1 || !probe->drain())return false;
    auto saved=probe->retained;
    if(!saved || saved.number(0)!=frames::Number{12.f} || probe->completed!=1 || probe->wrong_lane)return false;
    if(run.executor.scheduler_diagnostics().active_projections || run.executor.has_pending_tasks())return false;
    if(run.push(2,24)!=Status::ok || !probe->drain() || probe->retained.number(0)!=frames::Number{24.f})return false;
    if(saved.number(0)!=frames::Number{12.f})return false;
    auto second_saved=probe->retained;
    if(run.push(3,36)!=Status::ok || !probe->drain() || probe->completion!=frames::Status::exhausted)return false;
    if(run.executor.context()->failed_ready_task_commits()!=0 || saved.number(0)!=frames::Number{12.f})return false;
    frames::PortFrame stale;stale.publication=probe->token;
    const frames::ProjectionRequest outside{stale,probe.get(),ProjectionProbe::project,nullptr,ProjectionProbe::finish,probe};
    if(run.executor.defer_projection(outside)!=frames::Status::invalid_argument)return false;
    if(run.push(4,48)!=Status::ok || !probe->until_accepted(4))return false;
    run.executor.cancel_ready_tasks();
    return probe->drain() && probe->projected==3 && probe->completed==4 &&
        probe->completion==frames::Status::disconnected && !probe->wrong_lane && saved.number(0)==frames::Number{12.f} &&
        probe->disposition==frames::ProjectionDisposition::Discard &&
        second_saved.number(0)==frames::Number{24.f} &&
        run.executor.scheduler_diagnostics().active_projections==0;
}

struct InlineAliasProjection {
    static constexpr float poison=-99.f;
    GraphExecutor& executor;
    float& caller_value;
    frames::Pool pool{1,{1,128,1024,8192,64,1024}};
    frames::OwnedFrame owned;
    std::weak_ptr<InlineAliasProjection> lifetime;
    frames::Status admission=frames::Status::invalid_argument;
    bool borrowed_callback=false,deferred=false,retained_alias=false,published=false;
    explicit InlineAliasProjection(GraphExecutor& executor,float& caller_value)
        :executor(executor),caller_value(caller_value){}
    const std::byte* caller_storage() const noexcept {return std::as_bytes(std::span(&caller_value,1)).data();}
    static frames::Status project(void* raw,const frames::PortFrame& event) noexcept {
        auto& self=*static_cast<InlineAliasProjection*>(raw);
        const auto* view=std::get_if<frames::NumericView>(&event.frame.payload);
        if(self.caller_value!=poison || !view || view->storage.data()==self.caller_storage() || event.node!=3 || event.port!=0 ||
           event.frame.stamp.source_sequence!=7)return frames::Status::invalid_argument;
        self.retained_alias=true;
        return self.pool.retain(event.frame,self.owned);
    }
    static void finish(void* raw,frames::ProjectionResult result) noexcept {
        auto& self=*static_cast<InlineAliasProjection*>(raw);
        self.published=result.status==frames::Status::ok && result.disposition==frames::ProjectionDisposition::Publish;
    }
    static void output(void* raw,const frames::PortFrame& event) {
        if(event.node!=3)return;
        auto& self=*static_cast<InlineAliasProjection*>(raw);
        const auto* view=std::get_if<frames::NumericView>(&event.frame.payload);
        self.borrowed_callback=view && view->storage.data()==self.caller_storage();
        const frames::ProjectionRequest request{event,&self,project,nullptr,finish,self.lifetime.lock()};
        self.admission=self.executor.defer_projection(request);
        self.deferred=!self.retained_alias;
        if(self.admission==frames::Status::ok)self.caller_value=poison;
    }
};
bool inline_aliased_projection_uses_the_prepared_frame_loan() {
    Hooks unused;
    auto profile=runtime_profile(unused,NumericOperationFailure::ResetState,false,1);
    profile.ready_task_executor=nullptr;
    auto graph=echo_graph(profile.admission.frame);
    const auto contract=graph.nodes[0].outputs[1].contract;
    graph.nodes.push_back({3,"Reroute",RouteProcessingParameters{1,0,true},
        {{0,PortDirection::Input,contract}},{{0,PortDirection::Output,contract}}});
    graph.edges={{1,3,1,0},{3,2,0,0}};
    GraphExecutor executor(profile);graph_core::PreparedExecution prepared;
    if(executor.prepare_numeric(graph,{profile.admission,profile.resources},prepared)!=Status::ok ||
       executor.apply(std::move(prepared))!=Status::ok)return false;
    float value=12;
    const auto bytes=std::as_bytes(std::span(&value,1));
    const auto declared=std::get<NumericContract>(contract.view());const PlaneLayout plane{0,{sizeof(float),0}};
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=7;stamp.producer_epoch=1;stamp.generation=1;
    stamp.sample_begin=stamp.timestamp_ticks=6;stamp.sample_count=1;stamp.has_sample_interval=true;
    const DataFrameView input{stamp,NumericView{&declared,bytes,std::span(&plane,1),{1,1}}};
    const auto probe=std::make_shared<InlineAliasProjection>(executor,value);probe->lifetime=probe;
    const frames::Callbacks callbacks{InlineAliasProjection::output,nullptr,nullptr,probe.get()};
    const auto status=executor.process_frame(1,1,frames::detail::own_view(input),{1,1},callbacks);
    return status==frames::Status::ok && probe->admission==frames::Status::ok && probe->borrowed_callback && probe->deferred &&
        probe->retained_alias && probe->published && probe->owned.number(0)==frames::Number{12.f} && !executor.has_pending_tasks();
}

bool graph_publishes_owned_payload_and_fences_apply() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(!run.prepare())return false;
    if(run.push(1,12)!=Status::ok || run.push(2,24)!=Status::ok || run.output.count)return false;
    if(run.push(3,36,1,1,true,IngressDelivery::RealtimeDropNew)!=Status::would_block ||
       run.executor.context()->dropped_ready_task_packets()!=1)return false;
    if(run.executor.apply(std::move(run.candidate))!=Status::would_block || !run.candidate)return false;
    if(!run.drain() || run.output.count!=2 || run.output.value!=24)return false;
    if(run.push(4,48)!=Status::ok || !run.drain() || run.output.count!=3 || !run.output.discontinuity)return false;
    if(run.push(5,60)!=Status::ok)return false;
    run.executor.cancel_ready_tasks();
    if(!run.drain() || run.output.count!=3)return false;
    auto lease=run.executor.pin_prepared_refresh(run.candidate);
    return lease && run.executor.refresh_prepared_detached(lease)==Status::ok &&
        run.executor.register_prepared_refresh(lease)==Status::ok && run.executor.apply(std::move(run.candidate))==Status::ok;
}
bool retryable_audio_source_distinguishes_synthetic_and_capture_ingress() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,12)!=Status::ok || run.push(2,24)!=Status::ok)return false;
    if(run.push(3,0,1,1,false,IngressDelivery::RealtimeDropNew)!=Status::invalid_argument)return false;
    if(run.push(3,36)!=Status::would_block || run.executor.context()->dropped_ready_task_packets())return false;
    if(!run.drain() || run.push(3,36)!=Status::ok || !run.drain())return false;
    const auto stats=run.executor.scheduler_diagnostics();
    return !stats.dropped_packets && !stats.dropped_samples && stats.not_accepted==1 &&
        run.output.count==3 && run.output.value==36 && !run.output.discontinuity;
}
bool deferred_error_is_separate_from_pcm_drop() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,-1)!=Status::ok)return false;
    const auto* context=run.executor.context();
    if(context->failed_ready_task_commits()!=0 || run.output.count!=0)return false;
    return run.drain() && context->scheduler_diagnostics().failed==1 && context->failed_ready_task_commits()==1 &&
        context->last_ready_task_commit_error()==Status::overflow && context->dropped_ready_task_packets()==0;
}
struct BranchCancellation {
    NumericTerminalEvent terminal;
    std::uint64_t failed_ticket=0;
    std::size_t failures=0,terminals=0;
    static void observe_failure(void* raw,const NumericNodeFailure& event) noexcept {
        auto& receipt=*static_cast<BranchCancellation*>(raw);
        if(event.node>=2 && event.node<=3 && event.status==Status::overflow)receipt.failed_ticket=event.ingress_ticket;
        ++receipt.failures;
    }
    static void observe_terminal(void* raw,const NumericTerminalEvent& event) noexcept {
        auto& receipt=*static_cast<BranchCancellation*>(raw);receipt.terminal=event;++receipt.terminals;
    }
};
bool cancel_overrides_a_failed_branch_before_ingress_terminal() {
    Hooks hooks;auto profile=runtime_profile(hooks);profile.ready_task_slots=1;
    auto graph=echo_graph(profile.admission.frame);
    auto sibling=graph.nodes.back();sibling.id=3;graph.nodes.push_back(std::move(sibling));graph.edges.push_back({1,3,1,0});
    BranchCancellation receipt;GraphExecutor executor(profile);graph_core::PreparedExecution prepared;
    if(executor.prepare_numeric(graph,{profile.admission,profile.resources},prepared)!=Status::ok ||
       executor.apply(std::move(prepared))!=Status::ok)return false;
    executor.context()->set_numeric_failure_observer(BranchCancellation::observe_failure,&receipt);
    const NumericRuntimeCallbacks callbacks{nullptr,nullptr,nullptr,&receipt,BranchCancellation::observe_terminal};
    const auto contract=std::get<NumericContract>(graph.nodes.front().outputs[1].contract.view());
    const float sample=-1;const PlaneLayout plane{0,{sizeof(float),0}};
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=stamp.producer_epoch=stamp.generation=1;
    stamp.sample_count=1;stamp.has_sample_interval=true;
    const DataFrameView input{stamp,NumericView{&contract,std::as_bytes(std::span(&sample,1)),std::span(&plane,1),{1,1}}};
    const auto accepted=executor.submit_numeric_ports(1,1,input,{1,1},callbacks);
    if(accepted.admission!=NumericAdmission::Accepted || !accepted.ticket)return false;
    const auto queue=executor.context()->ready_task_queue();
    for(unsigned turn=0;turn<16&&!receipt.failures;++turn){
        queue->run_one();
        if(executor.commit_ready_tasks({1,1},callbacks)!=Status::ok)return false;
    }
    if(receipt.failures!=1 || receipt.failed_ticket!=accepted.ticket || receipt.terminals ||
       executor.context()->failed_ready_task_commits()!=1 || !executor.has_pending_tasks() || !queue->has_ready())return false;
    executor.cancel_ready_tasks();
    for(unsigned turn=0;turn<16&&executor.has_pending_tasks();++turn)
        if(executor.commit_ready_tasks({1,1},callbacks)!=Status::ok)return false;
    return !executor.has_pending_tasks() && receipt.failures==1 && receipt.terminals==1 &&
        receipt.terminal.ticket==accepted.ticket && receipt.terminal.terminal==NumericTerminal::Cancelled && receipt.terminal.status==Status::ok;
}
bool arithmetic_failure_keeps_the_declared_processor_state_policy() {
    for(const auto policy:{NumericOperationFailure::PreserveState,NumericOperationFailure::ResetState}){
        RuntimeFixture run(policy,true);
        if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
        if(run.push(1,1)!=Status::ok || !run.drain() || run.output.value!=1)return false;
        if(run.push(2,-1)!=Status::ok || !run.drain() || run.output.count!=1 || run.output.unavailable!=1)return false;
        if(run.push(3,1)!=Status::ok || !run.drain())return false;
        const auto expected=policy==NumericOperationFailure::PreserveState?2.f:1.f;
        if(run.output.value!=expected || run.output.count!=2 || run.output.unavailable!=1 ||
           run.executor.context()->failed_ready_task_commits()!=1)return false;
    }
    return true;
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
bool ready_preparation_accepts_independent_trigger_endpoints() {
    Hooks hooks;
    auto profile=runtime_profile(hooks);
    auto graph=concat_graph(profile.admission.frame);
    if(graph.nodes.empty())return false;
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    auto synchronous=profile;
    synchronous.ready_task_executor=nullptr;
    if(PreparedGraph::prepare_numeric(graph,synchronous,plan,context)!=Status::ok)return false;
    if(PreparedGraph::prepare_numeric(graph,profile,plan,context)!=Status::ok)return false;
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
    return run.executor.prepare_numeric(run.graph,{run.profile.admission,run.profile.resources},run.candidate)==Status::ok && bool(run.candidate);
}
bool unavailable_markers_use_ordered_worker_protocol() {
    RuntimeFixture run;
    if(!run.prepare() || run.executor.apply(std::move(run.candidate))!=Status::ok)return false;
    if(run.push(1,2)!=Status::ok || !run.drain() || run.output.count!=1)return false;
    if(run.push(2,0,1,1,false)!=Status::ok || run.output.unavailable)return false;
    if(!run.drain() || run.output.unavailable!=1)return false;
    return run.push(3,4)==Status::ok && run.drain() && run.output.count==2 && run.output.value==4;
}
}

int main() {
    if(!stale_notice_cannot_release_reused_completion_credit()) {
        std::fputs("Stale worker completion changed the credit of a reused ready slot.\n",stderr);return 1;
    }
    if(!committed_projection_uses_budget_and_releases_dsp_before_consumers()) {
        std::fputs("Committed projection escaped its worker budget, ownership, or cancellation boundary.\n",stderr);return 1;
    }
    if(!inline_aliased_projection_uses_the_prepared_frame_loan()) {
        std::fputs("Inline alias projection escaped its prepared frame loan or changed endpoint identity.\n",stderr);return 1;
    }
    if(!fifo_publication_after_out_of_order_completion()) {
        std::fputs("ReadyTaskQueue failed to publish completed slots in submission order.\n",stderr);
        return 1;
    }
    if(!graph_publishes_owned_payload_and_fences_apply()) {
        std::fputs("GraphExecutor failed ready-task ownership, overload, or Apply fencing.\n",stderr);
        return 1;
    }
    if(!retryable_audio_source_distinguishes_synthetic_and_capture_ingress()) {
        std::fputs("Retryable AudioSource delivery was reported as physical capture loss.\n",stderr);return 1;
    }
    if(!deferred_error_is_separate_from_pcm_drop()) {
        std::fputs("GraphExecutor conflated deferred commit failure with ingress drop.\n",stderr);
        return 1;
    }
    if(!cancel_overrides_a_failed_branch_before_ingress_terminal()) {
        std::fputs("Explicit cancellation did not supersede a branch failure before the accepted terminal.\n",stderr);return 1;
    }
    if(!arithmetic_failure_keeps_the_declared_processor_state_policy()) {
        std::fputs("Arithmetic failure overrode the declared continuing processor state policy.\n",stderr);return 1;
    }
    if(!ready_preparation_accepts_independent_trigger_endpoints()) {
        std::fputs("Ready preparation rejected a valid independent trigger endpoint.\n",stderr);
        return 1;
    }
    if(!product_factors_do_not_increase_frame_cadence()) {
        std::fputs("ArrayMultiply changed frame cadence or rejected independent coefficient ingress.\n",stderr);
        return 1;
    }
    if(unavailable_markers_use_ordered_worker_protocol())return 0;
    std::fputs("An unavailable marker bypassed ordered delivery or lost subsequent progress.\n",stderr);
    return 1;
}
