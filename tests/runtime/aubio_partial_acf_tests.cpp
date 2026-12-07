// SPDX-License-Identifier: AGPL-3.0-or-later
#include "aubio_btrack_adapted_fixture.h"
#include "../../libs/rhythm_graph_adapters/src/pcm_stage_operations.h"
#include <domain/numeric/correlation_ports.h>
#include <dsp_kernels/correlation.h>
#include <rhythm_graph_adapters/stage_ports.h>
#include <rhythm_reference_ports/context_beat_sequence.h>
#include <cfenv>
#include <limits>
#include <stdexcept>
#if defined(__MINGW64__) && defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace {
using namespace adapted_test;
using namespace rhythm_reference_ports;
namespace context_sequence_ports=rhythm_graph_adapters::context_sequence_ports;
namespace peak_picker_ports=rhythm_graph_adapters::peak_picker_ports;
constexpr std::size_t window_frames=480,refresh_frames=12;

constexpr std::size_t triangular(std::size_t count) noexcept {return count*(count+1)/2;}
constexpr bool available_on_time(std::size_t window,std::size_t period) noexcept {
    if(!period || period>window)return false;
    for(std::size_t slot=1;slot<=period;++slot)
        if(triangular(window-period+slot)<slot*triangular(window)/period)return false;
    return true;
}
bool equal_bits(std::span<const float> left,std::span<const float> right) {
    return left.size()==right.size() && std::equal(left.begin(),left.end(),right.begin(),[](float a,float b){
        return std::bit_cast<std::uint32_t>(a)==std::bit_cast<std::uint32_t>(b);
    });
}
bool direct(std::span<const float> raw,std::span<float> output) {
    return dsp_kernels::linear_crosscorrelation(raw,raw,0,output,dsp_kernels::CorrelationNormalization::Unbiased);
}
template<std::size_t Size> void append_raw(std::array<float,Size>& raw,float current) {
    std::rotate(raw.begin(),raw.begin()+1,raw.end());
    raw.back()=current;
}

// Test proof only. The temporary state also makes malformed-call assertions
// atomic; it is not a proposed graph operation or a storage/cost witness.
template<std::size_t Window,std::size_t Period> struct PartialAcfProof {
    std::array<float,Window> sums{},result{};
    std::size_t slot=0,newer=0,lag=0,pairs=0,last_work=0;
    bool due=false;
    bool operator==(const PartialAcfProof&) const = default;

    bool pair(std::span<const float> raw,std::size_t shift) {
        if(newer>=Window-shift)return false;
        const auto value=sums[lag]+raw[shift+newer]*raw[shift+newer-lag];
        if(!std::isfinite(value))return false;
        sums[lag]=value;
        if(++lag>newer){++newer;lag=0;}
        ++pairs;
        return true;
    }
    void finish() {
        for(std::size_t i=0;i<Window;++i)result[i]=sums[i]/float(Window-i);
        sums.fill(0.f);
        slot=newer=lag=pairs=0;
    }
    bool advance(std::span<const float> raw) {
        const auto target=++slot*triangular(Window)/Period;
        last_work=target-pairs;
        while(pairs<target)if(!pair(raw,Period-slot))return false;
        due=slot==Period;
        if(due)finish();
        return true;
    }
    bool accept(std::span<const float> raw) {
        if(!available_on_time(Window,Period) || raw.size()!=Window ||
            !std::ranges::all_of(raw,[](float value){return std::isfinite(value);}))return false;
        auto next=*this;
        if(!next.advance(raw))return false;
        *this=next;
        return true;
    }
};
using AubioProof=PartialAcfProof<window_frames,refresh_frames>;
using RawWindow=std::array<float,window_frames>;

