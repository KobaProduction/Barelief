// SPDX-License-Identifier: AGPL-3.0-or-later
#include <core_app/numeric_madmom_unified_graph.h>
#include <dsp_graph_adapters/profile.h>
#include <dataflow_runtime/runtime.h>
#include <dataflow_runtime/numeric_operation_binding.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <string_view>
#include <vector>

namespace {
using namespace domain;
using namespace signal_contracts;
using namespace dataflow_runtime;
std::size_t allocations=0;
constexpr std::uint64_t seed=1469598103934665603ull;
std::uint64_t hash(std::uint64_t state,std::uint64_t value) {return (state^value)*1099511628211ull;}
void check(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL SpectralNovelty transport: %s\n",message);std::exit(1);}
}
NumericRuntimeProfile profile() {
    constexpr FrameLimits frames{1,4194304,33554432,4194304,4096,65536};
    NumericRuntimeProfile result{{512,2048,64,128,16777216,33554432,frames},
        {{134217728,134217728,134217728,1048576},0,536870912},
        {1048576,8,4194304,4194304,4194304},{true,true,true}};
    // The public join exercises borrowed, strided matrices. The optional
    // provider-owned History budget derives from their declared geometry.
    result.owned_history_ingress_budget=OwnedHistoryIngressBudget{0,0};
    result.music_enabled=true;return dsp_graph_adapters::with_dsp_operations(std::move(result));
}
std::size_t width(const NumericContract& contract) {return std::size_t(contract.shape.extents[1].maximum);}
enum class Layout {Alias,BytesOnly,Offset,Padded,ColumnStrided,Ring,SeparateProof};
FrameStamp stamp(std::uint64_t sequence,std::uint64_t epoch) {
    FrameStamp value;value.sequence=sequence;value.source_sequence=sequence+3;value.graph_revision=5;
    value.epoch=value.generation=value.producer_epoch=epoch;value.discontinuity=sequence==1;return value;
}
void axis_bytes(std::vector<std::byte>& target,const AxisCoordinates& axis,std::size_t count,double step,std::size_t origin=0) {
    if(axis.mode!=CoordinateMode::ExplicitFloat64LE)return;
    target.resize(count*sizeof(double));
    for(std::size_t i=0;i<count;++i){
        const auto value=std::bit_cast<std::uint64_t>(double(i+origin)*(axis.unit==NumericUnit::Seconds?step:1.));
        for(unsigned b=0;b<8;++b)target[i*8+b]=std::byte((value>>(8*b))&255);
    }
}
struct SnapshotFrame {
    PortId port=0;
    NumericView value;
    FrameStamp stamp;
    std::span<const float> contiguous_float32;
};
struct Snapshot {
    NumericContract contract;
    std::vector<float> logical,backing;
    std::array<std::vector<std::byte>,2> coordinates;
    PlaneLayout plane;
    std::size_t rows,columns,capacity;
    bool phase;
    Snapshot(const ProcessingPort& input,std::size_t count,bool is_phase,double step):
        contract(std::get<NumericContract>(input.contract.view())),
        rows(count),columns(width(contract)),capacity(std::size_t(contract.shape.extents[0].maximum)),phase(is_phase) {
        logical.resize(capacity*columns);
        axis_bytes(coordinates[0],contract.coordinates[0],rows,step);
        axis_bytes(coordinates[1],contract.coordinates[1],columns,step);
    }
    void generate(std::size_t origin,bool zero=false,bool absolute=false) {
        for(std::size_t row=0;row<rows;++row)for(std::size_t col=0;col<columns;++col){
            const auto v=std::int32_t((origin+row)*173+col*131+(origin+row)*col*13)%769;
            logical[row*columns+col]=zero?0.f:float(phase?v-384:v)*.0078125f;
        }
        if(absolute){
            for(std::size_t row=0;row<rows;++row){
                logical[row*columns]=-0.f;
                if(columns>1 && !zero)logical[row*columns+1]=std::numeric_limits<float>::denorm_min();
            }
            return;
        }
        if(rows)logical.front()=-0.f;
        if(rows*columns>1 && !zero)logical[1]=std::numeric_limits<float>::denorm_min();
    }
    void bind_backing(Layout layout,std::size_t offset,std::size_t stride,std::size_t oldest,std::size_t column_stride) {
        if(layout==Layout::Alias || layout==Layout::BytesOnly)return;
        backing.assign(offset+capacity*stride,29.f);
        for(std::size_t row=0;row<rows;++row){
            const auto position=offset+((oldest+row)%capacity)*stride;
            for(std::size_t col=0;col<columns;++col)
                backing[position+col*column_stride]=logical[row*columns+col];
        }
    }
    SnapshotFrame view(PortId port,Layout layout,FrameStamp time) {
        const std::size_t column_stride=layout==Layout::ColumnStrided?2:1;
        const std::size_t offset=layout==Layout::Offset?4:0,stride=columns*column_stride+(layout==Layout::Padded?2:0);
        const auto oldest=layout==Layout::Ring && rows>1?capacity-1:0;
        bind_backing(layout,offset,stride,oldest,column_stride);
        const auto direct=layout==Layout::Alias || layout==Layout::BytesOnly;
        plane={offset*sizeof(float),{stride*sizeof(float),column_stride*sizeof(float)}};
        SnapshotFrame input{port,{&contract,std::as_bytes(std::span(direct?logical:backing)),{&plane,1},{rows,columns}},time,{}};
        if(oldest)input.value.ring={capacity,oldest,{}};
        if(layout==Layout::Alias || layout==Layout::SeparateProof)input.contiguous_float32=std::span(logical).first(rows*columns);
        if(layout==Layout::Offset)input.contiguous_float32=std::span(backing).subspan(offset,rows*columns);
        for(std::size_t axis=0;axis<2;++axis)input.value.coordinates.axes[axis]=coordinates[axis];
        return input;
    }
};
struct PortStorage {
    NumericBufferContract contract;
    std::vector<std::uint64_t> values;
    PlaneLayout plane;
    NumericOperationOutput make(const NumericOperationPort& output) {
        contract=output.contract;
        const auto rows=std::size_t(contract.shape.extents[0].maximum),columns=std::size_t(contract.shape.extents[1].maximum);
        const auto element=std::size_t(dtype_descriptor(contract.dtype)->bytes);
        const auto bytes=rows*columns*element;
        values.resize((bytes+sizeof(std::uint64_t)-1)/sizeof(std::uint64_t));
        plane={0,{columns*element,contract.shape.rank==Rank::Matrix?element:0u}};
        NumericOperationOutput result{output.id,{&contract,std::as_writable_bytes(std::span(values)).first(bytes),{&plane,1},{rows,columns}}};
        return result;
    }
};
template<class View> std::uint64_t digest_view(std::uint64_t value,const View& view) {
    value=hash(hash(value,view.actual[0]),view.actual[1]);
    for(std::size_t row=0;row<view.actual[0];++row)for(std::size_t col=0;col<view.actual[1];++col){
        std::uint64_t bits=0;check(load_bits(view,{0,row,col},view.contract->dtype,bits)==Status::ok,"read exact published element");
        value=hash(value,bits);
    }
    return value;
}
std::uint64_t digest_port(std::uint64_t value,const NumericOperationOutput& output) {
    check(output.status==Status::ok,"all five ports publish with the matched input");
    return digest_view(value,output.value.view());
}
struct Stage {
    std::unique_ptr<PreparedNumericOperation> op;
    NumericOperationNode bound;
    std::array<PortStorage,5> storage;
    std::array<NumericOperationOutput,5> outputs;
    explicit Stage(const ConfiguredProcessingNode& node):bound(numeric_operation_node(node)) {
        const auto configured=profile();std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const ResolvedProcessingNode resolved{node.id,node.kind,NodeRole::Processor,ProcessingOperation::NumericExtension,node.inputs,node.outputs,&node.parameters,node.enabled};
        check(configured.operation_factory->describe(numeric_operation_node_view(resolved),descriptor)==Status::ok,"describe declared madmom SpectralNovelty stage");
        check(configured.operation_factory->prepare(std::move(descriptor),numeric_operation_profile(configured),op)==Status::ok,"prepare actual adapter");
        check(node.outputs.size()==outputs.size(),"five declared spectral outputs");
        for(std::size_t i=0;i<outputs.size();++i)outputs[i]=storage[i].make(bound.outputs[i]);
    }
    Status process(std::span<const SnapshotFrame> frames) {
        std::array<NumericOperationInput,2> inputs;
        for(std::size_t i=0;i<frames.size();++i){
            const auto& raw=frames[i];const auto& source=raw.value;
            inputs[i]={raw.port,{&bound.inputs[i].contract,source.storage,source.planes,source.actual,
                source.ring,source.semantic_silence},{},raw.stamp.available?Status::ok:Status::unavailable,raw.contiguous_float32};
        }
        const auto before=allocations;
        const auto result=op->process(std::span(inputs).first(frames.size()),outputs,{});
        check(allocations==before,"prepared SpectralNovelty does not allocate hot");return result;
    }
    std::uint64_t published(FrameStamp) const {
        auto value=seed;
        for(const auto& output:outputs)value=digest_port(value,output);
        return value;
    }
};
const ConfiguredProcessingNode& stage_node(const NumericProcessingGraph& graph,std::size_t method) {
    const auto i=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& node){return node.id==NodeId(20040+method);});
    check(i!=graph.nodes.end() && i->kind=="SpectralNovelty","actual configured variant exists");return *i;
}
std::span<SnapshotFrame> bind(std::array<SnapshotFrame,2>& inputs,const ConfiguredProcessingNode& node,
                                     Snapshot& values,Snapshot& phase,Layout layout,FrameStamp time) {
    inputs[0]=values.view(0,layout,time);
    if(node.inputs.size()==2)inputs[1]=phase.view(1,layout,time);
    return std::span(inputs).first(node.inputs.size());
}
std::uint64_t verify_layouts(const ConfiguredProcessingNode& node,std::size_t rows,double step,bool zero,std::size_t origin) {
    Stage stage(node);
    Snapshot values(node.inputs[0],rows,false,step),phase(node.inputs.back(),rows,true,step);
    values.generate(origin,zero);phase.generate(origin,zero);
    std::array<SnapshotFrame,2> slots;
    const auto time=stamp(origin?1:3,origin?2:1);
    const auto old=bind(slots,node,values,phase,Layout::BytesOnly,time);
    check(stage.process(old)==Status::ok,"reference element-read path accepts fixture");
    const auto expected=stage.published(time);
    for(auto layout:{Layout::Alias,Layout::Offset,Layout::Padded,Layout::ColumnStrided,Layout::Ring,Layout::SeparateProof}){
        const auto inputs=bind(slots,node,values,phase,layout,time);
        for(auto& port:stage.storage)std::fill(port.values.begin(),port.values.end(),0xa5a5a5a5a5a5a5a5ull);
        check(stage.process(inputs)==Status::ok && stage.published(time)==expected,"dense and legal fallback layouts have exact contents and axes");
    }
    stage.op=stage.op->clone();stage.op->reset();
    check(stage.process(bind(slots,node,values,phase,Layout::Alias,time))==Status::ok && stage.published(time)==expected,"clone and reset reproduce each snapshot");
    return expected;
}
void rejects_false_float_span(const ConfiguredProcessingNode& node) {
    Stage stage(node);Snapshot magnitude(node.inputs[0],4,false,1./60),phase(node.inputs[1],4,true,1./60);
    magnitude.generate(0);phase.generate(0);std::array<SnapshotFrame,2> slots;
    auto inputs=bind(slots,node,magnitude,phase,Layout::SeparateProof,stamp(1,1));
    magnitude.backing[magnitude.rows*magnitude.columns-1]+=1.f;
    check(stage.process(inputs)==Status::invalid_argument,"last wrong Float32 proof cell is rejected even when layouts match");
    inputs=bind(slots,node,magnitude,phase,Layout::Alias,stamp(2,1));
    phase.logical[phase.rows*phase.columns-1]=std::numeric_limits<float>::infinity();
    check(stage.process(inputs)==Status::invalid_argument,"last nonfinite aliased phase cell still fails");
    check(stage.outputs[0].status==Status::unavailable,"a rejected read cannot publish stale output");
    phase.generate(1);inputs=bind(slots,node,magnitude,phase,Layout::Alias,stamp(1,2));
    check(stage.process(inputs)==Status::ok,"new epoch after input rejection recovers");
    stage.published(stamp(1,2));
}
NumericProcessingGraph join_graph(const ConfiguredProcessingNode& novelty) {
    NumericProcessingGraph graph;graph.graph_id="spectral-novelty-latch";graph.execution_interval={1,60};
    graph.nodes.push_back(novelty);
    for(const auto& port:novelty.inputs){
        ConfiguredProcessingNode source;source.id=NodeId(port.id+1);source.kind="NetworkInput";
        source.outputs={{0,PortDirection::Output,port.contract}};
        graph.edges.push_back({source.id,novelty.id,0,port.id});graph.nodes.push_back(std::move(source));
    }
    return graph;
}
struct JoinedStage {
    GraphExecutor executor;
    NodeId node;
    std::array<std::uint64_t,5> digests{};
    std::size_t available=0,unavailable=0;
    explicit JoinedStage(const ConfiguredProcessingNode& input,const NumericRuntimeProfile& p):executor(p),node(input.id) {
        apply(input,p);
    }
    void apply(const ConfiguredProcessingNode& input,const NumericRuntimeProfile& p) {
        graph_core::PreparedExecution prepared;
        check(executor.prepare_numeric(join_graph(input),{p.admission,p.resources},prepared)==Status::ok,"prepare public joined novelty graph");
        check(executor.apply(std::move(prepared))==Status::ok,"apply public joined novelty graph");
    }
    static void output(void* user,const NumericPortFrameView& event) {
        auto& self=*static_cast<JoinedStage*>(user);
        if(event.identity.node!=self.node)return;
        check(event.identity.port<self.digests.size(),"only declared novelty outputs delivered");
        if(event.status!=Status::ok){++self.unavailable;return;}
        const auto& view=std::get<NumericView>(event.frame.payload);
        check(event.frame.stamp.available,"success carries an available stamp");
        self.digests[event.identity.port]=digest_view(seed,view);++self.available;
    }
    Status push(const SnapshotFrame& input) {
        const auto before=allocations;
        const auto status=executor.process_numeric_ports(NodeId(input.port+1),{input.stamp,input.value},{},{output,nullptr,nullptr,this});
        check(allocations==before,"public joined novelty processing does not allocate");
        return status;
    }
    Status push(const SnapshotFrame& input,const GraphExecutor::PreparationBase& clone) {
        const auto before=allocations;
        const auto status=clone.plan->process_numeric_ports(NodeId(input.port+1),{input.stamp,input.value},
            *clone.context,{},{output,nullptr,nullptr,this});
        check(allocations==before,"cloned joined novelty processing does not allocate");
        return status;
    }
    void matches(const Stage& expected,std::size_t packets) {
        check(available==digests.size()*packets,"every completed provenance pair publishes exactly five results");
        for(std::size_t i=0;i<digests.size();++i)
            check(digests[i]==digest_port(seed,expected.outputs[i]),"latch transfer preserves every output value and coordinate");
    }
};
void joined_layout(const ConfiguredProcessingNode& node,JoinedStage& joined,Layout layout,std::uint64_t sequence,std::size_t publications) {
    Stage direct(node);
    Snapshot magnitude(node.inputs[0],4,false,1./60),phase(node.inputs[1],4,true,1./60);
    magnitude.generate(sequence);phase.generate(sequence);
    std::array<SnapshotFrame,2> slots;
    const auto time=stamp(sequence,1);
    check(direct.process(bind(slots,node,magnitude,phase,Layout::BytesOnly,time))==Status::ok,"scalar direct reference on original inputs");
    auto inputs=bind(slots,node,magnitude,phase,layout,time);
    check(joined.push(inputs[0])==Status::ok && joined.available==5*(publications-1),"first arrival latches without result");
    std::fill(magnitude.logical.begin(),magnitude.logical.end(),5.f);
    std::fill(magnitude.backing.begin(),magnitude.backing.end(),7.f);
    check(joined.push(inputs[1])==Status::ok,"matching second arrival evaluates owned first arrival");
    joined.matches(direct,publications);
}
void rejects_incompatible_ingress(const ConfiguredProcessingNode& node,JoinedStage& joined) {
    Snapshot magnitude(node.inputs[0],4,false,1./60);
    check(joined.push(magnitude.view(0,Layout::Ring,stamp(5,1)))==Status::invalid_argument,
          "borrowed source ingress cannot pass an unowned ring into a latch");
    for(const auto encoding:{StorageEncoding::FixedLittleEndian,StorageEncoding::FixedBigEndian}){
        magnitude.contract.representation.encoding=encoding;
        check(joined.push(magnitude.view(0,Layout::BytesOnly,stamp(5,1)))==Status::incompatible_contract,
              "source cannot replace the declared native representation with a fixed-endian matrix");
    }
    check(joined.available==20,"incompatible representation cannot expose new or stale results");
}
void joined_provenance_and_recovery(const ConfiguredProcessingNode& node,JoinedStage& joined) {
    Stage direct(node);
    Snapshot magnitude(node.inputs[0],4,false,1./60),phase(node.inputs[1],4,true,1./60);
    magnitude.generate(5);phase.generate(8);
    std::array<SnapshotFrame,2> slots;
    const auto time=stamp(5,1);
    check(direct.process(bind(slots,node,magnitude,phase,Layout::BytesOnly,time))==Status::ok,"reference for same-provenance retry");
    const auto magnitude_input=magnitude.view(0,Layout::Alias,time);
    auto wrong=time;++wrong.source_sequence;
    check(joined.push(magnitude_input)==Status::ok && joined.push(phase.view(1,Layout::Alias,wrong))==Status::ok &&
          joined.available==20,"mismatched source sequence cannot complete a pair");
    auto retry=time;++retry.sequence;
    check(joined.push(phase.view(1,Layout::Offset,retry))==Status::ok,"fresh lane publication matches the retained provenance");
    joined.matches(direct,5);
    const auto rejected=stamp(7,1);
    check(joined.push(magnitude.view(0,Layout::Alias,rejected))==Status::ok,"next magnitude is admitted");
    phase.logical[phase.rows*phase.columns-1]=std::numeric_limits<float>::infinity();
    const auto failures=joined.unavailable;
    check(joined.push(phase.view(1,Layout::Alias,rejected))==Status::invalid_argument &&
          joined.available==25 && joined.unavailable>failures,"nonfinite phase invalidates the join without stale results");
    joined_layout(node,joined,Layout::Alias,8,6);
}
void latch_transport(const ConfiguredProcessingNode& node) {
    JoinedStage joined(node,profile());
    joined_layout(node,joined,Layout::Alias,1,1);
    joined_layout(node,joined,Layout::Offset,2,2);
    joined_layout(node,joined,Layout::Padded,3,3);
    joined_layout(node,joined,Layout::ColumnStrided,4,4);
    rejects_incompatible_ingress(node,joined);
    joined_provenance_and_recovery(node,joined);
}

