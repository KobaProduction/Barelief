#pragma once
#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <domain/numeric/common_operations.h>
#include <domain/numeric/contracts.h>
#include <graph_core/processing_control.h>
#include <dsp_graph_adapters/factory.h>
#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <tuple>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace graph_scheduler_fixture {
using namespace dataflow_runtime;
using namespace signal_contracts;
using namespace domain;
inline void require(bool value,const char* reason) {
    if(!value){std::fprintf(stderr,"FAIL graph scheduler: %s\n",reason);std::exit(1);}
}
inline NumericRuntimeProfile profile() {
    NumericRuntimeProfile result{{32,64,16,32,16777216,16777216,{1,1048576,8388608,1048576,4096,65536}},
        {{134217728,134217728,134217728,1048576},0,536870912},
        {1048576,1,8388608,8388608,4194304},{true,true,true}};
    result.operation_factory=dsp_graph_adapters::make_dsp_operation_factory();
    result.ready_task_slots=16;
    result.experimental_resampling_enabled=true;
    return result;
}
inline ConfiguredProcessingNode source(std::size_t size) {
    ConfiguredProcessingNode result;
    require(bool(make_processing_node("AudioSource",1,profile().admission,result,
        {48000,std::uint32_t(size),std::uint32_t(size),8})),"make explicit source");
    return result;
}
inline ConfiguredProcessingNode framed(const ConfiguredProcessingNode& input,std::size_t size) {
    ConfiguredProcessingNode result;
    require(bool(make_processing_node("FrameBuffer",2,profile().admission,result)),"make framer");
    result.parameters=TransformProcessingParameters{{{"size",NumericLiteral{std::uint64_t(size)}},
        {"hop_samples",NumericLiteral{std::uint64_t(size)}}}};
    result.inputs[0].contract=input.outputs[0].contract;
    require(bool(derive_processing_node_contracts(result,profile().admission)),"derive framer");
    return result;
}
inline ConfiguredProcessingNode fourier(const ConfiguredProcessingNode& input,std::size_t size) {
    ConfiguredProcessingNode result;
    require(bool(make_processing_node("RealFourier",3,profile().admission,result,
        {48000,std::uint32_t(size),std::uint32_t(size),8})),"make shared real FFT");
    result.inputs[0].contract=input.outputs[0].contract;
    require(bool(derive_processing_node_contracts(result,profile().admission)),"derive shared FFT");
    return result;
}
inline void derive_common(ConfiguredProcessingNode& node) {
    std::vector<OwnedProcessingContract> outputs;
    require(common_operation_output_contracts(node,std::get<NumericContract>(node.inputs[0].contract.view()),outputs)==Status::ok,"derive actual DSP binding");
    for(std::size_t i=0;i<outputs.size();++i)node.outputs.push_back({PortId(i),PortDirection::Output,std::move(outputs[i])});
}
inline ConfiguredProcessingNode projection(const ConfiguredProcessingNode& fft,std::size_t rows) {
    const auto bins=std::get<NumericContract>(fft.outputs[0].contract.view()).shape.extents[0].maximum;
    std::vector<float> weights(rows*bins,1),centers(rows);
    for(std::size_t i=0;i<rows;++i)centers[i]=float(i+1);
    ConfiguredProcessingNode result{4,"FilterMatrixProjection",TransformProcessingParameters{},
        {{0,PortDirection::Input,fft.outputs[0].contract}},{}};
    result.parameters=TransformProcessingParameters{{{"weights",NumericArray{std::move(weights)}},
        {"centers_hz",NumericArray{std::move(centers)}},{"compensated",false}}};
    derive_common(result);
    return result;
}
inline ConfiguredProcessingNode convolution(const ConfiguredProcessingNode& fft,std::size_t kernel) {
    ConfiguredProcessingNode result{5,"SameConvolution",TransformProcessingParameters{},
        {{0,PortDirection::Input,fft.outputs[0].contract}},{}};
    result.parameters=TransformProcessingParameters{{{"kernel",NumericArray{std::vector<float>(kernel,1)}}}};
    derive_common(result);
    return result;
}
inline NumericProcessingGraph graph(std::size_t size=8,std::size_t rows=3) {
    auto input=source(size);
    auto frame=framed(input,size);
    auto fft=fourier(frame,size);
    return {"scheduler-actual-dsp",{},{input,frame,fft,projection(fft,rows),convolution(fft,size/2+1)},
        {{1,2,0,0},{2,3,0,0},{3,4,0,0},{3,5,0,0}}};
}
struct Trace {
    ReadyTaskEvent event;
    ReadyTaskIdentity identity;
    std::thread::id thread;
    std::chrono::steady_clock::time_point time;
    std::uint64_t cpu_cycles=0;
    std::uint64_t cpu_ticks=0,native_thread=0;
    unsigned processor=0;
};
inline std::uint64_t thread_cpu_cycles() noexcept {
#ifdef _WIN32
    ULONG64 value=0;
    return QueryThreadCycleTime(GetCurrentThread(),&value)?value:0;
#else
    return 0;
#endif
}
inline std::uint64_t thread_cpu_ticks() noexcept {
#ifdef _WIN32
    FILETIME created{},exited{},kernel{},user{};
    if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))return 0;
    return ((std::uint64_t(kernel.dwHighDateTime)<<32)|kernel.dwLowDateTime)+
        ((std::uint64_t(user.dwHighDateTime)<<32)|user.dwLowDateTime);