template<std::size_t Size> void check_analytic(const std::array<float,Size>& raw,const std::array<float,Size>& exact) {
    PartialAcfProof<Size,1> proof;
    check(proof.accept(raw) && proof.due && equal_bits(proof.result,exact),"independent small ACF constants");
    std::array<float,Size> ordinary{};
    check(direct(raw,ordinary) && equal_bits(ordinary,exact),"current direct kernel agrees with small constants");
}
void check_geometry() {
    const std::array<float,3> ramp{1,2,3};
    check_analytic(ramp,std::array<float,3>{14.f/3,4,3});
    check_analytic(std::array<float,4>{2,0,0,3},std::array<float,4>{13.f/4,0,0,6});
    check_analytic(std::array<float,4>{1,1,1,1},std::array<float,4>{1,1,1,1});
    check_analytic(std::array<float,4>{1,-1,1,-1},std::array<float,4>{1,-1,1,-1});
    PartialAcfProof<3,3> short_plan;
    check(!available_on_time(3,3) && !short_plan.accept(ramp) && short_plan.slot==0,"abstract W=P=3 first-slot shortage");
    PreparedContextBeatSequence tracker;ContextBeatSequenceConfig configuration;
    configuration.tracker.window=3;configuration.tracker.refresh_frames=3;
    check(!tracker.prepare(configuration),"abstract W=P=3 is not a configured Aubio tracker");
    check(available_on_time(window_frames,refresh_frames) && triangular(window_frames)==115440 &&
        triangular(window_frames-refresh_frames)==109746,"W480/P12 availability certificate");
}
void check_refusals(AubioProof& proof,const RawWindow& raw) {
    const auto saved=proof;
    check(!proof.accept(std::span(raw).first(raw.size()-1)) && proof==saved,"short frame leaves all planned state unchanged");
    auto invalid=raw;invalid.back()=std::numeric_limits<float>::quiet_NaN();
    check(!proof.accept(invalid) && proof==saved,"nonfinite frame leaves all planned state unchanged");
    invalid.fill(std::numeric_limits<float>::max());
    RawWindow ordinary{};
    check(!direct(invalid,ordinary) && !proof.accept(invalid) && proof==saved,"finite dot overflow cannot complete or advance the proof");
}
void check_due(const AubioProof& proof,const RawWindow& raw) {
    RawWindow ordinary{};
    check(proof.due && direct(raw,ordinary) && equal_bits(proof.result,ordinary),"due equality with actual Float32 direct kernel");
}
bool same_frame(const ContextBeatFrame& a,const ContextBeatFrame& b) {
    return equal_bits(std::array{a.source_tactus,a.period_samples,a.bpm,a.confidence},
                      std::array{b.source_tactus,b.period_samples,b.bpm,b.confidence}) &&
        a.beat_sample==b.beat_sample && a.silent==b.silent && a.scheduled==b.scheduled;
}
struct TrackerCheck {
    PreparedContextBeatSequence ordinary,phased;
    RawWindow weights{};
    TrackerCheck() {
        ContextBeatSequenceConfig config;
        config.hop_samples=600;config.tracker={window_frames,60.f,120.f,2.718f,18.f,refresh_frames};
        check(ordinary.prepare(config) && phased.prepare(config) && ordinary.tracker().step()==refresh_frames &&
            context_detection_weights(config.tracker,weights),"existing W480/P12 tracker and actual recency kernel");
    }
    void accept(const RawWindow& raw,const AubioProof& proof) {
        RawWindow reversed{},acf{};
        for(std::size_t i=0;i<raw.size();++i)reversed[raw.size()-1-i]=raw[i]*weights[i];
        check(direct(raw,acf),"the normal tracker receives a full current ACF each frame");
        ContextBeatFrame a{},b{};
        if(proof.due){
            const auto time=phased.last_beat_sample();
            check(!phased.process(reversed,{},false,b) && same_frame(b,{}) &&
                phased.last_beat_sample()==time,"the current due tracker refuses an incomplete ACF");
        }
        check(ordinary.process(reversed,acf,false,a) &&
            phased.process(reversed,proof.due?proof.result:acf,false,b) && same_frame(a,b) &&
            ordinary.poll_tatum()==phased.poll_tatum() && ordinary.last_tatum_sample()==phased.last_tatum_sample(),
            "same beat/tatum/period/confidence through the original consumer boundary");
    }
};
float odf_sample(std::size_t n) {
    const auto centered=int((n*101)%317)-159;
    return std::ldexp(float(centered)/37.f,int(n%13)-6);
}
void check_planned_cycles() {
    AubioProof proof,other;RawWindow raw{},changed{};
    TrackerCheck tracker;
    for(std::size_t n=1;n<=24;++n){
        if(n==12 || n==13 || n==24)check_refusals(proof,raw);
        check(proof.accept(raw) && other.accept(changed) && proof.due==(n%refresh_frames==0) &&
            proof.last_work==9620,"each sequential slot executes its exact eligible pair budget");
        if(proof.due){
            check_due(proof,raw);check_due(other,changed);
            check(equal_bits(proof.result,other.result)==(n==12),
                "current d12 is excluded at q12 and affects the next due window");
        }
        tracker.accept(raw,proof);
        append_raw(raw,n==12?33.25f:odf_sample(n));
        append_raw(changed,n==12?-81.75f:odf_sample(n));
    }
    proof={};
    for(std::size_t i=0;i<raw.size();++i)raw[i]=odf_sample(i+24);
    for(std::size_t n=1;n<=refresh_frames;++n){
        check(proof.accept(raw),"full adversarial signed, non-integer history admitted");
        if(proof.due)check_due(proof,raw);
        append_raw(raw,odf_sample(n+raw.size()+24));
    }
}