struct OverlapObservation {
    std::array<std::size_t,2> rows{};
    std::size_t calls=0;
    void inspect(std::span<const NumericOperationInput> inputs) {
        ++calls;rows={};
#ifndef BARELIEF_SPECTRAL_OVERLAP_BASELINE
        for(const auto& input:inputs)if(input.port<rows.size())rows[input.port]=input.overlap.prefix_rows();
#else
        static_cast<void>(inputs);
#endif
    }
    void expect(std::array<std::size_t,2> expected) const {
#ifdef BARELIEF_SPECTRAL_OVERLAP_BASELINE
        expected={};
#endif
        if(rows!=expected){
            std::fprintf(stderr,"overlap call %zu: got %zu/%zu expected %zu/%zu\n",calls,rows[0],rows[1],expected[0],expected[1]);
            check(false,"runtime witness reports the expected per-lane prefix");
        }
    }
};
class ObservedProcessor final:public PreparedNumericOperation {
public:
    ObservedProcessor(std::unique_ptr<PreparedNumericOperation> inner,OverlapObservation& observation):
        inner_(std::move(inner)),observation_(observation){}
    std::unique_ptr<PreparedNumericOperation> clone() const override {
        return std::make_unique<ObservedProcessor>(inner_->clone(),observation_);
    }
    Status copy_state_from(const PreparedNumericOperation& prior) noexcept override {
        const auto* observed=dynamic_cast<const ObservedProcessor*>(&prior);
        return observed?inner_->copy_state_from(*observed->inner_):Status::incompatible_contract;
    }
    void reset() noexcept override {inner_->reset();}
    bool owned_resources(ProcessingResources& output) const noexcept override {
        return inner_->owned_resources(output) && numeric_operation_add_bytes(output.plan_bytes,sizeof(*this));
    }
    Status process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
                   NumericOperationControl control) noexcept override {
        observation_.inspect(inputs);
        return inner_->process(inputs,outputs,control);
    }