#else
    return 0;
#endif
}
inline std::uint64_t native_thread_id() noexcept {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return 0;
#endif
}
inline unsigned current_processor() noexcept {
#ifdef _WIN32
    return GetCurrentProcessorNumber();
#else
    return 0;
#endif
}
class Workers final:public ReadyTaskExecutor {
public:
    std::mutex mutex;
    std::condition_variable changed;
    std::shared_ptr<ReadyTaskQueue> queue;
    std::vector<std::thread> threads;
    std::vector<Trace> traces;
    bool stopping=false,rendezvous=false,barrier_timeout=false;
    NodeId paused_node=-1;
    NodeId second_paused_node=-1;
    std::uint64_t paused_sequence=0;
    bool paused_started=false,resume=false;
    bool second_started=false,second_resume=false;
    std::size_t active=0;
    unsigned branch_starts=0;
    void ready(ReadyTaskQueue& value) noexcept override {
        {std::lock_guard lock(mutex);queue=value.lease();}
        changed.notify_all();
    }
    void completed() noexcept override {changed.notify_all();}
    void trace(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept override {
        std::unique_lock lock(mutex);
        traces.push_back({event,identity,std::this_thread::get_id(),std::chrono::steady_clock::now(),
            thread_cpu_cycles(),thread_cpu_ticks(),native_thread_id(),current_processor()});
        if(event==ReadyTaskEvent::Start)++active;
        if(event==ReadyTaskEvent::Finish)--active;
        pause(lock,event,identity);
        pause_second(lock,event,identity);
        if(!rendezvous || event!=ReadyTaskEvent::Start || (identity.node!=4 && identity.node!=5))return;
        ++branch_starts;
        changed.notify_all();
        if(!changed.wait_for(lock,std::chrono::seconds(2),[this]{return branch_starts>=2 || stopping;}))barrier_timeout=true;
    }
    void pause(std::unique_lock<std::mutex>& lock,ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
        if(paused_node<0 || event!=ReadyTaskEvent::Start || identity.node!=paused_node ||
            (paused_sequence && identity.causal_frame.source_sequence!=paused_sequence))return;
        paused_started=true;
        changed.notify_all();
        if(!changed.wait_for(lock,std::chrono::seconds(2),[this]{return resume || stopping;}))barrier_timeout=true;
    }
    void pause_second(std::unique_lock<std::mutex>& lock,ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
        if(second_paused_node<0 || event!=ReadyTaskEvent::Start || identity.node!=second_paused_node)return;
        second_started=true;changed.notify_all();
        if(!changed.wait_for(lock,std::chrono::seconds(2),[this]{return second_resume || stopping;}))barrier_timeout=true;
    }
    void start(std::size_t count) {
        for(std::size_t i=0;i<count;++i)threads.emplace_back([this]{run();});
    }
    void run() {
        for(;;){
            std::shared_ptr<ReadyTaskQueue> current;
            {std::unique_lock lock(mutex);changed.wait(lock,[this]{return stopping || (queue && queue->has_ready());});
                if(stopping)return;current=queue;}
            while(current->run_one()){}
        }
    }
    ~Workers() override {
        {std::lock_guard lock(mutex);stopping=true;}
        changed.notify_all();
        for(auto& thread:threads)thread.join();
    }
};
struct Record {
    NodeId node;
    PortId port;
    std::uint64_t causal_sequence=0;
    std::int64_t timestamp=0;
    std::uint64_t generation=0,producer=0;
    Status status=Status::ok;
    bool available=false;
    std::array<std::size_t,2> shape{};
    std::size_t ring_capacity=0;
    DType dtype=DType::Float32;
    ShapeContract contract_shape;
    RepresentationContract representation;
    std::array<AxisCoordinates,2> coordinates{};
    std::array<std::vector<std::byte>,2> coordinate_bytes;
    std::string clock_domain,stream;
    Ratio tick_seconds,latency_seconds;
    std::uint32_t sample_rate=0;
    std::uint64_t sequence=0,source_sequence=0,epoch=0,revision=0,sample_count=0,latency_samples=0;
    std::int64_t sample_begin=0;
    bool discontinuity=false,has_interval=false,frequency_dependent_latency=false;
    std::vector<std::uint64_t> bits;
    bool operator==(const Record&) const=default;
};
inline void payload(Record& record,const NumericView& value) {
    const auto columns=value.contract->shape.rank==Rank::Matrix?value.actual[1]:1;
    for(std::size_t row=0;row<value.actual[0];++row)for(std::size_t column=0;column<columns;++column){
        std::uint64_t sample=0;
        require(load_bits(value,{0,row,column},record.dtype,sample)==Status::ok,"read exact numeric publication");
        record.bits.push_back(sample);
    }
}
inline void metadata(Record& record,const NumericView& value) {
    record.shape=value.actual;record.dtype=value.contract->dtype;record.ring_capacity=value.ring.capacity;
    record.contract_shape=value.contract->shape;
    record.representation=value.contract->representation;
    record.coordinates=value.contract->coordinates;
    record.clock_domain=value.contract->clock.domain;
    record.tick_seconds=value.contract->clock.tick_seconds;
    record.sample_rate=value.contract->clock.sample_rate;
    for(std::size_t axis=0;axis<2;++axis)record.coordinate_bytes[axis].assign(
        value.coordinates.axes[axis].begin(),value.coordinates.axes[axis].end());
}
inline void identity(Record& record,const FrameStamp& stamp) {
    record.stream=stamp.stream_id;record.sequence=stamp.sequence;record.source_sequence=stamp.source_sequence;
    record.epoch=stamp.epoch;record.revision=stamp.graph_revision;record.sample_begin=stamp.sample_begin;
    record.sample_count=stamp.sample_count;record.latency_samples=stamp.latency_samples;
    record.latency_seconds=stamp.latency_seconds;record.discontinuity=stamp.discontinuity;
    record.has_interval=stamp.has_sample_interval;record.frequency_dependent_latency=stamp.frequency_dependent_latency;
}
struct Capture {
    std::thread::id owner=std::this_thread::get_id();
    NodeId minimum_node=3,alias_owner=-1,alias_node=-1;
    std::uint64_t alias_sequence=1;
    std::uint64_t last_causal_ticket=0;
    const void* original_storage=nullptr;
    bool alias_identity_seen=false;
    RuntimeContext* publication_context=nullptr;
    graph_core::frames::PublicationToken observed_token;
    std::uint64_t observed_invocation=0;
    std::vector<Record> records;
    std::vector<NumericTerminalEvent> terminals;
    static void output(void* user,const NumericPortFrameView& event) {
        auto& self=*static_cast<Capture*>(user);
        require(std::this_thread::get_id()==self.owner,"raw graph collector runs only on its serialized owner");
        if(event.direction!=PortDirection::Output || event.identity.node<self.minimum_node)return;
        self.last_causal_ticket=event.causal_ticket;
        Record record{event.identity.node,event.identity.port,event.causal_frame.source_sequence,
            event.frame.stamp.timestamp_ticks,event.frame.stamp.generation,event.frame.stamp.producer_epoch,
            event.status,event.frame.stamp.available};
        identity(record,event.frame.stamp);
        const auto& value=std::get<NumericView>(event.frame.payload);
        self.inspect_alias(event,value);
        if(self.publication_context)self.inspect_invocation(event);
        if(value.contract)metadata(record,value);
        if(event.status==Status::ok && record.available)payload(record,value);
        self.records.push_back(std::move(record));
    }
    void inspect_invocation(const NumericPortFrameView& event) {
        const auto invocation=publication_context->numeric_publication_invocation(event.publication);
        require(invocation!=0,"live publication token identifies its producing invocation");
        if(observed_invocation)return;
        observed_token=event.publication;observed_invocation=invocation;
    }
    void inspect_alias(const NumericPortFrameView& event,const NumericView& view) {
        if(event.identity.port || !event.frame.stamp.available || event.causal_frame.source_sequence!=alias_sequence)return;
        // Identity only: the test never dereferences or serializes this token.
        if(event.identity.node==alias_owner)original_storage=view.storage.data();
        if(event.identity.node!=alias_node)return;
        require(original_storage && original_storage==view.storage.data(),"non-materialized FrameStride forwards original History storage, not a full-history copy");
        alias_identity_seen=true;
    }
    static void terminal(void* user,const NumericTerminalEvent& event) noexcept {
        auto& self=*static_cast<Capture*>(user);
        require(std::this_thread::get_id()==self.owner,"terminal observer runs only on serialized owner");
        self.terminals.push_back(event);
    }
    NumericRuntimeCallbacks callbacks(){return {output,nullptr,nullptr,this,terminal};}
};
struct Running {
    Workers workers;
    NumericRuntimeProfile settings;
    NumericProcessingGraph definition;
    GraphExecutor executor;
    Capture capture;
    Running(std::size_t count=0,std::size_t slots=16,std::size_t size=8,std::size_t rows=3,
            NumericProcessingGraph selected={},std::size_t retired=2,
            std::optional<NumericRuntimeProfile> configured={})
        :settings(configure(count,slots,retired,std::move(configured))),
         definition(selected.nodes.empty()?graph(size,rows):std::move(selected)),executor(settings) {
        graph_core::PreparedExecution candidate;
        require(executor.prepare_numeric(definition,{settings.admission,settings.resources},candidate)==Status::ok,"prepare generic graph");
        require(executor.apply(std::move(candidate))==Status::ok,"apply generic graph");
    }
    NumericRuntimeProfile configure(std::size_t count,std::size_t slots,std::size_t retired,
            std::optional<NumericRuntimeProfile> configured) {
        auto result=configured?std::move(*configured):profile();
        result.ready_task_slots=slots;result.ready_task_workers=std::max(std::size_t(1),count);
        result.maximum_retired_generations=retired;
        if(count)result.ready_task_executor=&workers;
        return result;
    }
    NumericSubmission submit(std::uint64_t sequence,std::span<const float> samples) {
        return submit_at(1,0,sequence,samples,std::int64_t((sequence-1)*samples.size()));
    }
    NumericSubmission submit_at(NodeId node,PortId port,std::uint64_t sequence,std::span<const float> samples,
            std::int64_t begin,bool discontinuity=false,std::uint64_t generation=1,std::optional<std::size_t> actual={}) {
        const auto count=actual.value_or(samples.size());
        const auto contract=std::get<NumericContract>(executor.plan()->port_contract(node,PortDirection::Output,port).value());
        std::vector<float> backing;
        if(samples.size()<contract.shape.extents[0].maximum) {
            backing.resize(contract.shape.extents[0].maximum);
            std::copy(samples.begin(),samples.end(),backing.begin());samples=backing;
        }
        FrameStamp stamp;stamp.sequence=stamp.source_sequence=sequence;stamp.producer_epoch=7;stamp.generation=generation;
        stamp.has_sample_interval=true;stamp.sample_count=count;stamp.sample_begin=begin;stamp.discontinuity=discontinuity;
        stamp.timestamp_ticks=stamp.sample_begin;
        const PlaneLayout plane{0,{sizeof(float),0}};
        const DataFrameView frame{stamp,NumericView{&contract,std::as_bytes(samples),std::span(&plane,1),{count,1}}};
        return executor.submit_numeric_ports(node,port,frame,{1,1},capture.callbacks());
    }
    void drain(bool manual=false) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(executor.has_pending_tasks()){
            if(manual)while(executor.context()->ready_task_queue()->run_one()){}
            require(executor.commit_ready_tasks({1,1},capture.callbacks())==Status::ok,"commit accepted continuations");
            require(std::chrono::steady_clock::now()<deadline,"bounded wakeup/claim/terminal progress");
            std::unique_lock lock(workers.mutex);workers.changed.wait_for(lock,std::chrono::milliseconds(1));
        }
    }
};
inline std::vector<Record> canonical(std::vector<Record> records) {
    std::stable_sort(records.begin(),records.end(),[](const Record& a,const Record& b){
        return std::tuple(a.node,a.port)<std::tuple(b.node,b.port);});
    return records;
}
inline NumericContract pcm_contract(std::size_t maximum=16,std::uint32_t rate=48000) {
    static constexpr std::array<std::uint32_t,1> mono{0};
    NumericContract result;result.channel_order=mono;result.semantic=Semantic::PCM;
    result.quantity=Quantity::Amplitude;result.unit=NumericUnit::NormalizedAmplitude;
    result.representation.alignment=alignof(float);result.representation.normalization=Normalization::FloatUnit;
    result.shape={Rank::Vector,{Axis::Sample,Axis::None},{ExtentBounds{1,maximum},ExtentBounds{}}};
    result.clock={"scheduler-pcm",{1,rate},rate};
    return result;
}
inline OwnedProcessingContract own(const NumericContract& contract) {
    OwnedProcessingContract result;
    require(own_processing_contract(contract,profile().admission.frame,65536,result)==Status::ok,"own managed scheduler contract");
    return result;
}
inline ConfiguredProcessingNode input_node(NodeId id,const NumericContract& contract) {
    return {id,"NetworkInput",EndpointProcessingParameters{}, {},{{0,PortDirection::Output,own(contract)}}};
}
inline NumericProcessingGraph resampler_graph(std::string_view mode="linear") {
    const auto input=pcm_contract();
    auto output=input;output.clock.tick_seconds={1,24000};output.clock.sample_rate=24000;
    output.shape.extents[0]={1,dsp_kernels::PcmResampler::maximum_output(16,48000,24000)};
    ConfiguredProcessingNode resampler{3,"PcmResampler",TransformProcessingParameters{{
        {"mode",std::string(mode)},{"input_rate",NumericLiteral{std::uint64_t{48000}}},
        {"output_rate",NumericLiteral{std::uint64_t{24000}}}}},
        {{0,PortDirection::Input,own(input)}},{{0,PortDirection::Output,own(output)}}};
    return {"scheduler-linear-src",{},{input_node(1,input),resampler},{{1,3,0,0}}};
}
inline NumericProcessingGraph recursive_graph() {
    auto input=pcm_contract(4);input.semantic=Semantic::Numeric;
    input.representation.normalization=Normalization::None;input.unit=NumericUnit::Values;
    input.shape.extents[0]={4,4};
    ConfiguredProcessingNode filter{3,"RecursiveFilter",TransformProcessingParameters{{
        {"numerator",NumericArray{{1}}},{"denominator",NumericArray{{1,-.5f}}}}},
        {{0,PortDirection::Input,own(input)}},{}};
    derive_common(filter);
    return {"scheduler-recursive",{},{input_node(1,input),filter},{{1,3,0,0}}};
}
inline NumericProcessingGraph mixer_graph(bool independent_clocks=false) {
    const auto contract=pcm_contract();const auto owned=own(contract);
    auto first=contract,second=contract;
    if(independent_clocks){first.clock.domain="first-clock";second.clock.domain="second-clock";}
    ConfiguredProcessingNode mixer{3,"Mixer",MixerProcessingParameters{MixerMode::WeightedSum,{{9,.25},{5,.75}},1},
        {{9,PortDirection::Input,own(first)},{5,PortDirection::Input,own(second)}},{{0,PortDirection::Output,owned}}};
    ConfiguredProcessingNode clock;clock.id=10;clock.kind="SampleClock";
    clock.parameters=SampleClockProcessingParameters{48000,"scheduler-pcm"};
    NumericProcessingGraph result{"scheduler-mixer",{},
        {input_node(1,first),input_node(2,second),mixer,clock},{{1,3,0,9},{2,3,0,5}}};
    result.configuration_bindings={{10,3}};
    return result;
}
inline NumericProcessingGraph missing_source_graph(bool known) {
    auto contract=pcm_contract(8);
    if(!known)contract.clock.domain={};
    auto source=input_node(1,contract);auto frame=framed(source,8);auto fft=fourier(frame,8);
    return {"scheduler-missing",{},{source,frame,fft},{{1,2,0,0},{2,3,0,0}}};
}
inline ConfiguredProcessingNode history_stride(const ConfiguredProcessingNode& input,NodeId id,bool materialize) {
    ConfiguredProcessingNode result;
    require(bool(make_processing_node("FrameStride",id,profile().admission,result)),"make explicit History forwarding/materialization boundary");
    result.parameters=TransformProcessingParameters{{{"every_n",NumericLiteral{std::uint64_t{1}}},{"materialize",materialize}}};
    result.inputs[0].contract=input.outputs[0].contract;
    require(bool(derive_processing_node_contracts(result,profile().admission)),"derive explicit History forwarding contract");
    return result;
}
inline FrameStamp clock_stamp(std::int64_t begin,std::size_t count,std::uint64_t sequence) {
    FrameStamp result;result.producer_epoch=17;result.generation=1;
    result.sequence=result.source_sequence=sequence;result.has_sample_interval=true;
    result.sample_begin=begin;result.sample_count=count;result.timestamp_ticks=begin+std::int64_t(count)-1;
    return result;
}
inline void pump_until_paused(Running& run,Workers* observed=nullptr) {
    auto& workers=observed?*observed:run.workers;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service actual gate predecessors");
        std::unique_lock lock(workers.mutex);
        if(workers.paused_started)return;
        require(std::chrono::steady_clock::now()<deadline,"actual worker reaches controlled schedule gate");
        workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline void resume(Workers& workers) {
    {std::lock_guard lock(workers.mutex);workers.resume=true;}
    workers.changed.notify_all();
}
inline void resume_second(Workers& workers) {
    {std::lock_guard lock(workers.mutex);workers.second_resume=true;}
    workers.changed.notify_all();
}
inline bool observed(const Capture& capture,NodeId node,std::uint64_t sequence) {
    return std::any_of(capture.records.begin(),capture.records.end(),[node,sequence](const Record& record){
        return record.node==node && record.port==0 && record.available && record.causal_sequence==sequence;});
}
inline void wait_output(Running& run,NodeId node,std::uint64_t sequence) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service actual alias route publication");
        if(observed(run.capture,node,sequence))return;
        require(std::chrono::steady_clock::now()<deadline,"required alias-route publication makes bounded progress");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline void wait_single_held(Running& run) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service all unblocked alias predecessors");
        std::unique_lock lock(run.workers.mutex);
        auto* queue=run.executor.context()->ready_task_queue();
        if(run.workers.active==1 && !queue->has_ready() && !queue->has_completions())return;
        require(std::chrono::steady_clock::now()<deadline,"all tasks except held direct reader reach quiescence");
        run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline void wait_second_pause(Running& run) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"route captured alias value to independent downstream task");
        std::unique_lock lock(run.workers.mutex);
        if(run.workers.second_started)return;
        require(std::chrono::steady_clock::now()<deadline,"downstream task starts after alias capture");
        run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline void history_ready(Running& run,NodeId node,DataFrameView& borrowed,std::uint64_t& filled) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"commit writer before retrying quiescent read");
        const auto status=run.executor.plan()->history(node,0,*run.executor.context(),borrowed,&filled);
        if(status==Status::ok)return;
        require(status==Status::would_block && std::chrono::steady_clock::now()<deadline,"bounded read barrier eventually acknowledges writer");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