PortIdentity graph_input(const NumericProcessingGraph& graph,NodeId node,PortId port) {
    const auto found=std::ranges::find_if(graph.edges,[&](const auto& edge){return edge.to==node && edge.input_port==port;});
    check(found!=graph.edges.end(),"declared live graph input");
    return {found->from,found->output_port};
}
struct GraphWitness {
    enum Stage : unsigned {Odf,Window,Raw,Acf,Tracker,Count};
    struct Key {
        std::uint64_t ticket,epoch,sequence;
        std::int64_t tick;
        bool operator==(const Key&) const = default;
    };
    struct Row {
        Key key{};
        std::array<float,window_frames+1> values{};
    };
    std::array<PortIdentity,Count> ports;
    std::array<std::array<Row,24>,Count> rows{};
    std::array<std::size_t,Count> frames{};
    static void receive(void* raw,const NumericPortFrameView& event) {
        auto& self=*static_cast<GraphWitness*>(raw);
        const auto found=std::ranges::find(self.ports,event.identity);
        if(found==self.ports.end() || event.direction!=PortDirection::Output)return;
        check(event.status==Status::ok && event.frame.stamp.available,"normal graph supplies fresh inputs on every call");
        const auto stage=Stage(found-self.ports.begin());
        const auto& view=std::get<NumericView>(event.frame.payload);
        const auto size=stage==Odf?1:window_frames+(stage==Window);
        const auto& cause=event.causal_frame;
        check(event.causal_ticket && cause.epoch==event.frame.stamp.epoch && view.actual[0]==size &&
            self.frames[stage]<self.rows[stage].size(),"bounded live view with actual causal identity and shape");
        auto& row=self.rows[stage][self.frames[stage]++];
        row.key={event.causal_ticket,cause.epoch,cause.sequence,cause.timestamp_ticks};
        for(std::size_t i=0;i<size;++i)row.values[i]=number(view,i);
    }
};
void check_graph_keys(const GraphWitness& witness,const Seen& seen,std::size_t begin,std::size_t count) {
    check(seen.frames==begin+count,"exact number of real FrameBuffer markers");
    for(unsigned stage=0;stage<GraphWitness::Count;++stage){
        check(witness.frames[stage]==count,"no missing or duplicate values within a live producer role");
        for(std::size_t i=0;i<count;++i){
            const auto& stamp=seen.stamps[begin+i];
            const GraphWitness::Key actual{seen.frame_tickets[begin+i],stamp.epoch,stamp.sequence,stamp.timestamp_ticks};
            check(witness.rows[stage][i].key==actual,"ordered role rows join only to the actual same causal window");
        }
    }
}
void check_graph_values(const GraphWitness& witness,std::size_t count) {
    AubioProof proof;
    RawWindow previous{},held{};
    std::size_t changes=0,updates=0,nonzero_updates=0;
    for(std::size_t i=0;i<count;++i){
        const auto current=witness.rows[GraphWitness::Odf][i].values.front();
        const auto window=std::span(witness.rows[GraphWitness::Window][i].values);
        const auto raw=std::span(witness.rows[GraphWitness::Raw][i].values).first(window_frames);
        const auto acf=std::span(witness.rows[GraphWitness::Acf][i].values).first(window_frames);
        const auto tracker=std::span(witness.rows[GraphWitness::Tracker][i].values).first(window_frames);
        check(equal_bits(window.first(window_frames),previous) && equal_bits(window.last(1),std::span(&current,1)),
            "actual Window startup padding and current ODF tail");
        check(equal_bits(raw,previous) && proof.accept(raw),"actual extracted history excludes precisely the current ODF");
        if(proof.due){
            check(equal_bits(acf,proof.result),"independent phased result equals live DirectCorrelation bits");
            std::ranges::copy(acf,held.begin());++updates;
            nonzero_updates+=acf.front()>0.f;
        }
        check(equal_bits(tracker,held),"current tracker keeps its last due result between updates");
        changes+=!equal_bits(std::span(&current,1),std::span(previous).last(1));
        append_raw(previous,current);
    }
    check(changes && nonzero_updates && updates==count/refresh_frames,"nonvacuous actual graph cycles and exact due count");
}
void feed_graph_witness(Fixture& fixture,std::size_t frames,bool silent_first_window=false) {
    std::array<float,4096> packet{};
    const auto size=4096+(frames-1)*600;
    for(std::size_t offset=0;offset<size;offset+=packet.size()){
        const auto count=std::min(packet.size(),size-offset);
        if(!silent_first_window || offset)
            for(std::size_t i=0;i<count;++i)packet[i]=sample((i+offset)%1901,36000);
        fixture.feed(std::span(packet).first(count));
    }
}
void check_live_graph() {
    auto builder=rhythm_frontend::make({},36000);
    const auto ports=aubio_adapted::append(builder,rhythm_frontend::endpoints());
    auto graph=builder.finish();
    const auto raw=graph_input(graph,ports.context.node,context_sequence_ports::history_input);
    const auto window=graph_input(graph,raw.node,0);
    const auto odf=graph_input(graph,window.node,0);
    const auto acf=graph_input(graph,ports.context.node,context_sequence_ports::autocorrelation_input);
    check(odf.node==ports.tempo_peak.node && odf.port==peak_picker_ports::thresholded &&
        graph_input(graph,acf.node,PortId(CorrelationInput::Reference))==raw &&
        graph_input(graph,acf.node,PortId(CorrelationInput::Compared))==raw,"actual raw Window/Extract/DirectCorrelation path");
    auto witness=std::make_unique<GraphWitness>();
    witness->ports={odf,window,raw,acf,PortIdentity{ports.context.node,context_sequence_ports::autocorrelation}};
    Fixture fixture(std::move(graph));fixture.observer=GraphWitness::receive;fixture.observer_user=witness.get();
    feed_graph_witness(fixture,24);
    check_graph_keys(*witness,fixture.seen,0,24);check_graph_values(*witness,24);
    witness->frames={};
    fixture.epoch=fixture.producer_epoch=2;fixture.position=0;
    feed_graph_witness(fixture,12,true);
    check(fixture.seen.stamps[24].epoch==2,"actual new FrameBuffer epoch");
    check_graph_keys(*witness,fixture.seen,24,12);check_graph_values(*witness,12);
}

namespace pcm=rhythm_graph_adapters::detail;
constexpr std::size_t tracker_ports=14,parity_frames=36;
constexpr std::size_t context_capacity=48;

NumericProcessingGraph acf_graph(bool due_only,bool progressive=false) {
    aubio_adapted::Config config;
    config.due_only_autocorrelation=due_only;
    config.progressive_autocorrelation=progressive;
    return aubio_adapted::make({},config,36000).finish();
}
const ConfiguredProcessingNode& context_node(const NumericProcessingGraph& graph) {
    const auto found=std::ranges::find(graph.nodes,12009,&ConfiguredProcessingNode::id);
    check(found!=graph.nodes.end(),"actual Aubio context sequence");
    return *found;
}
bool same_stamp(const FrameStamp& a,const FrameStamp& b) {
    return a.sequence==b.sequence && a.generation==b.generation && a.epoch==b.epoch &&
        a.graph_revision==b.graph_revision && a.source_sequence==b.source_sequence && a.producer_epoch==b.producer_epoch &&
        a.timestamp_ticks==b.timestamp_ticks && a.stream_id==b.stream_id && a.available==b.available &&
        a.discontinuity==b.discontinuity && a.sample_begin==b.sample_begin && a.sample_count==b.sample_count &&
        a.latency_samples==b.latency_samples && a.has_sample_interval==b.has_sample_interval &&
        a.latency_seconds==b.latency_seconds && a.frequency_dependent_latency==b.frequency_dependent_latency;
}