private:
    std::unique_ptr<PreparedNumericOperation> inner_;
    OverlapObservation& observation_;
};
class ObservedFactory final:public NumericOperationFactory {
public:
    ObservedFactory(std::shared_ptr<const NumericOperationFactory> inner,OverlapObservation& observation):
        inner_(std::move(inner)),observation_(observation){}
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& output) const override {
        return inner_->describe(node,output);
    }
    ProcessingSupport assess(const NumericOperationNodeView& node,const NumericOperationProfile& p) const noexcept override {
        auto support=inner_->assess(node,p);
        if(!numeric_operation_add_bytes(support.resources.plan_bytes,sizeof(ObservedProcessor)))return {};
        return support;
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor> description,const NumericOperationProfile& p,
                   std::unique_ptr<PreparedNumericOperation>& output) const override {
        std::unique_ptr<PreparedNumericOperation> inner;
        const auto status=inner_->prepare(std::move(description),p,inner);
        if(status==Status::ok)output=std::make_unique<ObservedProcessor>(std::move(inner),observation_);
        return status;
    }
private:
    std::shared_ptr<const NumericOperationFactory> inner_;
    OverlapObservation& observation_;
};
NumericRuntimeProfile observed_profile(OverlapObservation& observation) {
    auto p=profile();
    p.operation_factory=std::make_shared<ObservedFactory>(p.operation_factory,observation);
    return p;
}
struct RollingInputs {
    Snapshot magnitude,phase;
    std::array<SnapshotFrame,2> storage;
    RollingInputs(const ConfiguredProcessingNode& node,std::size_t length,std::size_t origin,std::uint64_t epoch,
                  double step=1./60,bool silent=false):
        magnitude(node.inputs[0],length,false,step),phase(node.inputs[1],length,true,step) {
        generate(magnitude,origin,step,silent);generate(phase,origin,step,silent);
        auto time=stamp(origin+length,epoch);time.discontinuity=false;
        time.timestamp_ticks=std::int64_t(origin+length);
        storage[0]=magnitude.view(0,Layout::Alias,time);
        storage[1]=phase.view(1,Layout::Alias,time);
    }
    static void generate(Snapshot& input,std::size_t origin,double step,bool silent) {
        input.generate(origin,silent,true);
        axis_bytes(input.coordinates[0],input.contract.coordinates[0],input.rows,step,origin);
    }
    void ramp(std::size_t origin) {
        for(std::size_t row=0;row<magnitude.rows;++row){
            // Compute the ramp fraction first to keep all source cells finite.
            const float level=1.9e38f*(float(std::min<std::size_t>(origin+row,4))*.25f);
            for(std::size_t bin=2;bin<4;++bin){
                magnitude.logical[row*magnitude.columns+bin]=level;
                phase.logical[row*phase.columns+bin]=0.f;
            }
        }
    }
};
struct RollingFixture {
    const ConfiguredProcessingNode& node;
    OverlapObservation observation;
    NumericRuntimeProfile prepared_profile=observed_profile(observation);
    JoinedStage joined;
    Stage reference;
    std::uint64_t digest=seed;
    explicit RollingFixture(const ConfiguredProcessingNode& value):node(value),joined(node,prepared_profile),reference(node){}
    void compare(RollingInputs& rows,std::array<std::size_t,2> witness) {
        check(reference.process(rows.storage)==Status::ok,"original full-batch path completes the same snapshot");
        check(joined.available%5==0,"complete groups of five published outputs");
        joined.matches(reference,joined.available/5);
        observation.expect(witness);
        for(auto item:joined.digests)digest=hash(digest,item);
    }
    void publish(RollingInputs& rows,std::array<std::size_t,2> witness,bool phase_first=false) {
        const auto first=std::size_t(phase_first),before=joined.available;
        check(joined.push(rows.storage[first])==Status::ok && joined.available==before,"first lane waits for the join");
        check(joined.push(rows.storage[1-first])==Status::ok && joined.available==before+5,"paired snapshot publishes all outputs");
        compare(rows,witness);
    }
    void publish(std::size_t frames,std::size_t origin,std::array<std::size_t,2> witness,bool phase_first=false) {
        RollingInputs rows(node,frames,origin,1);
        publish(rows,witness,phase_first);
    }
};
std::uint64_t rolling_overlap(const ConfiguredProcessingNode& node) {
    RollingFixture run(node);
    run.publish(548,0,{});run.publish(560,0,{548,548});
    run.publish(589,0,{560,560});run.publish(600,1,{588,588});
    run.publish(600,13,{588,588},true);
    RollingInputs shift(node,600,25,1);
    auto duplicate=shift.storage[0];duplicate.stamp.sequence-=12;
    const auto before=run.joined.available;
    check(run.joined.push(duplicate)==Status::invalid_argument && run.joined.available==before,
        "stale shifted sequence is rejected without retry or publication");
    shift.magnitude.logical[100*shift.magnitude.columns+17]+=8.f;
    run.publish(shift,{0,588});
    run.publish(600,37,{0,588});
    run.publish(600,49,{588,588},true);
    return run.digest;
}
std::uint64_t rolling_rejection(const ConfiguredProcessingNode& node) {
    RollingFixture run(node);run.publish(600,0,{});
    RollingInputs next(node,600,12,1);
    auto different=next.storage[1];++different.stamp.source_sequence;
    const auto before=run.joined.available;
    check(run.joined.push(next.storage[0])==Status::ok && run.joined.push(different)==Status::ok &&
          run.joined.available==before,"mismatched second lane holds publication");
    ++next.storage[1].stamp.sequence;
    check(run.joined.push(next.storage[1])==Status::ok && run.joined.available==before+5,"repeated second lane completes the valid pair");
    run.compare(next,{588,0});
    RollingInputs failure(node,600,24,1);
    std::fill_n(failure.magnitude.logical.data(),failure.magnitude.columns,std::numeric_limits<float>::max());
    check(run.joined.push(failure.storage[0])==Status::ok &&
          run.joined.push(failure.storage[1])==Status::invalid_argument,"finite-input arithmetic failure rejects the whole result");
    check(run.joined.available==before+5 && run.joined.unavailable!=0,"failed batch exposed no stale outputs");
    run.publish(600,36,{});
    RollingInputs unavailable(node,600,48,1);
    unavailable.storage[1].stamp.available=false;unavailable.storage[1].value.storage={};
    check(run.joined.push(unavailable.storage[0])==Status::ok &&
          run.joined.push(unavailable.storage[1])==Status::ok,"unavailable mate invalidates the old overlap");
    run.publish(600,60,{});
    return run.digest;
}
std::uint64_t warmup_fallback(const ConfiguredProcessingNode& node) {
    RollingFixture run(node);
    RollingInputs old(node,589,0,1);old.ramp(0);run.publish(old,{});
    RollingInputs next(node,600,1,1);next.ramp(1);
    run.publish(next,{588,588});
    return run.digest;
}
std::uint64_t rolling_lifecycle(const ConfiguredProcessingNode& node,double step) {
    RollingFixture run(node);
    RollingInputs first(node,32,0,1,step,true);run.publish(first,{});
    RollingInputs growing(node,44,0,1,step,true);run.publish(growing,{32,32});
    RollingInputs next(node,56,0,1,step,true);
    const auto clone=run.joined.executor.snapshot_preparation_base();
    check(clone.plan && clone.context,"clone actual prepared paired state");
    check(run.joined.push(next.storage[0],clone)==Status::ok && run.joined.push(next.storage[1],clone)==Status::ok,"cloned graph publishes");
    run.compare(next,{});
    run.joined.apply(node,run.prepared_profile);
    run.publish(next,{});
    RollingInputs reset(node,0,0,2,step,true);reset.storage[0].stamp.discontinuity=true;reset.storage[1].stamp.discontinuity=true;
    run.publish(reset,{});
    RollingInputs recovered(node,32,0,2,step,true);run.publish(recovered,{});
    RollingInputs padded(node,44,0,2,step,true);
    padded.storage[0]=padded.magnitude.view(0,Layout::ColumnStrided,padded.storage[0].stamp);
    // Task ingress owns a canonical copy. Its identical logical prefix is
    // provable regardless of the caller's original column stride.
    run.publish(padded,{32,32});
    RollingInputs changed(node,56,0,2,step,true);
    changed.magnitude.logical[9]=0.5f;
    changed.storage[0]=changed.magnitude.view(0,Layout::ColumnStrided,changed.storage[0].stamp);
    run.publish(changed,{0,44});
    return run.digest;
}
std::uint64_t overlap_regression() {
    const auto graph=madmom_unified::make().finish();const auto& node=stage_node(graph,9);
    auto value=hash(rolling_overlap(node),rolling_rejection(node));value=hash(value,warmup_fallback(node));
    rhythm_frontend::Profile alternate;alternate.hop_samples=601;
    const auto fractional=madmom_unified::make(alternate).finish();
    return hash(value,rolling_lifecycle(stage_node(fractional,9),601./36000));
}
void rolling_phase_variants() {
    const auto graph=madmom_unified::make().finish();
    for(const auto method:{4u,6u,7u,8u,10u}){
        auto node=stage_node(graph,method);
        auto& parameters=std::get<TransformProcessingParameters>(node.parameters).values;
        for(auto& parameter:parameters)
            if(parameter.key=="lag")parameter.value=NumericLiteral{std::uint64_t{7}};
        RollingFixture run(node);
        run.publish(5,0,{});
        run.publish(10,0,{5,5});
        run.publish(24,0,{10,10});
        run.publish(24,4,{20,20},true);
        RollingInputs changed(node,24,8,1);
        changed.phase.logical[3*changed.phase.columns+5]+=.5f;
        run.publish(changed,{20,0});
        run.publish(24,12,{20,20});
    }
}
void wide_phase_mask_stays_on_full_snapshots() {
    const auto graph=madmom_unified::make().finish();
    auto node=stage_node(graph,4);
    auto& parameters=std::get<TransformProcessingParameters>(node.parameters).values;
    for(auto& parameter:parameters)
        if(parameter.key=="temporal_maximum")parameter.value=NumericLiteral{std::uint64_t{3}};
    RollingFixture run(node);
    run.publish(12,0,{});
    run.publish(24,0,{});
    run.publish(24,4,{},true);
}
std::uint64_t regression() {
    const auto graph=madmom_unified::make().finish();auto result=seed;
    for(std::size_t method=0;method<12;++method){
        const auto& node=stage_node(graph,method);
        result=hash(result,verify_layouts(node,0,1./60,true,0));
        result=hash(result,verify_layouts(node,1,1./60,true,0));
        result=hash(result,verify_layouts(node,12,1./60,false,541));
    }
    rhythm_frontend::Profile alternate;alternate.hop_samples=601;
    const auto fractional=madmom_unified::make(alternate).finish();
    result=hash(result,verify_layouts(stage_node(fractional,4),23,601./36000,false,19));
    const auto& complex=stage_node(graph,9);
    rejects_false_float_span(complex);latch_transport(complex);return result;
}
void benchmark() {
    const auto graph=madmom_unified::make().finish();const auto& node=stage_node(graph,9);
    Stage stage(node);Snapshot magnitude(node.inputs[0],600,false,1./60),phase(node.inputs[1],600,true,1./60);
    check(magnitude.columns==2049 && phase.columns==2049,"mature shared FFT snapshot geometry");
    std::array<SnapshotFrame,2> slots;
    std::array<std::int64_t,5> wall_ns{};auto digest=seed;
    for(std::size_t index=0;index<=wall_ns.size();++index){
        magnitude.generate(index*12);phase.generate(index*12);
        const auto time=stamp(index+1,1);const auto inputs=bind(slots,node,magnitude,phase,Layout::Alias,time);
        const auto started=std::chrono::steady_clock::now();
        const auto status=stage.process(inputs);
        const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count();
        check(status==Status::ok,"paired mature ComplexDifference snapshot process succeeds");
        digest=hash(digest,stage.published(time));
        if(index)wall_ns[index-1]=elapsed;
    }
    ProcessingResources retained;
    check(stage.op->owned_resources(retained),"query actual operation payload accounting");
    std::printf("{\"scenario\":\"complex-difference\",\"rows\":600,\"bins\":2049,\"warmups\":1,\"self_ns\":[");
    for(std::size_t index=0;index<wall_ns.size();++index)std::printf("%s%lld",index?",":"",static_cast<long long>(wall_ns[index]));
    std::printf("],\"golden\":\"%016llx\",\"plan_bytes\":%zu,\"scratch_bytes\":%zu,\"stack_bound_bytes\":%zu}\n",
        static_cast<unsigned long long>(digest),retained.plan_bytes,retained.scratch_bytes,retained.stack_bytes);
}
}
void* operator new(std::size_t bytes) {++allocations;if(auto* p=std::malloc(bytes?bytes:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void* operator new[](std::size_t bytes) {return ::operator new(bytes);}
void operator delete[](void* p) noexcept {::operator delete(p);}
void operator delete[](void* p,std::size_t) noexcept {::operator delete(p);}
int main(int argc,char** argv) {
    if(argc==2 && std::string_view(argv[1])=="--benchmark"){benchmark();return 0;}
    check(argc==1,"usage: spectral_novelty_transport_tests [--benchmark]");
    std::printf("SpectralNovelty transport: 12 variants, five ports, layouts, short/fractional, validation, ownership, provenance retry, clone/reset, no allocations; golden=%016llx\n",
        static_cast<unsigned long long>(regression()));
    std::printf("SpectralNovelty owned latch overlap: 600x2049, replay/failure/reset/clone/Apply; golden=%016llx\n",
        static_cast<unsigned long long>(overlap_regression()));
    rolling_phase_variants();
    wide_phase_mask_stays_on_full_snapshots();
}