inline Record copy_history(const DataFrameView& frame,NodeId node) {
    Record result{node,0};result.available=frame.stamp.available;
    const auto& value=std::get<NumericView>(frame.payload);
    metadata(result,value);payload(result,value);identity(result,frame.stamp);
    return result;
}
inline void feed(Running& run,NodeId source,std::uint64_t sequence,std::span<const float> samples,
        std::int64_t begin,bool discontinuity=false) {
    require(run.submit_at(source,0,sequence,samples,begin,discontinuity).admission==NumericAdmission::Accepted,"accept managed source packet");
    if(run.settings.ready_task_executor)run.drain();
}
inline const Record& last_output(const Capture& capture,NodeId node=3) {
    const auto found=std::find_if(capture.records.rbegin(),capture.records.rend(),[node](const Record& value){
        return value.node==node && value.port==0 && value.available && value.status==Status::ok;});
    require(found!=capture.records.rend(),"actual requested output exists");
    return *found;
}
inline void exact_values(const Record& record,std::span<const float> expected) {
    require(record.bits.size()==expected.size(),"independent oracle exact element count");
    for(std::size_t i=0;i<expected.size();++i)require(record.bits[i]==std::bit_cast<std::uint32_t>(expected[i]),"independent recurrence/mixer arithmetic oracle");
}
inline void prepare(Running& run,graph_core::PreparedExecution& candidate) {
    require(run.executor.prepare_numeric(run.definition,{run.settings.admission,run.settings.resources},candidate)==Status::ok,"cold prepare retains previous working state");
}
inline void dispose_cold(GraphExecutor::PreparationBase& base,graph_core::PreparedExecution& candidate) {
    std::thread cold([owned=std::move(base),prepared=std::move(candidate)]() mutable {prepared={};owned={};});
    cold.join();
}
inline void refresh(Running& run,graph_core::PreparedExecution& candidate) {
    auto lease=run.executor.pin_prepared_refresh(candidate);
    require(bool(lease),"quiescent refresh lease owns candidate and state");
    Status result=Status::invalid_argument;
    std::thread cold([&]{result=run.executor.refresh_prepared_detached(lease);});cold.join();
    require(result==Status::ok,"actual detached refresh copies compatible operation state");
    require(run.executor.register_prepared_refresh(lease)==Status::ok,"owner acknowledges current refresh generation");
}
inline void bounded(const SchedulerDiagnostics& value) {
    require(value.active_tasks<=value.task_capacity && value.peak_tasks<=value.task_capacity,"active and peak task records stay inside cold capacity");
    require(value.active_ingress<=value.ingress_capacity && value.peak_ingress<=value.ingress_capacity,"active and peak root ingress records stay inside cold capacity");
    require(value.ready+value.finished<=value.ready_capacity && value.peak_ready<=value.ready_capacity &&
        value.peak_finished<=value.ready_capacity,"ready/finished queue shares its finite prepared slot ledger");
    require(value.active_output_leases<=value.task_capacity && value.peak_output_leases<=value.task_capacity,
        "each non-root task holds at most one bounded parent publication lease");
    require(value.active_output_leases<=value.output_lease_capacity,"published output leases have explicit prepared capacity");
    require(value.active_publications<=value.publication_capacity && value.peak_publications<=value.publication_capacity,"publication storage credits remain within cold reservation");
    require(value.active_workspaces<=value.workspace_capacity && value.peak_workspaces<=value.workspace_capacity,"scratch working-state credits remain within cold reservation");
    require(value.active_reorder<=value.reorder_capacity && value.peak_reorder<=value.reorder_capacity,"Finished frontier holds only bounded prepared reorder records");
    require(value.pinned_history<=value.pinned_history_capacity && value.peak_pinned_history<=value.pinned_history_capacity,"borrowed History publishers use bounded producer pin credits");
    require(value.active_projections<=value.projection_capacity && value.peak_projections<=value.projection_capacity,"deferred publication projections have an explicit prepared slot bound");
}
inline void reclaimed(const SchedulerDiagnostics& value) {
    bounded(value);
    require(!value.active_tasks && !value.active_ingress && !value.active_output_leases && !value.ready && !value.finished,"all graph ingress/task/publication/ready/completion credits reclaimed");
    require(!value.active_publications && !value.active_workspaces && !value.active_reorder && !value.pinned_history,"publication/scratch/reorder/history credits release after final acknowledgement");
    require(!value.active_projections,"projection leases release only after worker acknowledgement");
    require(value.accepted==value.terminal,"accepted graph packets have exactly one terminal acknowledgement");
}
inline NumericRuntimeProfile control_profile() {
    auto result=profile();
    result.admission={8,8,4,8,64,65536,{1,128,1024,8192,64,1024}};
    result.resources.max_peak_bytes=graph_core::ControlLimits{}.max_prepared_bytes;
    return result;
}
inline graph_core::ProcessingCapabilities control_capabilities(const NumericRuntimeProfile& settings) {
    graph_core::ProcessingCapabilities result;
    result.numeric=graph_core::NumericProcessingCapabilities{PreparedGraph::numeric_capabilities(settings),
        {settings.admission,settings.resources}};
    result.explicit_persist=true;result.control.max_sessions=2;
    const auto bytes=graph_core::control_snapshot_bytes(result);
    require(bytes.has_value(),"bounded real control replay/staging footprint");
    result.control.max_replay_bytes_per_session=*bytes;
    result.control.max_replay_bytes_total=2*(*bytes);result.control.max_control_scratch_bytes=*bytes;
    return result;
}
class ControlClock final:public graph_core::ControlClock {
public:
    std::uint64_t now_ms() const noexcept override {return 0;}
};
class Persistence final:public graph_core::ProcessingPersistencePort {
public:
    graph_core::ProcessingDTO stored;
    std::uint64_t revision=0;
    std::size_t writes=0;
    Status status=Status::ok;
    Status persist_applied(const graph_core::ProcessingDTO& data,std::uint64_t value) override {
        ++writes;
        if(status!=Status::ok)return status;
        stored=data;revision=value;
        return Status::ok;
    }
};
struct ControlFixture {
    Running run{2,16,8,3,recursive_graph(),2,control_profile()};
    ControlClock clock;
    Persistence persistence;
    graph_core::GraphLifecycle lifecycle{run.executor,run.executor,PreparedGraph::numeric_capabilities(run.settings),
        {run.settings.admission,run.settings.resources}};
    graph_core::GraphLifecycleControlPort port{lifecycle};
    graph_core::ProcessingCapabilities capabilities=control_capabilities(run.settings);
    std::array<graph_core::ControlSessionSlot,2> slots;
    graph_core::ProcessingControlService service{port,clock,capabilities,slots,1,&persistence};
    graph_core::OpenControlSessionResult session=service.open_session(17);
    std::uint64_t request=0,revision=0;
    ControlFixture(){require(bool(session),"real lifecycle/control session opens");}
    graph_core::ProcessingReply send(const graph_core::ProcessingCommand& command) {
        auto reply=service.submit(session.identity,{++request,revision},command);
        revision=reply.state.revision;
        return reply;
    }
    void install() {
        graph_core::ProcessingDTO dto;dto.numeric=run.definition;
        const auto staged=send(graph_core::PrepareProcessing{&dto});
        require(staged.accepted,"control prepare delegates to real GraphExecutor");
        require(send(graph_core::ApplyProcessing{staged.prepared_token,run.definition.graph_id}).accepted,"control apply atomically installs actual runtime graph");
    }
};
class StatelessScale final:public PreparedNumericOperation {
public:
    std::unique_ptr<PreparedNumericOperation> clone() const override {return std::make_unique<StatelessScale>();}
    Status copy_state_from(const PreparedNumericOperation&) noexcept override {return Status::ok;}
    void reset() noexcept override {}
    bool owned_resources(ProcessingResources& result) const noexcept override {result={sizeof(StatelessScale),0,0,0};return true;}
    Status process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
            NumericOperationControl) noexcept override {
        if(inputs.size()!=1 || outputs.size()!=1)return Status::invalid_argument;
        auto& output=outputs.front();output.origin=inputs.front().origin;
        float first=0;
        if(load_element(inputs.front().value,{0,0,0},first)!=Status::ok)return Status::invalid_argument;
        if(first<0){output.status=Status::unavailable;return Status::ok;}
        return scale(inputs.front(),output);
    }