struct ContextParityTrace {
    struct Stamp {
        FrameStamp value;
        std::array<char,128> stream{};
        void retain(FrameStamp stamp) {
            check(stamp.stream_id.size()<=stream.size(),"bounded source stream identity");
            std::ranges::copy(stamp.stream_id,stream.begin());
            value=stamp;value.stream_id={stream.data(),stamp.stream_id.size()};
        }
    };
    struct Row {
        std::uint64_t ticket=0;
        Status status=Status::unavailable;
        Stamp stamp,cause;
        DType dtype=DType::Float32;
        std::array<std::size_t,2> actual{};
        std::array<std::uint64_t,window_frames> bits{};
    };
    std::array<std::array<Row,context_capacity>,tracker_ports> rows{};
    std::array<std::size_t,tracker_ports> count{};
    std::array<Stamp,context_capacity> marker{};
    std::size_t external_acf=0,markers=0;
    static void receive(void* raw,const NumericPortFrameView& event) {
        if(event.direction!=PortDirection::Output)return;
        auto& self=*static_cast<ContextParityTrace*>(raw);
        if(event.identity==PortIdentity{10003,0}){
            check(self.markers<context_capacity,"bound actual analysis window markers");
            self.marker[self.markers++].retain(event.causal_frame);
        }
        if(event.identity.node==12032 && event.identity.port==0){
            check(event.frame.stamp.available && event.status==Status::ok,"stock DirectCorrelation produces a current row");
            ++self.external_acf;
        }
        if(event.identity.node!=12009)return;
        const auto port=event.identity.port;
        check(port<self.rows.size() && self.count[port]<context_capacity,"all context ports captured without truncation");
        auto& row=self.rows[port][self.count[port]++];
        const auto& view=std::get<NumericView>(event.frame.payload);
        row.ticket=event.causal_ticket;row.status=event.status;row.stamp.retain(event.frame.stamp);row.cause.retain(event.causal_frame);
        row.dtype=view.contract->dtype;row.actual=view.actual;
        check(row.actual[1]==1 && row.actual[0]<=row.bits.size(),"context scalar/vector extent");
        if(!row.stamp.value.available)return;
        for(std::size_t i=0;i<row.actual[0];++i)
            check(load_bits(view,{0,i,0},row.dtype,row.bits[i])==Status::ok,"exact context output bits");
    }
};
bool equal_publication(const ContextParityTrace::Row& x,const ContextParityTrace::Row& y) {
    return x.status==y.status && same_stamp(x.stamp.value,y.stamp.value) && same_stamp(x.cause.value,y.cause.value) &&
        x.actual==y.actual && x.dtype==y.dtype && x.bits==y.bits;
}
void check_context_parity(const Fixture& stock,const Fixture& due,const ContextParityTrace& a,const ContextParityTrace& b) {
    check(stock.seen.frames==parity_frames && due.seen.frames==parity_frames &&
        a.markers==parity_frames && b.markers==parity_frames &&
        a.external_acf==parity_frames && b.external_acf==0,"full stock correlation vs no external correlation in S2");
    for(std::size_t port=0;port<tracker_ports;++port){
        check(a.count[port]==parity_frames && b.count[port]==parity_frames,"nonvacuous continuity for all fourteen context outputs");
        for(std::size_t i=0;i<parity_frames;++i){
            const auto& x=a.rows[port][i];const auto& y=b.rows[port][i];
            check(x.ticket==stock.seen.frame_tickets[i] && y.ticket==due.seen.frame_tickets[i] &&
                same_stamp(x.cause.value,a.marker[i].value) && same_stamp(y.cause.value,b.marker[i].value),
                "each context output binds only to its own actual accepted window");
            check(x.status==Status::ok && x.stamp.value.available && equal_publication(x,y),
                "stock and opt-in preserve every output and source/window coordinate");
        }
    }
}
void check_due_graph() {
    auto stock=std::make_unique<Fixture>(acf_graph(false));
    auto due=std::make_unique<Fixture>(acf_graph(true));
    auto x=std::make_unique<ContextParityTrace>(),y=std::make_unique<ContextParityTrace>();
    stock->observer=due->observer=ContextParityTrace::receive;
    stock->observer_user=x.get();due->observer_user=y.get();
    for(auto* fixture:{stock.get(),due.get()}){
        feed_graph_witness(*fixture,24);
        fixture->epoch=fixture->producer_epoch=2;fixture->position=0;
        feed_graph_witness(*fixture,12,true);
    }
    check_context_parity(*stock,*due,*x,*y);
    for(const auto& row:std::span(y->rows[context_sequence_ports::onset_history]).first(parity_frames))
        check(std::ranges::all_of(row.bits,[](auto bits){return std::abs(std::bit_cast<float>(std::uint32_t(bits)))<=0x1p50f;}),
            "actual accepted graph raw histories stay inside the proved off-due bound");
    const auto& states=y->rows[context_sequence_ports::autocorrelation];
    check(states[10].bits.front()==0 && states[11].bits.front()!=0 && states[12].bits==states[11].bits &&
        states[24].stamp.value.epoch==2 && states[34].bits.front()==0 && states[35].bits.front()!=0,
        "first real update at accepted frame12 and again only at frame12 after epoch reset");
}

struct DueContextOperation {
    using Buffer=ControlOperation::Buffer;
    std::unique_ptr<PreparedNumericOperation> processor;
    std::array<NumericBufferContract,4> input_contracts{};
    std::array<PlaneLayout,4> input_planes{};
    std::array<NumericBufferContract,tracker_ports> output_contracts{};
    std::array<PlaneLayout,tracker_ports> output_planes{};
    std::array<Buffer,tracker_ports> buffers{};
    std::array<NumericOperationOutput,tracker_ports> outputs{};
    std::array<NumericOperationInput,4> inputs{};
    RawWindow raw{},weighted{},acf{};
    std::uint8_t silent=0;
    std::size_t input_count=0;
    explicit DueContextOperation(const ConfiguredProcessingNode& node) {
        const auto p=profile();std::shared_ptr<const NumericOperationDescriptor> descriptor;
        const auto physical=numeric_operation_node(node);
        check(p.operation_factory->describe(NumericOperationNodeView(physical),descriptor)==Status::ok,"normal context factory describe");
        check(p.operation_factory->prepare(descriptor,numeric_operation_profile(p),processor)==Status::ok,"normal context factory prepare");
        input_count=physical.inputs.size();
        if(input_count==3)check(descriptor->policy.inputs[2].use==NumericInputUse::Frame &&
            descriptor->policy.inputs[2].required,"S2 cannot consume retained weighted input as current");
        for(std::size_t i=0;i<input_count;++i)input_contracts[i]=physical.inputs[i].contract;
        for(std::size_t i=0;i<outputs.size();++i)output(i,physical.outputs[i].contract);
    }
    void output(std::size_t i,const NumericBufferContract& contract) {
        output_contracts[i]=contract;output_planes[i]={0,{dtype_descriptor(contract.dtype)->bytes,0}};
        outputs[i]={PortId(i),{&output_contracts[i],buffers[i].bytes,{&output_planes[i],1},
            {std::size_t(contract.shape.extents[0].maximum),1}}};
    }
    template<class T> void bind(std::size_t port,std::span<const T> values) {
        input_planes[port]={0,{sizeof(T),0}};
        auto& input=inputs[port];input.port=PortId(port);input.status=Status::ok;
        input.value={&input_contracts[port],std::as_bytes(values),{&input_planes[port],1},{values.size(),1}};
        if constexpr(std::is_same_v<T,float>)input.contiguous_float32=values;
    }
    Status process(bool complete_weighted=true) {
        bind(0,std::span<const float>(raw));bind(1,std::span<const std::uint8_t>(&silent,1));
        bind(2,std::span<const float>(weighted));
        if(input_count==4){bind(3,std::span<const float>(acf));if(!direct(raw,acf))inputs[3].status=Status::unavailable;}
        const auto before=allocations;
        const auto status=processor->process(std::span(inputs).first(complete_weighted?input_count:2),outputs,{});
        check(allocations==before,"prepared context does not allocate during processing");
        return status;
    }
};
void check_equal_outputs(const DueContextOperation& stock,const DueContextOperation& due) {
    for(std::size_t p=0;p<tracker_ports;++p){
        const auto& a=stock.outputs[p];const auto& b=due.outputs[p];
        const auto dtype=a.value.contract->dtype;
        check(a.status==Status::ok && b.status==Status::ok && a.value.actual==b.value.actual &&
            dtype==b.value.contract->dtype,"typed ordinary/S2 output status and extent");
        for(std::size_t i=0;i<a.value.actual[0];++i){
            std::uint64_t x=0,y=0;
            check(load_bits(a.value.view(),{0,i,0},dtype,x)==Status::ok &&
                load_bits(b.value.view(),{0,i,0},dtype,y)==Status::ok && x==y,"typed exact output payload");
        }
    }
}
void check_due_admission(const ConfiguredProcessingNode& stock,const ConfiguredProcessingNode& due) {
    const auto p=profile();const auto support=[&](const ConfiguredProcessingNode& candidate){
        const auto n=numeric_operation_node(candidate);
        return p.operation_factory->assess(NumericOperationNodeView(n),numeric_operation_profile(p)).supported;
    };
    check(stock.inputs.size()==4 && due.inputs.size()==3 && support(stock) && support(due),"opt-in selects three exact current source inputs");
    auto bad=due;
    bad.inputs.push_back(stock.inputs.back());
    check(!support(bad),"S2 refuses simultaneous external correlation");
    for(const auto set:{"refresh_frames","tracker_window"}){
        bad=due;
        auto& parameters=std::get<TransformProcessingParameters>(bad.parameters);
        auto setting=std::ranges::find_if(parameters.values,[set](const auto& value){return value.key==set;});
        check(setting!=parameters.values.end(),"explicit context geometry");
        setting->value=NumericLiteral(std::uint64_t(4));
        check(!support(bad),"S2 refuses unsupported geometry");
    }
}
void check_refused_frame(DueContextOperation& stock,DueContextOperation& due) {
    check(due.process(false)==Status::unavailable,"S2 refuses missing current weighted history");
    stock.raw.fill(std::numeric_limits<float>::max());due.raw=stock.raw;
    check(stock.process()==Status::unavailable && due.process()==Status::unavailable,"both paths refuse finite dot overflow before consuming");
    check(std::ranges::all_of(due.outputs,[](const auto& output){return output.status==Status::unavailable;}),
        "failed current input does not deliver a stale tracker result");
    stock.raw.fill(0.f);stock.raw.front()=std::numeric_limits<float>::quiet_NaN();due.raw=stock.raw;
    check(stock.process()==Status::invalid_argument && due.process()==Status::invalid_argument,"both paths refuse malformed raw input");
}
void check_due_operation() {
    const auto stock_graph=acf_graph(false),due_graph=acf_graph(true);
    const auto& stock_node=context_node(stock_graph);const auto& due_node=context_node(due_graph);
    check_due_admission(stock_node,due_node);
    DueContextOperation stock(stock_node),due(due_node);
    for(std::size_t n=1;n<=24;++n){
        if(n==3 || n==12)check_refused_frame(stock,due);
        stock.raw.fill(0.f);stock.raw.back()=n==2?0x1p60f:float(n);due.raw=stock.raw;
        stock.weighted.back()=float(n);due.weighted=stock.weighted;
        check(stock.process()==Status::ok && due.process()==Status::ok,"ordinary, due and wide-finite accepted frames");
        check_equal_outputs(stock,due);
        if(n==11 || n==12)check((number(due.outputs[10].value.view())>0.f)==(n==12),"refusals preserve the actual due position");
    }
}
void check_due_work() {
    TrackerCheck trackers;RawWindow raw{},scratch{},expected{},weighted{};
    std::size_t due_calls=0,skips=0,fallbacks=0,refusals=0;
    for(std::size_t n=1;n<=24;++n){
        const bool due=trackers.phased.update_due();
        if(n==3 || n==12){
            raw.fill(std::numeric_limits<float>::max());
            check(pcm::context_autocorrelation(raw,due,scratch)==pcm::ContextAcfResult::Refused &&
                trackers.phased.update_due()==due,"same private full-kernel branch refuses overflow off-duty and due");
            ++refusals;
        }
        raw.fill(0.f);raw.back()=n==2?0x1p60f:float(n);
        const auto work=pcm::context_autocorrelation(raw,due,scratch);
        if(work==pcm::ContextAcfResult::Computed){
            check(direct(raw,expected) && equal_bits(scratch,expected),"private current ACF has the exact ordinary unbiased bits");
            if(due)++due_calls;else ++fallbacks;
        }else{check(work==pcm::ContextAcfResult::Skipped && !due,"only admitted safe off-due work is skipped");++skips;}
        ContextBeatFrame frame;
        check(due?trackers.phased.process(weighted,scratch,false,frame):trackers.phased.process_between_updates(weighted,false,frame),
            "actual sequence chooses between updates after tested helper");
    }
    check(due_calls==2 && skips==21 && fallbacks==1 && refusals==2,"actual branch witness for full/skip/fallback/refusal");
    std::printf("AUBIO_DUE_ACF stock_graph=36 candidate_graph_due=3 candidate_graph_skips=33 witness_due=%zu witness_offdue_full=%zu witness_skips=%zu witness_overflow_full=%zu\n",
        due_calls,fallbacks,skips,refusals);
}