private:
    static Status scale(const NumericOperationInput& input,NumericOperationOutput& output) noexcept {
        for(std::size_t i=0;i<input.value.actual[0];++i){
            float value=0;
            if(load_element(input.value,{0,i,0},value)!=Status::ok ||
                store_element(output.value,{0,i,0},2*value)!=Status::ok)return Status::invalid_argument;
        }
        output.value.actual=input.value.actual;output.status=Status::ok;
        return Status::ok;
    }
};
class StatelessFactory final:public NumericOperationFactory {
public:
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& result) const override {
        if(node.kind!="mir.test.stateless_scale")return Status::unavailable;
        NumericOperationPolicy policy;
        policy.execution=execution_capability(ProcessingOperation::Converter);
        policy.execution.workspace=ExecutionWorkspace::PerInvocation;policy.execution.independent_invocations=true;
        policy.execution.read_side=ExecutionReadSide::Staged;
        policy.execution.max_emissions=1;policy.execution.max_pending_inputs=1;
        policy.inputs={{0,NumericInputUse::Frame,true,ValueDomain::FiniteOnly}};
        policy.stream_input=0;
        return own_numeric_operation_descriptor(node,std::move(policy),result,this);
    }
    ProcessingSupport assess(const NumericOperationNodeView&,const NumericOperationProfile&) const noexcept override {
        return {true,{sizeof(StatelessScale),0,0,0}};
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor>,const NumericOperationProfile&,
            std::unique_ptr<PreparedNumericOperation>& result) const override {
        result=std::make_unique<StatelessScale>();return Status::ok;
    }
};
inline NumericProcessingGraph stateless_graph() {
    auto result=recursive_graph();auto& operation=result.nodes[1];
    operation.kind="mir.test.stateless_scale";operation.parameters=TransformProcessingParameters{};
    operation.outputs={{0,PortDirection::Output,operation.inputs[0].contract}};
    result.graph_id="scheduler-reorder";
    return result;
}
inline NumericProcessingGraph stride_graph() {
    auto result=stateless_graph();
    ConfiguredProcessingNode stride;
    require(bool(make_processing_node("FrameStride",4,profile().admission,stride)),"make genuine no-result stride");
    stride.parameters=TransformProcessingParameters{{{"every_n",NumericLiteral{std::uint64_t{2}}},{"materialize",true}}};
    stride.inputs[0].contract=result.nodes[1].outputs[0].contract;
    require(bool(derive_processing_node_contracts(stride,profile().admission)),"derive explicit stride contract");
    result.nodes.push_back(std::move(stride));result.edges.push_back({3,4,0,0});
    return result;
}
inline NumericRuntimeProfile stateless_profile() {
    auto result=profile();result.operation_factory=std::make_shared<StatelessFactory>();return result;
}
inline bool finished_packet(const Workers& workers,NodeId node,std::uint64_t sequence) {
    return std::any_of(workers.traces.begin(),workers.traces.end(),[node,sequence](const Trace& trace){
        return trace.event==ReadyTaskEvent::Finish && trace.identity.node==node &&
            trace.identity.causal_frame.source_sequence==sequence;});
}
inline void pump_until_finished(Running& run,NodeId node,std::uint64_t sequence) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service out-of-order actual invocation acknowledgement");
        std::unique_lock lock(run.workers.mutex);
        if(finished_packet(run.workers,node,sequence) && run.executor.scheduler_diagnostics().active_reorder)return;
        require(std::chrono::steady_clock::now()<deadline,"independent second invocation finishes while the first is held");
        run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
}