struct ProgressiveTrace {
    struct Row {
        pcm::ContextAcfWork work;
        Status status;
        std::size_t overlap;
    };
    std::array<Row,128> rows{};
    std::size_t size=0;
    void observe(std::span<const NumericOperationInput> inputs,pcm::ContextAcfWork work,Status status) {
        const auto raw=std::ranges::find(inputs,context_sequence_ports::history_input,&NumericOperationInput::port);
        check(size<rows.size(),"bounded actual tracker work witness");
        rows[size++]={work,status,raw!=inputs.end()?raw->overlap.prefix_rows():0};
    }
};
// Observe the same prepared processor and binding that the regular graph uses.
// The wrapper neither supplies origins nor chooses a computation.
class ObservedContext final:public PreparedNumericOperation {
public:
    ObservedContext(std::unique_ptr<PreparedNumericOperation> processor,ProgressiveTrace& trace):
        processor_(std::move(processor)),trace_(trace) {}
    std::unique_ptr<PreparedNumericOperation> clone() const override {
        return std::make_unique<ObservedContext>(processor_->clone(),trace_);
    }
    Status copy_state_from(const PreparedNumericOperation& source) noexcept override {
        const auto* other=dynamic_cast<const ObservedContext*>(&source);
        return other?processor_->copy_state_from(*other->processor_):Status::incompatible_contract;
    }
    void reset() noexcept override {processor_->reset();}
    bool owned_resources(ProcessingResources& resources) const noexcept override {
        return processor_->owned_resources(resources) && numeric_operation_add_bytes(resources.plan_bytes,sizeof(*this));
    }
    Status process(std::span<const NumericOperationInput> inputs,std::span<NumericOperationOutput> outputs,
        NumericOperationControl control) noexcept override {
        const auto status=processor_->process(inputs,outputs,control);
        trace_.observe(inputs,static_cast<const pcm::PcmStageOperation&>(*processor_).acf_work(),status);
        return status;
    }
private:
    std::unique_ptr<PreparedNumericOperation> processor_;
    ProgressiveTrace& trace_;
};
class ContextObserverFactory final:public NumericOperationFactory {
public:
    ContextObserverFactory(std::shared_ptr<const NumericOperationFactory> inner,ProgressiveTrace& trace):
        inner_(std::move(inner)),trace_(trace) {}
    Status describe(const NumericOperationNodeView& node,std::shared_ptr<const NumericOperationDescriptor>& descriptor) const override {
        return inner_->describe(node,descriptor);
    }
    ProcessingSupport assess(const NumericOperationNodeView& node,const NumericOperationProfile& p) const noexcept override {
        auto support=inner_->assess(node,p);
        if(node.id==12009 && !numeric_operation_add_bytes(support.resources.plan_bytes,sizeof(ObservedContext)))return {};
        return support;
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor> descriptor,const NumericOperationProfile& p,
        std::unique_ptr<PreparedNumericOperation>& output) const override {
        const bool observed=descriptor->node.id==12009;
        const auto status=inner_->prepare(std::move(descriptor),p,output);
        if(status==Status::ok && observed){
            check(dynamic_cast<pcm::PcmStageOperation*>(output.get())!=nullptr,"real prepared PCM adapter");
            output=std::make_unique<ObservedContext>(std::move(output),trace_);
        }
        return status;
    }
private:
    std::shared_ptr<const NumericOperationFactory> inner_;
    ProgressiveTrace& trace_;
};
NumericRuntimeProfile observed_context_profile(ProgressiveTrace& trace) {
    auto runtime=profile();
    runtime.operation_factory=std::make_shared<ContextObserverFactory>(runtime.operation_factory,trace);
    return runtime;
}
void check_progressive_pcm() {
    ProgressiveTrace work;
    auto stock=std::make_unique<Fixture>(acf_graph(false));
    auto due=std::make_unique<Fixture>(acf_graph(true));
    auto progressive=std::make_unique<Fixture>(acf_graph(false,true),observed_context_profile(work));
    auto a=std::make_unique<ContextParityTrace>(),b=std::make_unique<ContextParityTrace>(),c=std::make_unique<ContextParityTrace>();
    stock->observer_user=a.get();due->observer_user=b.get();progressive->observer_user=c.get();
    for(auto* fixture:{stock.get(),due.get(),progressive.get()}){
        fixture->observer=ContextParityTrace::receive;
        feed_graph_witness(*fixture,24);
        fixture->epoch=fixture->producer_epoch=2;fixture->position=0;
        feed_graph_witness(*fixture,12,true);
    }
    check_context_parity(*stock,*due,*a,*b);check_context_parity(*stock,*progressive,*a,*c);
    check(work.size==parity_frames,"observe actual calls in the normal PCM path");
    for(std::size_t i=0;i<work.size;++i){
        const auto& row=work.rows[i];
        check(row.status==Status::ok && row.work==pcm::ContextAcfWork::Slice &&
            row.overlap==(i==0 || i==24?0:window_frames-1),"steady normal PCM scratch receives only actual consecutive eligible slices");
    }
    for(std::size_t i=1;i<c->markers;++i){
        const auto& earlier=c->marker[i-1].value;const auto& later=c->marker[i].value;
        check(earlier.epoch!=later.epoch || (later.sequence==earlier.sequence+1 &&
            later.sample_begin==earlier.sample_begin+600),"normal PCM authority actually advances one declared window");
    }
}

NumericProcessingGraph controlled_acf_graph(bool progressive) {
    auto graph=acf_graph(!progressive,progressive);
    const auto window=std::ranges::find(graph.nodes,12026,&ConfiguredProcessingNode::id);
    check(window!=graph.nodes.end(),"test uses the actual canonical Window481");
    ConfiguredProcessingNode odf,silence;
    odf.id=1;odf.kind="NetworkInput";odf.outputs={{0,PortDirection::Output,window->inputs.front().contract}};
    silence.id=2;silence.kind="NetworkInput";silence.outputs={{0,PortDirection::Output,context_node(graph).inputs[1].contract}};
    const auto used=[](NodeId id){return id==12009 || (id>=12026 && id<=12031);};
    std::erase_if(graph.nodes,[&](const auto& node){return !used(node.id);});
    std::erase_if(graph.edges,[&](const auto& edge){return !used(edge.from) || !used(edge.to);});
    graph.nodes.push_back(std::move(odf));graph.nodes.push_back(std::move(silence));
    graph.edges.push_back({1,12026,0,0});graph.edges.push_back({2,12009,0,context_sequence_ports::silence});
    return graph;
}
struct AcfControl {
    NumericProcessingGraph graph;
    std::unique_ptr<RuntimeContext> context;
    std::shared_ptr<const PreparedGraph> plan;
    ContextParityTrace trace;
    ProgressiveTrace work;
    std::array<NumericContract,2> contracts;
    std::size_t epoch=1;
    explicit AcfControl(bool progressive):graph(controlled_acf_graph(progressive)) {
        auto runtime=progressive?observed_context_profile(work):profile();
        runtime.analysis_frame_node=12026;
        for(const auto& node:graph.nodes)
            if(node.id==1 || node.id==2)contracts[std::size_t(node.id-1)]=std::get<NumericContract>(node.outputs[0].contract.view());
        check(PreparedGraph::prepare_numeric(graph,runtime,plan,context)==Status::ok,"prepare real typed history/context with separate current silence");
    }
    template<class T> Status send(NodeId node,T value,std::size_t w) {
        const PlaneLayout plane{0,{sizeof(T),0}};
        FrameStamp stamp;stamp.sequence=stamp.source_sequence=w;stamp.epoch=stamp.producer_epoch=epoch;
        stamp.timestamp_ticks=stamp.sample_begin=std::int64_t((w-1)*600);stamp.sample_count=4096;stamp.has_sample_interval=true;
        const NumericView view{&contracts[std::size_t(node-1)],std::as_bytes(std::span(&value,1)),{&plane,1},{1,1}};
        const auto before=allocations;
        const auto status=plan->process_numeric_ports(node,{stamp,view},*context,{}, {ContextParityTrace::receive,nullptr,nullptr,&trace});
        check(allocations==before,"no hot allocations in actual explicit history input");
        return status;
    }
    void compare(const AcfControl& ordinary) const {
        for(std::size_t port=0;port<tracker_ports;++port){
            check(trace.count[port]==ordinary.trace.count[port],"same delivered/lost shape on every typed output");
            for(std::size_t i=0;i<trace.count[port];++i)
                check(equal_publication(trace.rows[port][i],ordinary.trace.rows[port][i]),"same delivered/rejected typed context output");
        }
    }
    float lag_zero() const {
        const auto port=context_sequence_ports::autocorrelation;
        check(trace.count[port] && trace.rows[port][trace.count[port]-1].stamp.value.available,"currently delivered tracker ACF");
        return std::bit_cast<float>(std::uint32_t(trace.rows[port][trace.count[port]-1].bits[0]));
    }
};
float gap_odf(std::size_t w) {
    if(w==1)return 1.f;
    if(w==3)return -0.f;
    if(w==11)return 2.f;
    if(w==12)return 4.f;
    if(w==24)return 8.f;
    return 0.f;
}
void check_progressive_gap(bool silent) {
    auto due=std::make_unique<AcfControl>(false),sliced=std::make_unique<AcfControl>(true);
    using Work=pcm::ContextAcfWork;
    for(std::size_t w=1;w<=25;++w){
        const auto odf=silent?0.f:gap_odf(w);
        for(auto* fixture:{due.get(),sliced.get()}){
            if(w!=6)check(fixture->send(2,std::uint8_t{0},w)==Status::ok,"same-step companion silence");
            check(fixture->send(1,odf,w)==Status::ok,"history independently advances over missing companion W");
        }
        if(w==6){check(sliced->work.size==5,"withheld W does not advance the tracker");continue;}
        const auto& row=sliced->work.rows[sliced->work.size-1];
        const auto expected=w<6 || w>13?Work::Slice:w==13?Work::Full:Work::None;
        check(row.work==expected && row.status==Status::ok,"lost ancestry breaks all later slices until the real due boundary");
        if(w==7)check(row.overlap==0,"a missing cohort breaks even a byte-identical RAW prefix");
        if(w==12 || w==13 || w==25){
            const auto expected_lag=silent || w==12?0.f:w==13?21.f/480.f:85.f/480.f;
            check(sliced->lag_zero()==expected_lag,"last state, exact fresh fallback and next full sliced cycle");
        }
    }
    check(sliced->work.size==24,"separate actual tracker position after one missing W");
    sliced->compare(*due);
}
void control_send(AcfControl& a,AcfControl& b,std::size_t w,float odf,std::uint8_t silence=0) {
    check(a.send(2,silence,w)==b.send(2,silence,w),"same explicit companion admission");
    check(a.send(1,odf,w)==b.send(1,odf,w),"same current RAW admission disposition");
}
void check_progressive_unsafe() {
    using Work=pcm::ContextAcfWork;
    auto due=std::make_unique<AcfControl>(false),sliced=std::make_unique<AcfControl>(true);
    for(std::size_t w=1;w<=14;++w){
        const float input=w==3?0x1p-60f:w==5?0x1p60f:w==13?std::numeric_limits<float>::max():0.f;
        control_send(*due,*sliced,w,input,w==4?2:0);
    }
    const auto& work=sliced->work.rows;
    check(sliced->work.size==14 && work[2].work==Work::Slice && work[3].status==Status::invalid_argument &&
        work[4].work==Work::None && work[6].work==Work::Full &&
        work[12].work==Work::Full && work[13].work==Work::RefusedFull && work[13].status==Status::unavailable,
        "malformed companion, small finite skip, wide finite full and finite-overflow refusal use actual private branches");
    due->epoch=sliced->epoch=2;
    for(std::size_t w=1;w<=12;++w)control_send(*due,*sliced,w,w==1?.5f:0.f);
    check(sliced->work.size==26 && work[14].work==Work::Slice && work[14].overlap==0 && work[25].work==Work::Slice &&
        sliced->lag_zero()==.25f/480.f,"epoch reset clears failed state and re-arms exact sliced work");
    sliced->compare(*due);
}
void check_progressive_rounding() {
#if defined(__MINGW64__) && defined(__SSE2__)
    auto due=std::make_unique<AcfControl>(false),sliced=std::make_unique<AcfControl>(true);
    control_send(*due,*sliced,1,1.f);
    const auto previous=_mm_getcsr();
    _MM_SET_ROUNDING_MODE(_MM_ROUND_DOWN);
    const auto standard_nearest=std::fegetround()==FE_TONEAREST;
    control_send(*due,*sliced,2,2.f);
    _mm_setcsr(previous);
    check(standard_nearest && sliced->work.rows[1].work==pcm::ContextAcfWork::None,
        "non-nearest SSE cannot use an x87-only proof");
    for(std::size_t w=3;w<=12;++w)control_send(*due,*sliced,w,0.f);
    check(sliced->work.rows[11].work==pcm::ContextAcfWork::Full &&
        sliced->lag_zero()==5.f/480.f,"mixed rounding cycle uses the exact current due calculation");
    sliced->compare(*due);
#endif
}

bool rejects_progressive_graph(bool due_only) {
    try {static_cast<void>(acf_graph(due_only,true));}
    catch(const std::invalid_argument&){return true;}
    return false;
}
}

void run_aubio_partial_acf_proof() {
    check(std::numeric_limits<float>::is_iec559 && std::fegetround()==FE_TONEAREST,"witness Float32 and active rounding mode");
    check_geometry();check_planned_cycles();check_live_graph();
    std::puts("AUBIO_PARTIAL_ACF_PROOF W=480 P=12 total_pairs=115440 per_slot=9620 graph_cycles=2+1 bitwise_due=passed");
}
void run_aubio_due_acf() {
    check_due_graph();check_due_operation();check_due_work();
}
void run_aubio_progressive_acf() {
    check(rejects_progressive_graph(true),"S2 and S3 cannot be requested together");
    if(!pcm::progressive_autocorrelation_supported()){
        check(rejects_progressive_graph(false),"unsupported floating-point build refuses S3");
        std::puts("AUBIO_PROGRESSIVE_ACF unsupported build refused");
        return;
    }
    check_progressive_pcm();check_progressive_gap(false);check_progressive_gap(true);check_progressive_unsafe();check_progressive_rounding();
    std::printf("AUBIO_PROGRESSIVE_ACF normal_slices=36 terms_per_slice=%zu normal_full=0 additional_prepared_bytes=%zu\n",
        pcm::ContextAcfProgress::pairs_per_slot,sizeof(pcm::ContextAcfProgress));
}
