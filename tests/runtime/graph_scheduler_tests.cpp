#include "graph_scheduler_fixture.h"
#include "../../libs/dataflow_runtime/src/graph_tasks.h"
#include <domain/numeric/contracts.h>
#include <domain/numeric/sequence_operations.h>
#include <domain/signal/contracts.h>
#include <set>

namespace {
using namespace graph_scheduler_fixture;
constexpr std::array<float,8> impulse{1,0,0,0,0,0,0,0};
NumericProcessingGraph history_graph();
void independent_impulse_oracle(const Capture& capture) {
    for(const NodeId node:{3,4})require(std::any_of(capture.records.begin(),capture.records.end(),[node](const Record& value){
        return value.node==node && !value.port && value.available && !value.bits.empty();}),"independent oracle observes actual FFT and projection values");
    for(const auto& record:capture.records){
        if(record.port || !record.available || record.status!=Status::ok)continue;
        const auto expected=record.node==4?5.f:1.f;
        if(record.node!=3 && record.node!=4)continue;
        for(const auto bits:record.bits)require(bits==std::bit_cast<std::uint32_t>(expected),"independent impulse FFT/projection oracle");
    }
    const auto found=std::find_if(capture.records.begin(),capture.records.end(),[](const Record& value){return value.node==5 && value.port==0 && value.available;});
    require(found!=capture.records.end(),"actual convolution emits output");
    const std::array<float,5> expected{3,4,5,4,3};
    require(found->bits.size()==expected.size(),"convolution oracle geometry");
    for(std::size_t i=0;i<expected.size();++i)require(found->bits[i]==std::bit_cast<std::uint32_t>(expected[i]),"independent same-crop convolution oracle");
}
Capture sequential() {
    Running run;
    require(run.submit(1,impulse).admission==NumericAdmission::Accepted,"serial accepts source packet");
    require(run.submit(2,impulse).admission==NumericAdmission::Accepted,"serial accepts next packet");
    independent_impulse_oracle(run.capture);
    return std::move(run.capture);
}
void exact_parallel_results() {
    const auto oracle=sequential();
    for(const auto count:{1u,2u,4u}){
        Running run(count);
        run.workers.start(count);
        require(run.submit(1,impulse).admission==NumericAdmission::Accepted,"worker route accepts first packet");
        run.drain();
        require(run.submit(2,impulse).admission==NumericAdmission::Accepted,"worker route accepts second packet");
        run.drain();
        require(canonical(run.capture.records)==canonical(oracle.records),"all ports exact payload/status/shape/time/lineage parity");
        require(run.capture.terminals.size()==2,"one terminal per accepted source packet");
        require(run.capture.terminals[0].ticket!=run.capture.terminals[1].ticket,"accepted packet tickets unique");
        const auto fft=run.executor.node_stats(3);
        require(fft && fft->calls==2 && fft->errors==0,"one physical shared FFT invocation per complete frame");
        independent_impulse_oracle(run.capture);
    }
}
void actual_two_branch_dispatch() {
    Running run(2);
    run.workers.rendezvous=true;
    run.workers.start(2);
    require(run.submit(1,impulse).admission==NumericAdmission::Accepted,"accept controlled branch fixture");
    run.drain();
    require(!run.workers.barrier_timeout && run.workers.branch_starts==2,"two independent actual DSP branches reach workers together");
    std::set<std::thread::id> ids;
    for(const auto& trace:run.workers.traces)if(trace.event==ReadyTaskEvent::Start && (trace.identity.node==4 || trace.identity.node==5))ids.insert(trace.thread);
    require(ids.size()==2 && !ids.contains(std::this_thread::get_id()),"both heavy bindings compute on separate workers, owner excluded");
    independent_impulse_oracle(run.capture);
}
struct SourceAcceptanceWitness {
    Capture& capture;
    std::array<NumericSourceAcceptance,4> events{};
    std::array<std::size_t,4> outputs_before{};
    std::size_t count=0;
    static void record(void* user,const NumericSourceAcceptance& receipt) noexcept {
        auto& self=*static_cast<SourceAcceptanceWitness*>(user);
        require(std::this_thread::get_id()==self.capture.owner && self.count<self.events.size() &&
            receipt.stamp.stream_id.empty(),"bounded source receipt belongs to the owner, without a borrowed stream");
        self.outputs_before[self.count]=self.capture.records.size();
        self.events[self.count++]=receipt;
    }
};
void credit_refusal_is_not_replayed() {
    Running run(1,1);
    SourceAcceptanceWitness acceptance{run.capture};
    run.executor.context()->set_numeric_source_acceptance_observer(SourceAcceptanceWitness::record,&acceptance);
    const auto first=run.submit(1,impulse);
    const auto second=run.submit(2,impulse);
    const auto refused=second.admission==NumericAdmission::NotAccepted?second:run.submit(3,impulse);
    const auto accepted_count=second.admission==NumericAdmission::Accepted?2u:1u;
    const auto retry_sequence=std::uint64_t(accepted_count+1);
    require(first.admission==NumericAdmission::Accepted && first.ticket,"accepted packet has ticket");
    require(refused.admission==NumericAdmission::NotAccepted && !refused.ticket && refused.status==Status::would_block,"whole packet refused without ticket at exhausted credit");
    const auto& original=acceptance.events.front();
    require(acceptance.count==accepted_count && acceptance.outputs_before.front()==0 &&
        original.ingress_ticket==first.ticket && original.source==PortIdentity{1,0} &&
        original.delivery.epoch==1 && original.delivery.graph_revision==1 && original.stamp.producer_epoch==7 &&
        original.stamp.source_sequence==1 && original.stamp.sample_begin==0 && original.stamp.sample_count==8,
        "only owned accepted PCM is observed before output, with original ticket and extent");
    run.drain(true);
    require(run.capture.terminals.size()==accepted_count && run.capture.terminals[0].ticket==first.ticket,"refused packet has no terminal or replay");
    const auto duplicate=run.submit(1,impulse);
    require(duplicate.admission==NumericAdmission::Rejected && !duplicate.ticket && acceptance.count==accepted_count,
        "rejected repeated source sequence emits no accepted receipt");
    const auto retry=run.submit(retry_sequence,impulse);
    require(retry.admission==NumericAdmission::Accepted && acceptance.count==accepted_count+1 &&
        acceptance.events[accepted_count].ingress_ticket==retry.ticket,"explicit retry emits exactly one successful owner receipt");
    run.drain(true);
    require(run.capture.terminals.size()==accepted_count+1,"minimum credits make progress through complete DAG");
    independent_impulse_oracle(run.capture);
    const auto gap=run.submit_at(1,0,retry_sequence+1,impulse,std::int64_t(8*(retry_sequence+1)));
    require(gap.admission==NumericAdmission::Accepted && acceptance.count==accepted_count+2 &&
        acceptance.events[accepted_count+1].ingress_ticket==gap.ticket &&
        acceptance.events[accepted_count+1].stamp.discontinuity,"acceptance carries the effective inferred RAW discontinuity");
    run.drain(true);
    run.executor.context()->set_numeric_source_acceptance_observer(nullptr);
}
void apply_cancel_and_quiescent_queries() {
    Running run(1,16,8,3,history_graph());
    const auto* working=run.executor.plan();const auto* context=run.executor.context();
    const auto revision=context->mutation_revision();
    DataFrameView initial;std::uint64_t filled=99,ordinal=99;
    require(working->history(6,0,*context,initial,&filled,&ordinal)==Status::ok && !filled && !ordinal,"idle History starts known empty before candidate preparation");
    const auto history_before=copy_history(initial,6);run.executor.release_read_barriers();
    graph_core::PreparedExecution candidate;
    require(run.executor.prepare_numeric(run.definition,{run.settings.admission,run.settings.resources},candidate)==Status::ok,"prepare replacement while idle");
    const auto accepted=run.submit(1,impulse);
    require(accepted.admission==NumericAdmission::Accepted,"accept before apply fence");
    require(run.executor.apply(std::move(candidate))==Status::would_block && bool(candidate),"apply retains candidate until accepted work acknowledges");
    require(run.executor.shutdown()==Status::would_block,"shutdown cannot destroy accepted work");
    run.executor.cancel_ready_tasks();
    run.drain(true);
    require(run.capture.terminals.size()==1 && run.capture.terminals[0].ticket==accepted.ticket,"cancel has exactly one terminal acknowledgement");
    require(run.capture.terminals[0].terminal==NumericTerminal::Cancelled,"queued cancellation does not execute processing");
    require(run.capture.records.empty() && run.executor.plan()==working && run.executor.context()==context && context->mutation_revision()>revision,"cancel publishes no output and preserves working context with the Accepted revision advance");
    DataFrameView cancelled;
    require(working->history(6,0,*context,cancelled,&filled,&ordinal)==Status::ok && !filled && !ordinal && copy_history(cancelled,6)==history_before,"queued cancellation does not alter committed History");
    run.executor.release_read_barriers();
    require(run.executor.apply(std::move(candidate))==Status::would_block && candidate && run.executor.plan()==working && run.executor.context()==context,"drain does not roll back revision: stale candidate remains owned and working state stays current");
    refresh(run,candidate);
    require(run.executor.apply(std::move(candidate))==Status::ok,"owning cold refresh acknowledges current revision before replacement applies");
    run.executor.release_read_barriers();
    require(run.submit(2,impulse).admission==NumericAdmission::Accepted,"new graph remains usable after cancelled old packet");
    run.drain(true);
    independent_impulse_oracle(run.capture);
}
void repeated_pool_reuse_and_wakeup() {
    Running run(4,4);
    run.workers.start(4);
    for(std::uint64_t sequence=1;sequence<=96;++sequence){
        require(run.submit(sequence,impulse).admission==NumericAdmission::Accepted,"reused slots accept current generation");
        run.drain();
    }
    require(run.capture.terminals.size()==96,"every reuse completes exactly once");
    std::set<std::uint64_t> tickets;
    for(const auto& terminal:run.capture.terminals)require(terminal.status==Status::ok && tickets.insert(terminal.ticket).second,"no stale completion or duplicate terminal after slot reuse");
    require(!run.executor.has_ready_completions() && !run.executor.has_pending_tasks(),"all task and continuation credits returned");
}
NumericProcessingGraph history_graph() {
    auto result=graph();
    ConfiguredProcessingNode history;
    require(bool(make_processing_node("Spectrogram",6,profile().admission,history)),"make history for read barrier");
    history.parameters=HistoryProcessingParameters{8,true};
    history.inputs[0].contract=result.nodes[1].outputs[0].contract;
    require(bool(derive_processing_node_contracts(history,profile().admission)),"derive explicit history input");
    result.nodes.push_back(std::move(history));
    result.edges.push_back({2,6,0,0});
    return result;
}
void running_writer_read_barrier() {
    Running run(2,16,8,3,history_graph());
    run.workers.paused_node=6;
    run.workers.start(2);
    require(run.submit(1,impulse).admission==NumericAdmission::Accepted,"accept history writer packet");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service predecessors of history writer");
        std::unique_lock lock(run.workers.mutex);
        if(run.workers.paused_started)break;
        require(std::chrono::steady_clock::now()<deadline,"history writer starts without owner DSP");
        run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
    DataFrameView borrowed;
    require(run.executor.plan()->history(6,0,*run.executor.context(),borrowed)==Status::would_block,"running writer cannot expose mutable history");
    {std::lock_guard lock(run.workers.mutex);run.workers.resume=true;}
    run.workers.changed.notify_all();
    std::uint64_t filled=0;
    history_ready(run,6,borrowed,filled);
    require(filled==1,"retry acknowledges quiescent single accepted history row");
    const auto snapshot=copy_history(borrowed,6);
    require(snapshot.shape==std::array<std::size_t,2>{1,8} && snapshot.ring_capacity==8,
        "filled-only snapshot exposes one logical row in an eight-row ring");
    const std::array<float,8> expected{1};
    exact_values(snapshot,expected);
    run.executor.release_read_barriers();
    run.drain();
    const std::array<float,8> replacement{.5,.5,.5,.5,.5,.5,.5,.5};
    feed(run,1,2,replacement,8);
    history_ready(run,6,borrowed,filled);
    const auto latest=copy_history(borrowed,6);
    require(filled==2 && latest.shape==std::array<std::size_t,2>{2,8} && latest.ring_capacity==8,
        "the next committed writer expands the same physical ring to two logical rows");
    exact_values(latest,std::array<float,16>{1,0,0,0,0,0,0,0,.5,.5,.5,.5,.5,.5,.5,.5});
    run.executor.release_read_barriers();
    exact_values(snapshot,expected);
    require(run.executor.scheduler_diagnostics().peak_pinned_history>0,"actual borrowed History publication exercised bounded producer pin credit");
    require(!run.workers.barrier_timeout,"read barrier handoff has bounded completion");
}
struct Interval {
    NodeId node;
    std::uint64_t sequence;
    std::chrono::steady_clock::time_point begin,end;
    std::uint64_t cpu_cycles=0;
    std::uint64_t cpu_ticks=0,native_thread=0;
    unsigned begin_processor=0,end_processor=0;
};
std::vector<Interval> intervals(const std::vector<Trace>& trace) {
    std::vector<Interval> result;
    for(const auto& start:trace){
        if(start.event!=ReadyTaskEvent::Start)continue;
        const auto finish=std::find_if(trace.begin(),trace.end(),[&](const Trace& value){
            return value.event==ReadyTaskEvent::Finish && value.identity.ticket==start.identity.ticket &&
                value.identity.slot_generation==start.identity.slot_generation;});
        require(finish!=trace.end(),"every actual worker invocation finishes");
        require(finish->thread==start.thread,"one claimed invocation computes and finishes on its owning worker");
        result.push_back({start.identity.node,start.identity.causal_frame.source_sequence,start.time,finish->time,
            finish->cpu_cycles-start.cpu_cycles,finish->cpu_ticks-start.cpu_ticks,start.native_thread,start.processor,finish->processor});
    }
    return result;
}
bool overlaps(const Interval& a,const Interval& b) {
    return std::max(a.begin,b.begin)<std::min(a.end,b.end);
}
void print_interval(const Interval& value) {
    const auto begin=std::chrono::duration_cast<std::chrono::nanoseconds>(value.begin.time_since_epoch()).count();
    const auto end=std::chrono::duration_cast<std::chrono::nanoseconds>(value.end.time_since_epoch()).count();
    std::printf("GRAPH_TASK_INTERVAL node=%d source_sequence=%llu worker=%llu begin_ns=%lld end_ns=%lld cpu_cycles=%llu cpu_100ns=%llu processor_begin=%u processor_end=%u\n",
        int(value.node),static_cast<unsigned long long>(value.sequence),static_cast<unsigned long long>(value.native_thread),
        static_cast<long long>(begin),static_cast<long long>(end),static_cast<unsigned long long>(value.cpu_cycles),
        static_cast<unsigned long long>(value.cpu_ticks),value.begin_processor,value.end_processor);
}
void natural_heavy_overlap_probe() {
    constexpr std::size_t size=2048;
    constexpr auto rows=max_numeric_array_values/(size/2+1);
    Running run(4,16,size,rows);
    std::vector<float> input(size,0);input[0]=1;
    run.workers.start(4);
    require(run.submit(1,input).admission==NumericAdmission::Accepted,"prime source generation boundary");
    run.drain();
    require(run.submit(2,input).admission==NumericAdmission::Accepted,"accept first natural heavy frame");
    require(run.submit(3,input).admission==NumericAdmission::Accepted,"accept next natural heavy frame");
    run.drain();
    const auto spans=intervals(run.workers.traces);
    bool branches=false,next_fft=false;
    std::uint64_t projection_cpu=0,convolution_cpu=0;
    for(const auto& span:spans){
        if(span.node==4)projection_cpu+=span.cpu_cycles;
        if(span.node==5)convolution_cpu+=span.cpu_cycles;
        if(span.node==3 || span.node==4 || span.node==5)print_interval(span);
    }
    for(const auto& a:spans)for(const auto& b:spans){
        if(a.node==4 && b.node==5 && a.sequence==b.sequence && overlaps(a,b))branches=true;
        if(a.node==3 && a.sequence==b.sequence+1 && (b.node==4 || b.node==5) && b.sequence>=2 && overlaps(a,b))next_fft=true;
    }
    require(run.capture.terminals.size()==3,"both natural accepted frames complete after generation prime");
#ifdef _WIN32
    require(projection_cpu>0 && convolution_cpu>0,"both actual heavy branches consume worker CPU cycles");
#endif
    std::printf("natural actual-kernel intervals: projection/convolution overlap=%u FFT(n+1)/previous-heavy overlap=%u CPUcycles=%llu/%llu (no rendezvous; no speedup assertion)\n",
        unsigned(branches),unsigned(next_fft),static_cast<unsigned long long>(projection_cpu),static_cast<unsigned long long>(convolution_cpu));
}
NumericProcessingGraph diamond_graph() {
    auto result=graph(8,5);
    result.nodes[3]=convolution(result.nodes[2],1);
    result.nodes[3].id=4;
    ConfiguredProcessingNode product{7,"ArrayMultiply",TransformProcessingParameters{},
        {{0,PortDirection::Input,result.nodes[3].outputs[0].contract},
         {1,PortDirection::Input,result.nodes[4].outputs[0].contract}},{}};
    OwnedProcessingContract output;
    require(array_product_output_contract(product,output)==Status::ok,"derive held diamond product");
    product.outputs={{0,PortDirection::Output,std::move(output)}};
    result.nodes.push_back(std::move(product));
    result.edges.push_back({4,7,0,0});result.edges.push_back({5,7,0,1});
    return result;
}
void held_diamond_preserves_serial_event_order() {
    Running serial(0,16,8,5,diamond_graph());
    for(std::uint64_t sequence=1;sequence<=4;++sequence){
        std::array<float,8> changing{};changing[0]=float(sequence)/4.f;
        require(serial.submit(sequence,changing).admission==NumericAdmission::Accepted,"serial diamond accepts");
    }
    for(const auto count:{1u,2u,4u}){
        Running parallel(count,16,8,5,diamond_graph());parallel.workers.start(count);
        for(std::uint64_t sequence=1;sequence<=4;++sequence){
            std::array<float,8> changing{};changing[0]=float(sequence)/4.f;
            require(parallel.submit(sequence,changing).admission==NumericAdmission::Accepted,"parallel diamond accepts");
            parallel.drain();
        }
        require(canonical(serial.capture.records)==canonical(parallel.capture.records),"held diamond reproduces original per-port DFS semantics for budgets1/2/4");
    }
    const auto publications=std::count_if(serial.capture.records.begin(),serial.capture.records.end(),[](const Record& value){return value.node==7 && value.port==0 && value.available;});
    require(publications==4,"held coefficient arrival does not replay consumed diamond data");
    const auto last=std::find_if(serial.capture.records.rbegin(),serial.capture.records.rend(),[](const Record& value){return value.node==7 && value.port==0 && value.available;});
    const std::array<float,5> expected{2.25,3,3.75,3,2.25};
    require(last!=serial.capture.records.rend() && last->bits.size()==expected.size(),"diamond oracle geometry");
    for(std::size_t i=0;i<expected.size();++i)require(last->bits[i]==std::bit_cast<std::uint32_t>(expected[i]),"independent held diamond arithmetic");
}
NumericProcessingGraph complex_window_join_graph() {
    auto input=source(16);
    auto frame=framed(input,8);
    auto fft=fourier(frame,8);
    ConfiguredProcessingNode polar{6,"ComplexPolar",TransformProcessingParameters{{
        {"fft_size",NumericLiteral{std::uint64_t{8}}},{"first_bin",NumericLiteral{std::uint64_t{0}}},
        {"positive_half",true},{"real_endpoints",true}}},
        {{0,PortDirection::Input,fft.outputs[0].contract},{1,PortDirection::Input,fft.outputs[1].contract}},{}};
    std::array<OwnedProcessingContract,2> outputs;
    require(complex_polar_output_contracts(polar,std::get<NumericContract>(polar.inputs[0].contract.view()),outputs)==Status::ok,
        "prepare explicit two-plane magnitude join");
    polar.outputs={{0,PortDirection::Output,outputs[0]},{1,PortDirection::Output,outputs[1]}};
    return {"scheduler-window-complex-join",{},{input,frame,fft,polar},{{1,2,0,0},{2,3,0,0},{3,6,0,0},{3,6,1,1}}};
}
void both_complex_planes_precede_the_next_window() {
    std::array<float,16> pcm{};
    pcm[0]=.25f;pcm[8]=.5f;
    for(const auto count:{0u,1u,2u,4u}) {
        Running run(count,16,8,3,complex_window_join_graph());
        run.workers.start(count);
        feed(run,1,1,pcm,0);
        std::size_t windows=0;
        for(const auto& record:run.capture.records) {
            if(record.node!=6 || record.port || !record.available)continue;
            const auto expected=std::bit_cast<std::uint32_t>(windows?.5f:.25f);
            require(windows<2 && record.sample_begin==std::int64_t(windows*8),"joined planes retain the source interval in hop order");
            require(record.bits.size()==5 && std::ranges::all_of(record.bits,[&](auto value){return value==expected;}),
                "independent impulse magnitude oracle for both windows");
            ++windows;
        }
        require(windows==2 && run.capture.terminals.size()==1,"one accepted ingress preserves both complete joins");
    }
}
NumericProcessingGraph variable_packets_graph() {
    auto result=graph();
    auto contract=std::get<NumericContract>(result.nodes[0].outputs[0].contract.view());
    contract.shape.extents[0].minimum=1;
    OwnedProcessingContract owned;
    require(own_processing_contract(contract,profile().admission.frame,65536,owned)==Status::ok,"own partial packet contract");
    result.nodes[0].outputs[0].contract=owned;
    result.nodes[1].inputs[0].contract=std::move(owned);
    require(bool(derive_processing_node_contracts(result.nodes[1],profile().admission)),"derive variable-packet framer");
    return result;
}
void partial_windows_and_malformed_packet() {
    Running run(2,16,8,3,variable_packets_graph());
    run.workers.start(2);
    const std::array<float,8> half{1},zeros{};
    const std::array<float,9> oversized{};
    const auto rejected=run.submit(1,oversized);
    require(rejected.admission==NumericAdmission::Rejected && !rejected.ticket,"malformed packet never enters accepted stream");
    require(run.submit_at(1,0,1,half,0,false,1,4).admission==NumericAdmission::Accepted,"accept incomplete first window");
    run.drain();
    require(run.capture.terminals.size()==1,"no-result packet still acknowledges exactly once");
    const auto before=std::count_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& value){return value.node==3 && value.port==0 && value.available;});
    require(before==0,"partial window never pads or publishes premature FFT");
    require(run.submit_at(1,0,2,zeros,4,false,1,4).admission==NumericAdmission::Accepted,"second partial packet completes window");
    run.drain();
    const auto after=std::count_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& value){return value.node==3 && value.port==0 && value.available;});
    require(after==1 && run.capture.terminals.size()==2,"one complete window, no rejected packet state or duplicate execution");
    independent_impulse_oracle(run.capture);
}
void linear_resampler_has_independent_grid_oracle() {
    std::vector<Record> baseline;
    for(const auto count:{0u,1u,2u,4u}){
        Running run(count,16,8,3,resampler_graph());
        run.workers.start(count);
        std::uint64_t sequence=0;
        for(const auto origin:{137ll,-137ll})for(std::int64_t packet=0;packet<6;++packet){
            const auto begin=origin+packet*16;
            std::array<float,16> ramp{};
            for(std::size_t i=0;i<ramp.size();++i)ramp[i]=float(begin+std::int64_t(i))/4096.f;
            feed(run,1,++sequence,ramp,begin,packet==0);
        }
        std::size_t observed=0;
        for(const auto& record:run.capture.records){
            if(record.node!=3 || !record.available || record.bits.empty())continue;
            require(record.sample_rate==24000 && record.tick_seconds==Ratio{1,24000},"actual SRC output uses explicit destination grid");
            for(std::size_t i=0;i<record.bits.size();++i){
                const float expected=float(2*(record.timestamp+std::int64_t(i)))/4096.f;
                require(record.bits[i]==std::bit_cast<std::uint32_t>(expected),"linear SRC independent affine interpolation oracle");
                ++observed;
            }
        }
        require(observed>64,"both positive and negative origin SRC sessions produce actual samples");
        if(!count)baseline=canonical(run.capture.records);
        else require(canonical(run.capture.records)==baseline,"stateful SRC exact serial/1/2/4 packet/grid/reset parity");
    }
}
void mixer_clock_and_known_zero_have_small_oracles() {
    std::vector<Record> baseline;
    const std::array<float,4> a{.25,.25,.25,.25},b{.5,.5,.5,.5},both{.4375,.4375,.4375,.4375},zero{},left{.0625,.0625,.0625,.0625};
    for(const auto count:{0u,1u,2u,4u}){
        Running run(count,16,8,3,mixer_graph());
        run.workers.start(count);
        feed(run,1,1,a,0);feed(run,2,1,b,0);
        require(run.executor.process_clock(10,clock_stamp(0,4,1),{1,1},run.capture.callbacks())==Status::ok,"explicit sample clock accepts mixer delivery");
        if(count)run.drain();
        exact_values(last_output(run.capture),both);
        require(run.executor.process_clock(10,clock_stamp(4,4,2),{1,1},run.capture.callbacks())==Status::ok,"empty mixer queues advance known-clock silence");
        if(count)run.drain();
        exact_values(last_output(run.capture),zero);
        feed(run,1,2,a,8);
        require(run.executor.process_clock(10,clock_stamp(8,4,3),{1,1},run.capture.callbacks())==Status::ok,"one live mixer input advances independently");
        if(count)run.drain();
        exact_values(last_output(run.capture),left);
        const auto right=run.executor.mixer_input_stats(3,5);
        require(right && right->depth<=right->capacity && right->underrun_samples>=8,"missing input uses bounded zero underrun, without stale replay");
        if(!count)baseline=canonical(run.capture.records);
        else require(canonical(run.capture.records)==baseline,"Mixer clock/data/silence exact serial/1/2/4 parity");
    }
}
void retried_clock_does_not_drop_samples() {
    Running run(1,1,8,3,mixer_graph());
    const auto tick=[&](std::uint64_t sequence) {
        return run.executor.process_clock(10,clock_stamp(std::int64_t((sequence-1)*4),4,sequence),{1,1},run.capture.callbacks());
    };
    require(tick(1)==Status::ok && tick(2)==Status::ok && tick(3)==Status::would_block,
        "virtual clock reaches finite ingress pressure");
    run.drain(true);
    require(tick(3)==Status::ok,"retry the same virtual clock interval exactly once");
    run.drain(true);
    const auto stats=run.executor.scheduler_diagnostics();
    require(stats.not_accepted==1 && !stats.dropped_packets && !stats.dropped_samples &&
        run.capture.terminals.size()==3,"lossless clock retry consumes no sample or terminal before admission");
    require(!last_output(run.capture).discontinuity,"contiguous retried virtual clock produces no false gap");
}
void offline_eof_without_successor_releases_every_accepted_packet() {
    Running run(2,16,8,3,variable_packets_graph());run.workers.start(2);
    const std::array<float,4> first{1,0,0,0},second{};
    const std::array<float,3> incomplete{};
    feed(run,1,1,first,0);feed(run,1,2,second,4);
    require(run.submit_at(1,0,3,incomplete,8).admission==NumericAdmission::Accepted,"offline final partial packet accepted once");
    run.drain();
    const auto fft=run.executor.node_stats(3);
    require(fft && fft->calls==1 && run.capture.terminals.size()==3,"EOF drains final no-result without waiting for a successor FFT");
    const auto diagnostics=run.executor.scheduler_diagnostics();
    require(!diagnostics.active_tasks && !diagnostics.active_ingress && !diagnostics.active_output_leases,"EOF returns all packet/task/output references");
    require(run.executor.shutdown()==Status::ok,"finite offline input tears down with no successor packet");
}
void compatible_apply_requires_current_state_refresh() {
    Running run(2,16,8,3,recursive_graph());run.workers.start(2);
    const std::array<float,4> impulse4{1,0,0,0},zero{},tail1{.0625,.03125,.015625,.0078125},tail2{.00390625,.001953125,.0009765625,.00048828125};
    feed(run,1,1,impulse4,0);
    graph_core::PreparedExecution candidate;prepare(run,candidate);
    const auto revision=run.executor.context()->mutation_revision();
    feed(run,1,2,zero,4);exact_values(last_output(run.capture),tail1);
    require(run.capture.terminals.size()==2,"both pre-cutover packets reach their terminal receipts");
    const auto accepted=run.capture.terminals.back().ticket,causal=run.capture.last_causal_ticket;
    require(run.executor.context()->mutation_revision()>revision,"committed continuing data advances state revision");
    const auto* working=run.executor.plan();
    require(run.executor.apply(std::move(candidate))==Status::would_block && candidate && run.executor.plan()==working,"stale prepared state cannot roll back live recurrence");
    refresh(run,candidate);
    require(run.executor.apply(std::move(candidate))==Status::ok,"refreshed compatible candidate atomically commits");
    feed(run,1,3,zero,8);exact_values(last_output(run.capture),tail2);
    require(run.capture.terminals.size()==3 && causal && run.capture.last_causal_ticket>causal && run.capture.terminals.back().ticket>accepted,
        "refreshed candidate continues causal and accepted tickets beyond the latest working frontier");
}
void released_candidate_keeps_cold_job_owned_but_cannot_register() {
    Running run(1,16,8,3,recursive_graph());
    graph_core::PreparedExecution candidate;prepare(run,candidate);
    std::weak_ptr<const graph_core::PreparedPlan> lifetime=candidate.plan;
    auto lease=run.executor.pin_prepared_refresh(candidate);
    require(bool(lease),"pin owning refresh job before release");
    candidate={};run.executor.discard_prepared();
    require(!lifetime.expired(),"released candidate storage remains pinned through cold job acknowledgement");
    Status status=Status::invalid_argument;
    std::thread cold([&]{status=run.executor.refresh_prepared_detached(lease);});cold.join();
    require(status==Status::ok,"late cold refresh accesses only its owning lease");
    require(run.executor.register_prepared_refresh(lease)==Status::invalid_argument,"released generation cannot re-register a candidate");
    lease={};require(lifetime.expired(),"cold acknowledgement releases discarded candidate storage");
    run.workers.start(1);
    const std::array<float,4> input{1,0,0,0},expected{1,.5,.25,.125};
    feed(run,1,1,input,0);exact_values(last_output(run.capture),expected);
}
void retired_generation_admission_reclaims_after_last_owner() {
    Running run(1,16,8,3,recursive_graph(),1);
    run.workers.start(1);
    const std::array<float,4> input{1,0,0,0},zero{},expected{.0625,.03125,.015625,.0078125};
    feed(run,1,1,input,0);
    auto first_owner=run.executor.pin_preparation_base();
    graph_core::PreparedExecution second;prepare(run,second);
    require(run.executor.apply(std::move(second))==Status::ok,"first retained generation fits declared retired ledger");
    auto second_owner=run.executor.pin_preparation_base();
    const auto* working=run.executor.plan();
    const auto revision=run.executor.context()->mutation_revision();
    const auto before=run.executor.node_stats(3);
    graph_core::PreparedExecution third;
    const auto staged=run.executor.prepare_numeric(run.definition,{run.settings.admission,run.settings.resources},third);
    const auto refused=staged==Status::ok?run.executor.apply(std::move(third)):staged;
    require(refused==Status::exhausted,"full retired ledger refuses Prepare/register or Apply before excess ownership is admitted");
    const auto after=run.executor.node_stats(3);
    require(run.executor.plan()==working && run.executor.context()->mutation_revision()==revision &&
        before && after && before->calls==after->calls && before->produced==after->produced,"early or late retirement refusal preserves working plan/state revision/statistics");
    if(staged!=Status::ok && third){
        graph_core::PreparedExecution blocked;
        require(run.executor.prepare_numeric(run.definition,{run.settings.admission,run.settings.resources},blocked)==Status::would_block && !blocked,
            "owning unregistered failed candidate blocks another allocation until cold disposal acknowledges");
    }
    run.executor.discard_prepared();dispose_cold(first_owner,third);
    graph_core::PreparedExecution retry;prepare(run,retry);
    require(run.executor.apply(std::move(retry))==Status::ok,"released A and failed candidate allow fresh bounded Prepare/register/Apply");
    graph_core::PreparedExecution empty;dispose_cold(second_owner,empty);
    feed(run,1,2,zero,4);exact_values(last_output(run.capture),expected);
}
void ordinary_release_keeps_budget_until_payload_destruction() {
    Running run(1,16,8,3,recursive_graph(),1);run.workers.start(1);
    graph_core::PreparedExecution released;prepare(run,released);
    std::weak_ptr<graph_core::RuntimeContext> lifetime=released.context;
    run.executor.discard_prepared();
    const auto* working=run.executor.plan();const auto revision=run.executor.context()->mutation_revision();
    graph_core::PreparedExecution rejected;
    require(run.executor.prepare_numeric(run.definition,{run.settings.admission,run.settings.resources},rejected)==Status::exhausted,
        "ordinary Release retains retired admission credit while its owning payload is alive");
    require(!lifetime.expired() && run.executor.plan()==working && run.executor.context()->mutation_revision()==revision,
        "released payload lifetime and failed registration cannot mutate working state");
    const std::array<float,4> input{1,0,0,0},zero{},expected{.0625,.03125,.015625,.0078125};
    feed(run,1,1,input,0);
    GraphExecutor::PreparationBase empty;
    dispose_cold(empty,rejected);dispose_cold(empty,released);
    require(lifetime.expired(),"ordinary released payload returns its ownership credit only after cold destruction");
    graph_core::PreparedExecution retry;prepare(run,retry);
    require(run.executor.apply(std::move(retry))==Status::ok,"ordinary Release cleanup enables fresh candidate registration");
    feed(run,1,2,zero,4);exact_values(last_output(run.capture),expected);
}
void running_cancel_resets_continuing_state_before_ack() {
    Running run(2,16,8,3,recursive_graph());run.workers.paused_node=3;run.workers.start(2);
    const std::array<float,4> input{1,0,0,0},zero{};
    const auto accepted=run.submit_at(1,0,1,input,0);
    require(accepted.admission==NumericAdmission::Accepted,"accept running cancellation packet");
    pump_until_paused(run);
    run.executor.cancel_ready_tasks();
    require(run.executor.has_pending_tasks(),"running cancellation cannot free worker workspace before acknowledgement");
    resume(run.workers);run.drain();
    require(run.capture.terminals.size()==1 && run.capture.terminals[0].ticket==accepted.ticket &&
        run.capture.terminals[0].terminal==NumericTerminal::Cancelled,"one cancelled root terminal after worker/reset acknowledgement");
    const auto published=std::count_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& value){return value.node==3 && value.available;});
    require(published==0,"cancelled invocation never publishes its partial recurrence state");
    feed(run,1,2,zero,4);exact_values(last_output(run.capture),zero);
    require(!run.workers.barrier_timeout,"running cancel schedule completes inside explicit gate bound");
}
void persist_observes_committed_graph_while_actual_worker_runs() {
    ControlFixture fixture;fixture.install();
    auto& run=fixture.run;run.workers.paused_node=3;run.workers.start(2);
    const std::array<float,4> input{1,0,0,0},expected{1,.5,.25,.125};
    require(run.submit_at(1,0,1,input,0).admission==NumericAdmission::Accepted,"accept processing during persistence scenario");
    pump_until_paused(run);
    const auto state=fixture.send(graph_core::GetState{});
    require(state.accepted && state.state.graph_revision==1 && state.state.applied_numeric,"control observes committed graph during active DSP");
    fixture.persistence.status=Status::unavailable;
    const auto failed=fixture.send(graph_core::ExplicitPersist{1});
    require(!failed.accepted && failed.error==graph_core::ControlError::persistence_failure && failed.state.persisted_graph_revision==0,"failed persistence leaves committed graph and persisted revision unchanged");
    const auto failed_replay=fixture.service.submit(fixture.session.identity,{fixture.request,fixture.revision},graph_core::ExplicitPersist{1});
    require(!failed_replay.accepted && fixture.persistence.writes==1,"failed Persist exact replay does not repeat storage effect");
    fixture.persistence.status=Status::ok;
    const auto saved=fixture.send(graph_core::ExplicitPersist{1});
    require(saved.accepted && saved.state.persisted_graph_revision==1 && fixture.persistence.revision==1,"explicit Persist commits exact applied revision");
    require(fixture.persistence.stored.numeric && graph_core::same_numeric_processing_graph(*fixture.persistence.stored.numeric,run.definition),"persistence receives owning committed DTO, not active worker buffers");
    const auto replay=fixture.service.submit(fixture.session.identity,{fixture.request,fixture.revision},graph_core::ExplicitPersist{1});
    require(replay.accepted && fixture.persistence.writes==2 && run.executor.has_pending_tasks(),"successful Persist replay neither rewrites nor releases active DSP");
    resume(run.workers);run.drain();exact_values(last_output(run.capture),expected);
}
void completion_credit_pressure_progresses_without_a_new_packet() {
    Running run(1,1);
    const auto reserved=run.executor.scheduler_diagnostics().prepared_reserved_bytes;
    for(std::uint64_t sequence=1;sequence<=32;++sequence){
        require(run.submit(sequence,impulse).admission==NumericAdmission::Accepted,"minimum-credit graph accepts after full reuse");
        auto* queue=run.executor.context()->ready_task_queue();
        require(queue->run_one(),"one actual source task claims the sole ready credit");
        const auto held=run.executor.scheduler_diagnostics();bounded(held);
        require(held.finished==1 && held.ready_capacity==1 && run.executor.has_pending_tasks(),"finished task retains sole completion credit before owner acknowledgement");
        require(!queue->run_one(),"unacknowledged completion cannot be claimed twice");
        run.drain(true);
        const auto idle=run.executor.scheduler_diagnostics();reclaimed(idle);
        require(idle.prepared_reserved_bytes==reserved && idle.peak_ready==1 && idle.peak_finished==1,"ready/completion saturation has constant reserved storage and progress");
    }
    require(run.capture.terminals.size()==32,"no successor packet is needed to release continuations or terminal ack");
}
NumericProcessingGraph fft_fanout_history_graph() {
    auto result=graph();
    ConfiguredProcessingNode history;
    require(bool(make_processing_node("Spectrogram",4,profile().admission,history)),"make ordered first FFT recipient");
    history.parameters=HistoryProcessingParameters{8,true};
    history.inputs[0].contract=result.nodes[2].outputs[0].contract;
    require(bool(derive_processing_node_contracts(history,profile().admission)),"derive History from shared FFT plane");
    result.nodes[3]=std::move(history);
    return result;
}
std::vector<std::uint64_t> fanout_sequences(const Capture& capture,NodeId recipient) {
    std::vector<std::uint64_t> result;
    for(const auto& record:capture.records)if(record.node==recipient && !record.port){
        require(record.available && record.status==Status::ok,"both FFT recipients receive an available result");
        result.push_back(record.causal_sequence);
    }
    return result;
}
void independent_fft_recipient_progresses_while_first_waits() {
    Running run(2,16,8,3,fft_fanout_history_graph());
    run.workers.paused_node=4;
    run.workers.paused_sequence=1;
    run.workers.start(2);
    const std::array<float,8> first{.25f},second{.5f};
    const auto reserved=run.executor.scheduler_diagnostics().prepared_reserved_bytes;
    const auto first_input=run.submit(1,first);
    require(first_input.admission==NumericAdmission::Accepted && first_input.ticket,"accept first shared FFT packet");
    pump_until_paused(run);
    const auto second_input=run.submit(2,second);
    require(second_input.admission==NumericAdmission::Accepted && second_input.ticket,"accept second packet while first recipient holds its preceding frame");
    wait_output(run,5,2);
    const std::vector<std::uint64_t> expected{1,2};
    require(fanout_sequences(run.capture,4).empty(),"first ordered recipient is still paused when the independent recipient finishes");
    require(fanout_sequences(run.capture,5)==expected,"independent recipient receives both frames exactly once in order before release");
    exact_values(last_output(run.capture,5),std::array<float,5>{1.5f,2.f,2.5f,2.f,1.5f});
    const auto held=run.executor.scheduler_diagnostics();
    bounded(held);
    require(held.active_ingress==2 && held.active_output_leases && run.capture.terminals.empty(),"pending edge and held consumer retain both source records");
    require(held.prepared_reserved_bytes==reserved,"partial fan-out retains prepared storage bounds");
    resume(run.workers);run.drain();
    require(!run.workers.barrier_timeout,"independent receipt occurred while the first recipient gate was held");
    require(fanout_sequences(run.capture,4)==expected && fanout_sequences(run.capture,5)==expected,"retry delivers the pending edge without replaying delivered edges");
    DataFrameView history;
    std::uint64_t filled=0;
    history_ready(run,4,history,filled);
    require(filled==2,"ordered History contains both original FFT frames");
    exact_values(copy_history(history,4),std::array<float,10>{.25f,.25f,.25f,.25f,.25f,.5f,.5f,.5f,.5f,.5f});
    run.executor.release_read_barriers();
    require(run.capture.terminals.size()==2 && std::ranges::all_of(run.capture.terminals,[](const auto& terminal){
        return terminal.terminal==NumericTerminal::Succeeded && terminal.status==Status::ok;
    }),"both accepted packets complete successfully after final reader release");
    const auto committed=std::array{run.capture.terminals[0].ticket,run.capture.terminals[1].ticket};
    require(std::min(committed[0],committed[1])==first_input.ticket &&
        std::max(committed[0],committed[1])==second_input.ticket,"each accepted packet has exactly one terminal");
    reclaimed(run.executor.scheduler_diagnostics());
}
NumericProcessingGraph four_fft_windows_graph() {
    auto result=graph();
    result.nodes[0]=source(32);
    result.nodes[1]=framed(result.nodes[0],8);
    return result;
}
std::array<float,32> four_window_pcm() {
    std::array<float,32> packet{};
    for(std::size_t window=0;window<4;++window)packet[window*8]=float(window+1)/4.f;
    return packet;
}
NumericProcessingGraph pooled_fft_result_graph() {
    auto result=four_fft_windows_graph();
    const auto& contract=result.nodes[4].outputs[0].contract;
    // SameConvolution declares variable row width. FrameStride preserves that
    // contract while an ordered zero-copy reader holds the actual result.
    ConfiguredProcessingNode ordered{6,"FrameStride",TransformProcessingParameters{
        {{"every_n",NumericLiteral{std::uint64_t{1}}},{"materialize",false}}},
        {{0,PortDirection::Input,contract}},{{0,PortDirection::Output,contract}}};
    auto fast=convolution(result.nodes[4],1);
    fast.id=7;
    result.nodes.push_back(std::move(ordered));result.nodes.push_back(std::move(fast));
    result.edges.push_back({5,6,0,0});result.edges.push_back({5,7,0,0});
    return result;
}
void report_convolution_starts(const Workers& workers) {
    for(const auto& trace:workers.traces){
        if(trace.event!=ReadyTaskEvent::Start || trace.identity.node!=5)continue;
        const auto& identity=trace.identity;
        const auto& stamp=identity.stamp;
        std::fprintf(stderr,"convolution Start ticket=%llu workspace=%llu interval=%d begin=%lld samples=%llu\n",
            static_cast<unsigned long long>(identity.ticket),static_cast<unsigned long long>(identity.workspace),int(stamp.has_sample_interval),
            static_cast<long long>(stamp.sample_begin),static_cast<unsigned long long>(stamp.sample_count));
    }
}
void reused_convolution_workspace(const Workers& workers) {
    std::set<std::uint64_t> workspaces,tickets;
    std::set<std::int64_t> interval_starts;
    std::size_t starts=0;
    for(const auto& trace:workers.traces){
        if(trace.event!=ReadyTaskEvent::Start || trace.identity.node!=5)continue;
        const auto& identity=trace.identity;
        workspaces.insert(identity.workspace);tickets.insert(identity.ticket);
        if(identity.stamp.has_sample_interval&&identity.stamp.sample_count==8)interval_starts.insert(identity.stamp.sample_begin);
        ++starts;
    }
    const bool exact=starts==3 && !workspaces.empty() && workspaces.size()<=2 && !workspaces.contains(0) &&
        tickets.size()==3 && !tickets.contains(0) && interval_starts==std::set<std::int64_t>{0,8,16};
    if(!exact){
        std::fprintf(stderr,"convolution under held result pressure starts=%zu workspaces=%zu tickets=%zu exact_windows=%zu\n",
            starts,workspaces.size(),tickets.size(),interval_starts.size());
        report_convolution_starts(workers);
    }
    require(exact,"three original convolution windows reuse at most two writable workspaces while the fourth result waits");
}
void final_workspace_reservation_policy() {
    using dataflow_runtime::detail::GraphTask;
    using dataflow_runtime::detail::older_pending_workspace_needed;
    GraphTask older,youngest;
    older.slot=2;older.node=4;older.event=5;older.rank=3;older.phase=GraphTask::Phase::Pending;
    youngest.slot=0;youngest.node=4;youngest.event=6;youngest.rank=1;youngest.phase=GraphTask::Phase::Pending;
    require(older_pending_workspace_needed(youngest,older),"existing older pending record reserves the last writable workspace");
    require(!older_pending_workspace_needed(older,youngest) && !older_pending_workspace_needed(older,older),
        "a younger or identical invocation cannot reserve an older candidate's workspace");
    youngest.event=older.event;youngest.rank=4;
    require(older_pending_workspace_needed(youngest,older),"same-source windows reserve by causal rank");
    dataflow_runtime::detail::State assigned;
    older.working_state=&assigned;
    require(!older_pending_workspace_needed(youngest,older),"older pending invocation with its own workspace needs no extra reservation");
    older.working_state=nullptr;older.phase=GraphTask::Phase::Finished;
    require(!older_pending_workspace_needed(youngest,older),"an older finished invocation needs no additional writable workspace");
    older.phase=GraphTask::Phase::Pending;older.node=5;
    require(!older_pending_workspace_needed(youngest,older),"another node cannot consume this node's workspace reservation");
}
void staged_workspace_waiters_replay_once() {
    auto settings=stateless_profile();settings.result_slots_per_node=5;
    Running run(2,16,8,3,stateless_graph(),2,settings);
    run.workers.paused_node=3;run.workers.paused_sequence=1;run.workers.start(2);
    std::array<std::uint64_t,5> accepted{};
    for(std::size_t at=0;at<accepted.size();++at){
        std::array<float,4> input{};input.fill(float(at+1));
        const auto submitted=run.submit(at+1,input);
        require(submitted.admission==NumericAdmission::Accepted && submitted.ticket,"admit five independent records with just two writable workspaces");
        accepted[at]=submitted.ticket;
        if(!at)pump_until_paused(run);
    }
    pump_until_finished(run,3,2);
    const auto held=run.executor.scheduler_diagnostics();
    require(held.active_ingress==accepted.size() && held.active_reorder && fanout_sequences(run.capture,3).empty(),
        "the early held workspace blocks publication while distinct later results remain admitted");
    resume(run.workers);run.drain();
    const std::vector<std::uint64_t> expected{1,2,3,4,5};
    require(fanout_sequences(run.capture,3)==expected && run.capture.terminals.size()==accepted.size() && !run.workers.barrier_timeout,
        "one workspace release drains every admitted record in order without input or rearm");
    std::size_t at=0;
    for(const auto& record:run.capture.records){
        if(record.node!=3 || record.port || !record.available)continue;
        const auto& terminal=run.capture.terminals[at];
        require(terminal.ticket==accepted[at] && terminal.terminal==NumericTerminal::Succeeded,"one successful terminal for each accepted source payload");
        std::array<float,4> values{};values.fill(2.f*float(++at));exact_values(record,values);
    }
    reclaimed(run.executor.scheduler_diagnostics());
}
NumericProcessingGraph terminal_credit_graph() {
    auto definition=stateless_graph();
    auto intermediate=definition.nodes.back();
    intermediate.id=2;
    definition.nodes.push_back(std::move(intermediate));
    definition.edges={{1,2,0,0},{2,3,0,0}};
    return definition;
}
FrameStamp retry_marker(std::uint64_t sequence,std::size_t count) {
    FrameStamp result;result.sequence=result.source_sequence=sequence;result.producer_epoch=7;result.generation=1;
    result.has_sample_interval=true;result.sample_count=count;
    result.timestamp_ticks=result.sample_begin=std::int64_t((sequence-1)*count);
    return result;
}
void retry_facade_rejects_unbound_context_without_mutation() {
    Running run,other;
    dataflow_runtime::RuntimeContext unbound;
    const auto* plan=run.executor.plan();const auto* context=run.executor.context();
    const auto stamp=retry_marker(1,impulse.size());
    dataflow_runtime::SourceResultWitness witness;witness.occupied=777;
    const auto sentinel=witness;
    const auto revision=context->mutation_revision();const auto before=run.executor.scheduler_diagnostics();
    require(plan->source_retry_state(1,0,stamp,unbound,&witness)==dataflow_runtime::SourceRetryState::Inactive &&
        plan->source_retry_state(1,0,stamp,*other.executor.context(),&witness)==dataflow_runtime::SourceRetryState::Inactive,
        "unbound and foreign prepared contexts cannot observe this plan");
    require(plan->source_retry_state(999999,0,stamp,*context,&witness)==dataflow_runtime::SourceRetryState::InvalidSource &&
        plan->source_retry_state(1,1,stamp,*context,&witness)==dataflow_runtime::SourceRetryState::InvalidSource,
        "facade validates the actual numeric source and output port");
    require(plan->source_retry_state(1,0,stamp,*context,&witness)==dataflow_runtime::SourceRetryState::Ready && witness==sentinel,
        "unsupported witness output remains untouched, including a Ready observation");
    const auto after=run.executor.scheduler_diagnostics();
    require(context->mutation_revision()==revision && before.accepted==after.accepted && before.not_accepted==after.not_accepted &&
        before.terminal==after.terminal && before.dispatcher_passes==after.dispatcher_passes &&
        before.dispatcher_candidates==after.dispatcher_candidates,"query never admits, services, commits or advances owner counters");
}
void retry_facade_describes_held_source_results() {
    auto settings=stateless_profile();settings.result_slots_per_node=2;settings.source_terminal_slots=8;
    Running run(2,16,8,3,terminal_credit_graph(),2,settings);
    const std::array<float,4> input{1,2,3,4};
    require(run.submit(1,input).admission==NumericAdmission::Accepted && run.submit(2,input).admission==NumericAdmission::Accepted,
        "two source result records are admitted before worker execution");
    require(run.submit(3,input).admission==NumericAdmission::NotAccepted,"physical source records fill before the separate terminal budget");
    const auto marker=retry_marker(3,input.size());
    graph_core::frames::Stamp core_marker;core_marker.sequence=core_marker.source_sequence=3;
    core_marker.producer_epoch=7;core_marker.generation=1;core_marker.has_sample_interval=true;
    core_marker.timestamp_ticks=core_marker.sample_begin=8;core_marker.sample_count=4;
    const auto revision=run.executor.context()->mutation_revision();const auto before=run.executor.scheduler_diagnostics();
    dataflow_runtime::SourceResultWitness facade,executor;
    require(run.executor.plan()->source_retry_state(1,0,marker,*run.executor.context(),&facade)==dataflow_runtime::SourceRetryState::TaskCredit &&
        run.executor.source_retry_state(1,0,core_marker,&executor)==dataflow_runtime::SourceRetryState::TaskCredit && facade==executor,
        "prepared facade and running executor share the same TaskCredit observation and owning witness");
    require(facade.occupied==2 && facade.records[0].sequence==1 && facade.records[1].sequence==2 &&
        !facade.links_truncated,"witness retains exact held source occupancies without consuming them");
    const auto after=run.executor.scheduler_diagnostics();
    require(run.executor.context()->mutation_revision()==revision && before.accepted==after.accepted && before.not_accepted==after.not_accepted &&
        before.terminal==after.terminal && before.dispatcher_passes==after.dispatcher_passes,"TaskCredit witness query has no owner execution side effects");
    run.workers.start(2);run.drain();
    const auto retained=facade;
    require(run.executor.plan()->source_retry_state(1,0,marker,*run.executor.context(),&facade)==dataflow_runtime::SourceRetryState::Ready &&
        facade==retained,"drained readiness returns without rewriting an unsupported witness");
    require(run.submit(3,input).admission==NumericAdmission::Accepted,"observing pressure never consumes the retried sequence");
    run.drain();reclaimed(run.executor.scheduler_diagnostics());
}
void source_receipts_have_their_own_budget(std::size_t credits) {
    auto settings=stateless_profile();
    settings.source_terminal_slots=credits;
    Running run(2,16,8,3,terminal_credit_graph(),2,settings);
    run.capture.minimum_node=2;
    run.workers.paused_node=3;run.workers.paused_sequence=1;run.workers.start(2);
    const std::array<float,4> input{1,2,3,4};
    std::vector<std::uint64_t> tickets;
    for(std::size_t sequence=1;sequence<=credits;++sequence){
        const auto packet=run.submit(sequence,input);
        require(packet.admission==NumericAdmission::Accepted && packet.ticket,"source may reuse its results while descendant receipts are held");
        tickets.push_back(packet.ticket);
        if(sequence==1)pump_until_paused(run);
        if(sequence<=settings.result_slots_per_node)wait_output(run,2,sequence);
    }
    const auto held=run.executor.scheduler_diagnostics();
    require(held.result_record_capacity==6 && held.ingress_capacity==credits &&
        held.active_ingress==credits && run.capture.terminals.empty(),"receipt budget is independent of two result slots per node");
    const auto refused=run.submit(credits+1,input);
    require(refused.admission==NumericAdmission::NotAccepted && !refused.ticket,"full receipt budget refuses the incoming packet");
    graph_core::frames::Stamp retry;
    retry.sequence=retry.source_sequence=credits+1;retry.producer_epoch=7;retry.generation=1;
    retry.has_sample_interval=true;retry.sample_count=input.size();
    retry.timestamp_ticks=retry.sample_begin=std::int64_t(credits*input.size());
    require(run.executor.source_retry_state(1,0,retry)==dataflow_runtime::SourceRetryState::TerminalCredit &&
        !run.executor.source_retry_ready(1,0,retry),"retry observation identifies the exhausted receipt budget");
    dataflow_runtime::SourceResultWitness untouched;untouched.occupied=777;
    const auto sentinel=untouched;
    require(run.executor.plan()->source_retry_state(1,0,retry_marker(credits+1,input.size()),*run.executor.context(),&untouched)==
        dataflow_runtime::SourceRetryState::TerminalCredit && untouched==sentinel,
        "facade preserves terminal priority and does not fabricate a TaskCredit witness");
    resume(run.workers);run.drain();
    require(run.executor.source_retry_state(1,0,retry)==dataflow_runtime::SourceRetryState::Ready &&
        run.executor.source_retry_ready(1,0,retry),"retry readiness returns with terminal credit");
    require(run.capture.terminals.size()==tickets.size() && !run.workers.barrier_timeout,"every admitted packet completes after release");
    for(const auto ticket:tickets)
        require(std::ranges::count_if(run.capture.terminals,[ticket](const auto& terminal){
            return terminal.ticket==ticket && terminal.terminal==NumericTerminal::Succeeded;
        })==1,"one successful terminal per accepted ticket");
    reclaimed(run.executor.scheduler_diagnostics());
}
std::size_t pooled_windows(const Capture& capture,NodeId node) {
    return fanout_sequences(capture,node).size();
}
void wait_for_result_pressure(Running& run) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"commit available pooled windows");
        const auto diagnostics=run.executor.scheduler_diagnostics();
        if(pooled_windows(run.capture,3)==4 && pooled_windows(run.capture,4)==4 && pooled_windows(run.capture,7)==3 &&
           diagnostics.waiting_result_routes==1 && diagnostics.active_workspaces==1)return;
        require(std::chrono::steady_clock::now()<until,"fourth FFT output reaches a saturated result pool while fast sibling progresses");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
void verify_pooled_payloads(const Capture& capture,NodeId reader) {
    std::size_t window=0;
    for(const auto& record:capture.records){
        if(record.node!=reader || record.port || !record.available)continue;
        require(window<4 && record.causal_sequence==1,"each result belongs to the original ingress exactly once");
        const auto factor=float(++window);
        exact_values(record,std::array<float,5>{.75f*factor,1.f*factor,1.25f*factor,1.f*factor,.75f*factor});
    }
    require(window==4,"reader receives all four ordered payloads");
}
void verify_pooled_fft_recovery(Running& run,std::size_t reserved,std::uint64_t ticket) {
    require(pooled_windows(run.capture,6)==4 && pooled_windows(run.capture,7)==4,"both recipients receive all four original windows once");
    verify_pooled_payloads(run.capture,6);
    verify_pooled_payloads(run.capture,7);
    const auto idle=run.executor.scheduler_diagnostics();reclaimed(idle);
    require(!idle.active_result_records && !idle.waiting_result_routes && idle.peak_waiting_result_routes &&
        idle.peak_result_records<=idle.result_record_capacity && idle.prepared_reserved_bytes==reserved,"release reclaims result credits and preserves the cold memory plateau");
    require(run.capture.terminals.size()==1 && run.capture.terminals.front().ticket==ticket &&
        run.capture.terminals.front().terminal==NumericTerminal::Succeeded,"four original windows produce exactly one terminal for their accepted packet");
    for(std::size_t pass=0;pass<8;++pass)
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"empty coordinator pass remains idle");
    const auto quiet=run.executor.scheduler_diagnostics();
    require(quiet.dispatcher_passes==idle.dispatcher_passes+8 && quiet.dispatcher_candidates==idle.dispatcher_candidates,
        "coordinator wakes without reconsidering inactive task records");
}
void ready_result_records_saturate_then_reclaim() {
    auto settings=profile();settings.result_slots_per_node=3;
    Running run(2,16,8,3,pooled_fft_result_graph(),2,settings);
    run.workers.paused_node=6;run.workers.paused_sequence=1;run.workers.start(2);
    const auto reserved=run.executor.scheduler_diagnostics().prepared_reserved_bytes;
    const auto source=run.submit(1,four_window_pcm());
    require(source.admission==NumericAdmission::Accepted && source.ticket,"admit all four windows in one owning PCM packet");
    pump_until_paused(run);
    wait_for_result_pressure(run);
    require(!pooled_windows(run.capture,6) && pooled_windows(run.capture,5)==3 && run.capture.terminals.empty(),
        "fast reader receives three results while the ordered reader holds the producer result pool");
    exact_values(last_output(run.capture,7),std::array<float,5>{2.25f,3.f,3.75f,3.f,2.25f});
    {std::lock_guard lock(run.workers.mutex);reused_convolution_workspace(run.workers);}
    const auto held=run.executor.scheduler_diagnostics();bounded(held);
    require(held.active_ingress==1 && held.active_ingress<held.ingress_capacity && held.waiting_result_routes && held.active_result_records>=3 &&
        held.active_result_records<=held.result_record_capacity && held.prepared_reserved_bytes==reserved,
        "fourth target result waits while the same source still has spare ingress credits");
    resume(run.workers);run.drain();
    require(!run.workers.barrier_timeout,"held result pressure makes bounded progress without another submission");
    verify_pooled_fft_recovery(run,reserved,source.ticket);
}
NumericProcessingGraph switch_fft_result_graph() {
    auto result=four_fft_windows_graph();
    const auto& fft=result.nodes[2];
    ConfiguredProcessingNode route;
    require(bool(make_processing_node("Switch",5,profile().admission,route)),"make dense FFT Switch");
    route.parameters=RouteProcessingParameters{2,0,true};
    route.inputs[0].contract=fft.outputs[0].contract;
    require(bool(derive_processing_node_contracts(route,profile().admission)),"derive selected and typed-zero outputs from the same FFT plane");
    ConfiguredProcessingNode zero;
    require(bool(make_processing_node("Spectrogram",6,profile().admission,zero)),"make ordered reader of the inactive Switch output");
    zero.parameters=HistoryProcessingParameters{8,true};zero.inputs[0].contract=route.outputs[1].contract;
    require(bool(derive_processing_node_contracts(zero,profile().admission)),"derive typed-zero History from the inactive FFT route");
    auto active=convolution(fft,1);active.id=7;active.inputs[0].contract=route.outputs[0].contract;
    result.nodes[4]=std::move(route);result.nodes.push_back(std::move(zero));result.nodes.push_back(std::move(active));
    result.edges.push_back({5,6,1,0});result.edges.push_back({5,7,0,0});
    return result;
}
void await_fft_credit_with_zero_reader_held(Running& run) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for(;;){
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"commit ready Switch and FFT work while inactive branch is held");
        const auto d=run.executor.scheduler_diagnostics();
        if(pooled_windows(run.capture,7)==2 && pooled_windows(run.capture,4)>=3 && d.waiting_result_routes)return;
        require(std::chrono::steady_clock::now()<until,"direct FFT sibling exceeds two results while held owned-zero reader still occupies its Switch record");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
}
void verify_switch_branch(const Capture& capture,NodeId node,PortId port,bool zero) {
    std::size_t seen=0;
    std::uint64_t prior_sequence=0;
    for(const auto& frame:capture.records){
        if(frame.node!=node || frame.port!=port)continue;
        require(seen<4 && frame.available && frame.status==Status::ok && frame.causal_sequence==1 &&
            frame.sequence>prior_sequence,
            "each Switch branch publishes once on the original accepted packet");
        if(node==5)require(frame.has_interval && frame.sample_begin==std::int64_t(seen*8) && frame.sample_count==8,
            "Switch output keeps the original FFT sample interval");
        else require(!frame.has_interval && !frame.sample_count && !frame.sample_begin && !frame.timestamp,
            "the convolution's generic output does not invent a clock interval");
        prior_sequence=frame.sequence;
        std::array<float,5> expected{};
        ++seen;if(!zero)expected.fill(float(seen)/4.f);
        exact_values(frame,expected);
    }
    require(seen==4,"each Switch branch has all four exact windows in order");
}
void verify_inactive_switch_history(Running& run) {
    DataFrameView history;std::uint64_t filled=0;
    history_ready(run,6,history,filled);
    require(filled==4 && pooled_windows(run.capture,6)==4,"ordered inactive reader publishes each original typed-zero row once");
    const auto& view=std::get<NumericView>(history.payload);
    require(view.actual==std::array<std::size_t,2>{4,5} && view.contract && view.contract->dtype==DType::Float32,
        "inactive FFT History retains four five-bin Float32 rows");
    exact_values(copy_history(history,6),std::array<float,20>{});
    run.executor.release_read_barriers();
}
void owned_switch_output_does_not_pin_upstream_fft_results() {
    auto settings=profile();settings.result_slots_per_node=2;
    Running run(2,16,8,3,switch_fft_result_graph(),2,settings);
    run.workers.paused_node=6;run.workers.paused_sequence=1;run.workers.start(2);
    const auto accepted=run.submit(1,four_window_pcm());
    require(accepted.admission==NumericAdmission::Accepted && accepted.ticket,"one accepted packet supplies four Switch windows");
    pump_until_paused(run);await_fft_credit_with_zero_reader_held(run);
    require(pooled_windows(run.capture,5)==2 && !pooled_windows(run.capture,6) && run.capture.terminals.empty(),
        "both active readers consumed their leases while only the inactive Switch readers hold its results");
    resume(run.workers);run.drain();
    verify_switch_branch(run.capture,5,0,false);verify_switch_branch(run.capture,5,1,true);
    verify_inactive_switch_history(run);verify_switch_branch(run.capture,7,0,false);
    require(pooled_windows(run.capture,4)==4 && !run.workers.barrier_timeout && run.capture.terminals.size()==1 &&
        run.capture.terminals.front().ticket==accepted.ticket && run.capture.terminals.front().terminal==NumericTerminal::Succeeded,
        "inactive branch release completes every original window and acknowledges the one accepted packet once");
    reclaimed(run.executor.scheduler_diagnostics());
}
void held_publication_pressure_is_bounded_and_recovers() {
    Running run(4,4);run.workers.start(4);
    feed(run,1,1,impulse,0);
    const auto reserved=run.executor.scheduler_diagnostics().prepared_reserved_bytes;
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=4;}
    require(run.submit(2,impulse).admission==NumericAdmission::Accepted,"accept held-publication pressure packet");
    pump_until_paused(run);
    std::uint64_t retry=3;bool refused=false;
    for(std::size_t attempt=0;attempt<64;++attempt){
        const auto result=run.submit(retry,impulse);
        bounded(run.executor.scheduler_diagnostics());
        if(result.admission==NumericAdmission::NotAccepted){require(!result.ticket,"bounded pressure refusal has no ticket");refused=true;break;}
        require(result.admission==NumericAdmission::Accepted,"pressure packets are valid whole PCM packets");
        ++retry;
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"owner services bounded continuations while publication readers are held");
    }
    const auto pressure=run.executor.scheduler_diagnostics();bounded(pressure);
    require(refused && pressure.active_ingress && pressure.active_tasks && pressure.active_output_leases,"finite admission stops before retained task/publication/root storage expands");
    require(pressure.active_publications && pressure.active_workspaces,"held actual kernel exercises publication and scratch credits simultaneously");
    require(pressure.prepared_reserved_bytes==reserved,"holding worker/readers does not grow prepared storage");
    resume(run.workers);run.drain();reclaimed(run.executor.scheduler_diagnostics());
    require(run.submit(retry,impulse).admission==NumericAdmission::Accepted,"only refused packet may be resubmitted after credits return");
    run.drain();reclaimed(run.executor.scheduler_diagnostics());
    require(run.executor.scheduler_diagnostics().prepared_reserved_bytes==reserved,"all credit pressure/reclamation preserves storage plateau");
    require(!run.workers.barrier_timeout,"pressure recovery releases both disjoint operation slots inside gate bound");
}
void resource_admission_failure_preserves_live_graph() {
    Running run(1);run.workers.start(1);
    const auto* working=run.executor.plan();
    auto resources=run.settings.resources;resources.max_peak_bytes=1;
    graph_core::PreparedExecution rejected;
    require(run.executor.prepare_numeric(run.definition,{run.settings.admission,resources},rejected)==Status::exhausted,"cold graph/scheduler/workspace budget refuses insufficient peak reservation");
    require(!rejected && run.executor.plan()==working,"failed resource admission cannot replace live plan");
    feed(run,1,1,impulse,0);independent_impulse_oracle(run.capture);
    reclaimed(run.executor.scheduler_diagnostics());
}
void queued_cancellation_and_input_ownership_do_not_leave_a_hole() {
    Running run(2);
    std::array<float,8> borrowed{1,0,0,0,0,0,0,0};
    const auto cancelled=run.submit(1,borrowed);
    require(cancelled.admission==NumericAdmission::Accepted,"admit queued cancellation fixture");
    run.executor.cancel_ready_tasks();run.executor.cancel_ready_tasks();
    run.drain(true);
    require(run.capture.terminals.size()==1 && run.capture.terminals[0].terminal==NumericTerminal::Cancelled,"duplicate cancellation yields a single ordered terminal");
    const auto accepted=run.submit(2,borrowed);
    require(accepted.admission==NumericAdmission::Accepted,"cancelled sequence does not block the next valid packet");
    borrowed.fill(0);
    run.workers.start(2);run.drain();
    independent_impulse_oracle(run.capture);
    require(run.capture.terminals.size()==2 && run.capture.terminals[1].ticket==accepted.ticket,"queued source owns payload through late worker claim and terminal ack");
    run.executor.cancel_ready_tasks();
    run.drain();
    require(run.capture.terminals.size()==2,"late cancel cannot replay or duplicate a retired packet");
    reclaimed(run.executor.scheduler_diagnostics());
}
void owner_teardown_preserves_running_worker_lifetime() {
    std::weak_ptr<const PreparedGraph> lifetime;
    {
        Workers external;external.paused_node=3;
        auto settings=profile();settings.ready_task_executor=&external;
        auto run=std::make_unique<Running>(0,16,8,3,recursive_graph(),2,settings);
        auto base=run->executor.pin_preparation_base();lifetime=base.plan;base={};
        external.start(1);
        const std::array<float,4> input{1,0,0,0};
        require(run->submit_at(1,0,1,input,0).admission==NumericAdmission::Accepted,"accept actual worker before emergency owner teardown");
        pump_until_paused(*run,&external);
        run.reset();
        require(!lifetime.expired(),"running task retains prepared graph/state after owner/context destruction");
        resume(external);
    }
    require(lifetime.expired(),"last worker acknowledgement releases abandoned graph without owner callback");
}
void abandoned_history_query_releases_future_writer() {
    Running run(2,16,8,3,history_graph());run.workers.paused_node=6;run.workers.start(2);
    require(run.submit(1,impulse).admission==NumericAdmission::Accepted,"accept writer for abandoned read query");
    pump_until_paused(run);
    DataFrameView borrowed;
    require(run.executor.plan()->history(6,0,*run.executor.context(),borrowed)==Status::would_block,"query installs active writer barrier");
    run.executor.release_read_barriers();resume(run.workers);run.drain();
    feed(run,1,2,impulse,8);
    std::uint64_t filled=0;history_ready(run,6,borrowed,filled);
    require(filled==2,"abandoned query does not strand the next history writer or lose a row");
    run.executor.release_read_barriers();run.drain();
    reclaimed(run.executor.scheduler_diagnostics());
}
std::vector<Record> stateless_serial_oracle(bool unavailable) {
    Running run(0,16,8,3,stateless_graph(),2,stateless_profile());
    const std::array<float,4> first=unavailable?std::array<float,4>{-1,0,0,0}:std::array<float,4>{1,1,1,1};
    const std::array<float,4> two{2,2,2,2},three{3,3,3,3};
    feed(run,1,1,first,0);feed(run,1,2,two,4);feed(run,1,3,three,8);
    exact_values(last_output(run.capture),std::array<float,4>{6,6,6,6});
    return canonical(std::move(run.capture.records));
}
void independent_invocations_commit_reverse_finish_in_order(bool unavailable) {
    const auto oracle=stateless_serial_oracle(unavailable);
    const std::array<float,4> first=unavailable?std::array<float,4>{-1,0,0,0}:std::array<float,4>{1,1,1,1};
    const std::array<float,4> two{2,2,2,2},three{3,3,3,3};
    for(const auto count:{1u,2u,4u}){
        Running run(count,16,8,3,stateless_graph(),2,stateless_profile());
        if(count>1){run.workers.paused_node=3;run.workers.paused_sequence=1;}
        run.workers.start(count);
        require(run.submit_at(1,0,1,first,0).admission==NumericAdmission::Accepted,"first independent invocation accepted");
        if(count>1)pump_until_paused(run);else run.drain();
        require(run.submit_at(1,0,2,two,4).admission==NumericAdmission::Accepted,"second independent invocation accepted with a disjoint prepared workspace");
        if(count>1){
            pump_until_finished(run,3,2);
            require(std::none_of(run.capture.records.begin(),run.capture.records.end(),[](const Record& value){return value.node==3 && value.causal_sequence==2;}),"out-of-order Finished output waits for local publication frontier");
            {std::lock_guard lock(run.workers.mutex);require(!finished_packet(run.workers,3,1),"real second invocation finishes before held first invocation");}
            resume(run.workers);
        }
        run.drain();feed(run,1,3,three,8);
        require(canonical(run.capture.records)==oracle,"ordered per-port status/payload/time/lineage equals independent serial contract");
        require(run.capture.terminals.size()==3,"reverse completion leaves no accepted packet hole");
        require(run.capture.records.front().available!=unavailable,"Unavailable and available invocation outputs remain distinct");
        exact_values(last_output(run.capture),std::array<float,4>{6,6,6,6});
        reclaimed(run.executor.scheduler_diagnostics());
        if(count>1)require(run.executor.scheduler_diagnostics().peak_reorder>0 && run.executor.scheduler_diagnostics().peak_workspaces>=2,"reverse finish exercised real bounded Finished and disjoint scratch credits");
        require(!run.workers.barrier_timeout,"bounded local reorder makes progress without unbounded future work");
    }
}
void genuine_no_result_stride_releases_causal_frontier() {
    std::vector<Record> baseline;
    for(const auto count:{0u,1u,2u,4u}){
        Running run(count,16,8,3,stride_graph(),2,stateless_profile());run.workers.start(count);
        for(std::uint64_t sequence=1;sequence<=4;++sequence){
            const std::array<float,4> input{float(sequence),float(sequence),float(sequence),float(sequence)};
            feed(run,1,sequence,input,std::int64_t((sequence-1)*4));
        }
        const auto stride=run.executor.node_stats(4);
        require(stride && stride->calls==4 && stride->produced==2,"genuine no-result calls emit no fabricated unavailable or empty frame");
        const auto outputs=std::count_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& value){return value.node==4;});
        require(outputs==2,"skipped invocations release strands without a publication-order hole");
        exact_values(last_output(run.capture,4),std::array<float,4>{6,6,6,6});
        if(!count)baseline=canonical(run.capture.records);
        else require(canonical(run.capture.records)==baseline,"NoResult differs from Unavailable and preserves exact serial/1/2/4 output order");
        if(count)reclaimed(run.executor.scheduler_diagnostics());
    }
}
ConfiguredProcessingNode tempogram_branch(const ConfiguredProcessingNode& window,NodeId id,std::uint64_t method) {
    ConfiguredProcessingNode node{id,"TempogramSequence",TransformProcessingParameters{{
        {"input_rate",NumericLiteral{48000.}},{"window_length",NumericLiteral{std::uint64_t{4}}},
        {"hop",NumericLiteral{std::uint64_t{4}}},{"coefficients",NumericArray{std::vector<float>(4,1.f)}},
        {"center",false},{"method",NumericLiteral{method}},{"normalization",NumericLiteral{std::uint64_t{0}}},
        {"acf_fft_size",NumericLiteral{std::uint64_t{8}}}}},
        {{0,PortDirection::Input,window.outputs[0].contract}},{}};
    std::vector<OwnedProcessingContract> outputs;
    require(sequence_operation_output_contracts(node,std::get<NumericContract>(node.inputs[0].contract.view()),outputs)==Status::ok,
        "derive production TempogramSequence matrices and explicit coordinates");
    for(std::size_t port=0;port<outputs.size();++port)node.outputs.push_back({PortId(port),PortDirection::Output,std::move(outputs[port])});
    return node;
}
NumericProcessingGraph tempogram_window_graph() {
    auto contract=pcm_contract();contract.representation.normalization=Normalization::None;
    auto source=input_node(1,contract);
    auto window=framed(source,8);
    auto acf=tempogram_branch(window,4,0),fourier=tempogram_branch(window,5,1);
    return {"scheduler-tempogram-windows",{},{std::move(source),std::move(window),std::move(acf),std::move(fourier)},
        {{1,2,0,0},{2,4,0,0},{2,5,0,0}}};
}
std::size_t port_frames(const Capture& capture,NodeId node,PortId port=0) {
    return std::ranges::count_if(capture.records,[=](const auto& record){return record.node==node && record.port==port;});
}
void wait_for_acf_while_fourier_is_held(Running& run) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(port_frames(run.capture,4)<2) {
        require(run.executor.commit_ready_tasks({1,1},run.capture.callbacks())==Status::ok,"service independent TempogramSequence branches");
        require(std::chrono::steady_clock::now()<deadline,"both ACF windows publish before releasing the first Fourier invocation");
        std::unique_lock lock(run.workers.mutex);run.workers.changed.wait_for(lock,std::chrono::milliseconds(1));
    }
    require(!port_frames(run.capture,5) && run.capture.terminals.size()==1,
        "the held Fourier window cannot publish early or close the accepted packet");
}
void tempogram_clock(const Record& frame,std::size_t window) {
    const auto begin=std::int64_t(window*8);
    require(frame.status==Status::ok && frame.available && frame.causal_sequence==2 &&
        frame.source_sequence==2 && frame.has_interval && frame.sample_begin==begin &&
        frame.sample_count==8 && frame.timestamp==begin && frame.sample_rate==48000,
        "each completed Window keeps its exact start sample, timestamp, interval, clock and ingress");
    require(window==0 || !frame.discontinuity,"contiguous second Window has no gap");
}
double coordinate_at(const std::vector<std::byte>& bytes,std::size_t at) {
    std::uint64_t bits=0;
    for(std::size_t byte=0;byte<8;++byte)bits|=std::uint64_t(std::to_integer<unsigned char>(bytes[at*8+byte]))<<(8*byte);
    return std::bit_cast<double>(bits);
}
void verify_tempogram_rows(const Record& frame,std::size_t window) {
    const bool fourier=frame.node==5;
    const std::size_t width=fourier?3:4;
    require(frame.shape==std::array<std::size_t,2>{2,width} && frame.bits.size()==2*width &&
        frame.coordinate_bytes[0].size()==16 && frame.coordinate_bytes[1].size()==8*width,"two chronological rows with complete explicit axes");
    const auto step=fourier?12000.:1./48000.;
    require(coordinate_at(frame.coordinate_bytes[0],0)==0. && coordinate_at(frame.coordinate_bytes[0],1)==4./48000.,
        "row cadence equals explicit hop/Fs");
    for(std::size_t column=0;column<width;++column)
        require(coordinate_at(frame.coordinate_bytes[1],column)==double(column)*step,"FFT-bin and ACF-lag axes use declared sample rate");
    for(std::size_t row=0;row<2;++row) {
        const auto impulse=float(window*2+row+1)/4.f;
        for(std::size_t column=0;column<width;++column) {
            const auto expected=fourier?impulse:column==0?impulse*impulse:0.f;
            require(std::bit_cast<float>(std::uint32_t(frame.bits[row*width+column]))==expected,
                "independent impulse DFT real bins and nonperiodic ACF lags");
        }
    }
}
void verify_tempogram_windows(const Capture& capture) {
    for(const NodeId node:{2,4,5}) {
        std::size_t window=0;
        for(const auto& frame:capture.records) {
            if(frame.node!=node || frame.port!=0)continue;
            tempogram_clock(frame,window);
            if(node==2){
                std::array<float,8> expected{};expected[0]=float(window*2+1)/4.f;expected[4]=float(window*2+2)/4.f;
                exact_values(frame,expected);
            }else verify_tempogram_rows(frame,window);
            ++window;
        }
        require(window==2,"both real Tempogram bindings consume two and only two Windows");
        if(node!=2)for(PortId port=0;port<8;++port)require(port_frames(capture,node,port)==2,"every Tempogram port has exact Window cadence");
    }
}
struct TempogramRoutes {
    std::array<ReadyTaskRouteTrace,6> edges;
    std::size_t count=0;
    static void observe(void* user,const ReadyTaskRouteTrace& edge) noexcept {
        auto& routes=*static_cast<TempogramRoutes*>(user);
        require(routes.count<routes.edges.size(),"one observation for each actual Window and Tempogram input route");
        routes.edges[routes.count++]=edge;
    }
};
void verify_tempogram_routes(const TempogramRoutes& routes,const Capture& capture,std::uint64_t ingress) {
    require(routes.count==6,"exactly two source to Window and four Window to Tempogram routes");
    require(capture.observed_invocation && !capture.publication_context->numeric_publication_invocation(capture.observed_token),
        "a producing invocation is visible only within the original publication callback");
    for(const NodeId method:{4,5}){
        std::array<std::uint64_t,2> invocations{};
        std::size_t count=0;
        for(const auto& edge:routes.edges){
            if(edge.consumer_node!=method)continue;
            require(count<2 && edge.producer_node==2 && edge.producer_port==0 && edge.consumer_port==0 &&
                edge.producer_ticket==capture.observed_invocation && edge.consumer_ticket>edge.producer_ticket && edge.ingress_ticket==ingress,
                "both observed routes come from the invocation that published the two Window snapshots");
            invocations[count++]=edge.consumer_ticket;
        }
        require(count==2 && invocations[0]!=invocations[1],"each Window triggers its own execution of each Tempogram");
    }
}
std::vector<Record> run_tempogram_windows(std::size_t workers) {
    auto settings=profile();settings.music_enabled=true;settings.analysis_frame_node=2;
    Running run(workers,16,8,3,tempogram_window_graph(),2,settings);
    run.capture.minimum_node=2;
    TempogramRoutes routes;
    run.capture.publication_context=run.executor.context();
    run.executor.context()->set_ready_task_route_observer(TempogramRoutes::observe,&routes);
    if(workers) {
        run.workers.paused_node=5;run.workers.paused_sequence=2;
        run.workers.start(workers);
    }
    const std::array<float,4> partial{.25f};
    const auto first=run.submit_at(1,0,1,partial,0);
    require(first.admission==NumericAdmission::Accepted && first.ticket,"accept a partial Window");
    run.drain();
    require(run.capture.records.empty() && run.capture.terminals.size()==1 &&
        run.capture.terminals.front().terminal==NumericTerminal::Succeeded,
        "partial Window has a terminal but no fabricated Tempogram snapshot");
    const std::array<float,12> remainder{.5f,0,0,0,.75f,0,0,0,1.f,0,0,0};
    const auto two_windows=run.submit_at(1,0,2,remainder,4);
    require(two_windows.admission==NumericAdmission::Accepted && two_windows.ticket,"one input completes two real Windows");
    if(workers) {
        pump_until_paused(run);wait_for_acf_while_fourier_is_held(run);
        bounded(run.executor.scheduler_diagnostics());resume(run.workers);
    }
    run.drain();
    verify_tempogram_windows(run.capture);
    verify_tempogram_routes(routes,run.capture,two_windows.ticket);
    run.executor.context()->set_ready_task_route_observer(nullptr);
    require(run.capture.terminals.size()==2 && run.capture.terminals[0].ticket==first.ticket &&
        run.capture.terminals[1].ticket==two_windows.ticket && run.capture.terminals[1].terminal==NumericTerminal::Succeeded &&
        !run.workers.barrier_timeout,"EOF drains each accepted packet exactly once without a successor or a stall");
    reclaimed(run.executor.scheduler_diagnostics());
    return canonical(std::move(run.capture.records));
}
void real_tempograms_publish_independent_windows() {
    const auto serial=run_tempogram_windows(0);
    require(run_tempogram_windows(2)==serial,"actual ACF/Fourier TempogramSequence ports keep exact serial/worker parity");
}
void feed_continuing_src(Running& run) {
    std::uint64_t sequence=0;
    for(const auto origin:{1ll,-137ll})for(std::int64_t packet=0;packet<8;++packet){
        const auto begin=origin+packet*16;
        std::array<float,16> input{};
        for(std::size_t i=0;i<input.size();++i)input[i]=float((begin+std::int64_t(i))%11)/32.f;
        feed(run,1,++sequence,input,begin,packet==0);
        if(sequence==3){
            graph_core::PreparedExecution candidate;prepare(run,candidate);
            require(run.executor.apply(std::move(candidate))==Status::ok,"quiescent compatible Apply preserves continuing SRC state");
        }
    }
}
void continuing_src_modes_preserve_state_across_apply_and_reset() {
    for(const auto mode:{"existing_fir","compact_fir","iir","linear"}){
        std::vector<Record> baseline;
        for(const auto count:{0u,1u,2u,4u}){
            Running run(count,16,8,3,resampler_graph(mode));run.workers.start(count);
            feed_continuing_src(run);
            require(!last_output(run.capture).bits.empty(),"continuing SRC mode produces actual destination samples");
            if(!count)baseline=canonical(run.capture.records);
            else require(canonical(run.capture.records)==baseline,"all builtin SRC modes retain exact state/delay/time/reset serial/1/2/4 parity");
            if(count)reclaimed(run.executor.scheduler_diagnostics());
        }
    }
}
void missing_clock_progress_preserves_provider_admission() {
    for(const auto known:{false,true}){
        std::vector<Record> baseline;
        for(const auto count:{0u,1u,2u,4u}){
            Running run(count,16,8,3,missing_source_graph(known));run.workers.start(count);
            feed(run,1,1,impulse,0);
            auto event=clock_stamp(8,8,900);event.available=false;
            require(run.executor.advance_unavailable_source(1,event,{1,1},run.capture.callbacks())==Status::ok,"local unavailable clock event is accepted separately from provider packets");
            if(count)run.drain();
            const auto last=std::find_if(run.capture.records.rbegin(),run.capture.records.rend(),[](const Record& value){return value.node==3 && value.port==0;});
            require(last!=run.capture.records.rend(),"missing route publishes current typed status instead of stale values");
            if(known)exact_values(*last,std::array<float,5>{});
            else require(!last->available,"unknown clock propagates unavailable rather than invented silence");
            if(known){
                graph_core::PreparedExecution candidate;prepare(run,candidate);
                require(run.executor.apply(std::move(candidate))==Status::ok,"compatible Apply retains the accepted local silence interval");
            }
            feed(run,1,2,impulse,16);
            exact_values(last_output(run.capture),std::array<float,5>{1,1,1,1,1});
            if(known)require(!last_output(run.capture).discontinuity,"provider resumes at the retained local interval without a false discontinuity");
            if(!count)baseline=canonical(run.capture.records);
            else require(canonical(run.capture.records)==baseline,"known zero/unknown unavailable/provider recovery exact serial/1/2/4 parity");
        }
    }
}
void independent_external_clocks_are_not_silently_synchronized() {
    std::vector<Record> baseline;
    const std::array<float,4> left{.25,.25,.25,.25},right{.5,.5,.5,.5},expected{.4375,.4375,.4375,.4375};
    for(const auto count:{0u,1u,2u,4u}){
        Running run(count,16,8,3,mixer_graph(true));run.workers.start(count);
        feed(run,1,1,left,0);feed(run,2,1,right,1000);
        require(run.executor.process_clock(10,clock_stamp(0,4,1),{1,1},run.capture.callbacks())==Status::ok,"explicit Mixer output clock consumes queued independent producers");
        if(count)run.drain();
        exact_values(last_output(run.capture),expected);
        require(last_output(run.capture).sample_begin==0 && last_output(run.capture).clock_domain=="scheduler-pcm",
            "FIFO arrival policy publishes on the explicit output time and clock domain");
        if(!count)baseline=canonical(run.capture.records);
        else require(canonical(run.capture.records)==baseline,"independent-clock arrival policy is invariant under worker budget");
    }
}
void clocked_fifo_requires_one_sample_grid() {
    auto definition=mixer_graph(true);
    auto& lane=definition.nodes[1].outputs[0].contract;
    auto contract=std::get<NumericContract>(lane.view());
    contract.clock.sample_rate=24000;contract.clock.tick_seconds={1,24000};
    lane=own(contract);definition.nodes[2].inputs[1].contract=lane;
    const auto settings=profile();
    const auto invalid=graph_core::validate_processing_graph(definition,{settings.admission,settings.resources},PreparedGraph::numeric_capabilities(settings));
    require(!invalid && invalid.numeric_validation.error==ProcessingError::IncompatiblePorts &&
        invalid.numeric_validation.node==3 && invalid.numeric_validation.port==5,"FIFO still requires explicit resampling between different sample grids");
}
void equal_clock_names_do_not_merge_distinct_network_ports() {
    auto definition=mixer_graph();
    auto second=definition.nodes[1].outputs.front();second.id=1;
    definition.nodes[0].outputs.push_back(std::move(second));
    definition.nodes.erase(definition.nodes.begin()+1);
    definition.edges[1].from=1;definition.edges[1].output_port=1;
    const auto settings=profile();
    const graph_core::NumericRuntimeLimits limits{settings.admission,settings.resources};
    const auto available=PreparedGraph::numeric_capabilities(settings);
    require(bool(graph_core::validate_processing_graph(definition,limits,available)),
        "explicit clocked FIFO accepts equally named independent input ports");
    std::get<MixerProcessingParameters>(definition.nodes[1].parameters).consumption=MixerConsumption::SourceAligned;
    definition.configuration_bindings.clear();
    const auto aligned=graph_core::validate_processing_graph(definition,limits,available);
    require(!aligned && aligned.numeric_validation.error==ProcessingError::IncompatiblePorts &&
        aligned.numeric_validation.node==3 && aligned.numeric_validation.port==5,
        "source-aligned mixer refuses to equate separate NetworkInput port clocks");
}
NumericProcessingGraph alias_history_graph() {
    auto result=history_graph();
    std::erase_if(result.nodes,[](const ConfiguredProcessingNode& node){return node.id>=3 && node.id<=5;});
    result.edges={{1,2,0,0},{2,6,0,0}};
    auto stride=history_stride(result.nodes.back(),7,false);
    auto reader=history_stride(stride,8,true);
    auto downstream=projection(reader,4096);downstream.id=9;
    result.nodes.push_back(std::move(stride));result.nodes.push_back(std::move(reader));result.nodes.push_back(std::move(downstream));
    result.edges.push_back({6,7,0,0});result.edges.push_back({7,8,0,0});result.edges.push_back({8,9,0,0});
    return result;
}
void forwarded_history_pins_original_writer_only_until_capture() {
    Running run(4,16,8,3,alias_history_graph());
    run.workers.start(4);
    const std::array<float,8> zero{};feed(run,1,1,zero,0);
    run.capture.minimum_node=2;run.capture.alias_owner=6;run.capture.alias_node=7;run.capture.alias_sequence=2;
    {std::lock_guard lock(run.workers.mutex);run.workers.paused_node=8;run.workers.second_paused_node=9;}
    require(run.submit(2,impulse).admission==NumericAdmission::Accepted,"accept original History ring publication");
    pump_until_paused(run);
    require(run.capture.alias_identity_seen,"FrameStride actually forwards original ring storage");
    const std::array<float,8> replacement{.5,.5,.5,.5,.5,.5,.5,.5};
    require(run.submit_at(1,0,3,replacement,16).admission==NumericAdmission::Accepted,"accept next producer while aliased consumer is held");
    wait_output(run,2,3);wait_single_held(run);
    {std::lock_guard lock(run.workers.mutex);require(!finished_packet(run.workers,6,3),"original History writer stays blocked while forwarded alias is unread");}
    require(!observed(run.capture,6,3) && run.executor.scheduler_diagnostics().pinned_history>0,"forwarder retains original writer credit continuously across parent acknowledgement");
    resume(run.workers);wait_second_pause(run);
    wait_output(run,6,3);
    require(run.capture.terminals.size()==1,"History writer progresses before unrelated downstream heavy task/root terminal completes");
    const auto first=std::find_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& record){return record.node==8 && !record.port && record.causal_sequence==2 && record.available;});
    require(first!=run.capture.records.end() && first->shape[1]==8 && first->bits.size()>=8 && !first->ring_capacity,"explicit materializer captures an owning dense History snapshot");
    for(std::size_t i=0;i<first->bits.size();++i){
        const auto expected=i+8==first->bits.size()?1.f:0.f;
        require(first->bits[i]==std::bit_cast<std::uint32_t>(expected),"forwarded alias is captured before next History writer changes its payload");
    }
    resume_second(run.workers);run.drain();
    require(run.capture.terminals.size()==3 && !run.workers.barrier_timeout,"alias/direct-reader/downstream schedules finish without over-retaining whole ancestry");
    const auto projected=std::find_if(run.capture.records.begin(),run.capture.records.end(),[](const Record& record){return record.node==9 && !record.port && record.causal_sequence==2 && record.available;});
    require(projected!=run.capture.records.end() && projected->shape[1]==4096 && projected->bits.size()>=4096,"downstream heavy operation consumes the captured original snapshot");
    for(std::size_t i=0;i<projected->bits.size();++i)require(projected->bits[i]==std::bit_cast<std::uint32_t>(i+4096>=projected->bits.size()?1.f:0.f),"owned snapshot survives next History write while heavy operation is held");
    const auto diagnostics=run.executor.scheduler_diagnostics();reclaimed(diagnostics);
    std::printf("GRAPH_ALIAS_PIN writer=6 forwarder=7 explicit_copy=8 held_heavy=9 shared_history_storage=%u writer_sequence3_before_heavy_ack=1 final_terminals=%zu peak_pins=%zu pin_capacity=%zu\n",
        unsigned(run.capture.alias_identity_seen),run.capture.terminals.size(),diagnostics.peak_pinned_history,diagnostics.pinned_history_capacity);
}
}
namespace {
void scheduler_credit_scenarios() {
    credit_refusal_is_not_replayed();completion_credit_pressure_progresses_without_a_new_packet();
    independent_fft_recipient_progresses_while_first_waits();
    final_workspace_reservation_policy();staged_workspace_waiters_replay_once();
    retry_facade_rejects_unbound_context_without_mutation();retry_facade_describes_held_source_results();
    source_receipts_have_their_own_budget(2);source_receipts_have_their_own_budget(3);
    ready_result_records_saturate_then_reclaim();
    owned_switch_output_does_not_pin_upstream_fft_results();
    held_publication_pressure_is_bounded_and_recovers();resource_admission_failure_preserves_live_graph();
    forwarded_history_pins_original_writer_only_until_capture();
}
}
int main(int argc,char** argv) {
    const std::string_view selected=argc==3 && std::string_view(argv[1])=="--case"?argv[2]:"all";
    if(selected=="all" || selected=="g1"){
        exact_parallel_results();actual_two_branch_dispatch();natural_heavy_overlap_probe();
    }
    if(selected=="all" || selected=="g2"){
        independent_invocations_commit_reverse_finish_in_order(false);independent_invocations_commit_reverse_finish_in_order(true);
        genuine_no_result_stride_releases_causal_frontier();
        real_tempograms_publish_independent_windows();
    }
    if(selected=="all" || selected=="g3"){
        held_diamond_preserves_serial_event_order();both_complex_planes_precede_the_next_window();
    }
    if(selected=="all" || selected=="g4"){
        partial_windows_and_malformed_packet();linear_resampler_has_independent_grid_oracle();
        mixer_clock_and_known_zero_have_small_oracles();retried_clock_does_not_drop_samples();offline_eof_without_successor_releases_every_accepted_packet();
        continuing_src_modes_preserve_state_across_apply_and_reset();
        missing_clock_progress_preserves_provider_admission();independent_external_clocks_are_not_silently_synchronized();
        clocked_fifo_requires_one_sample_grid();
        equal_clock_names_do_not_merge_distinct_network_ports();
    }
    if(selected=="all" || selected=="g5"){
        scheduler_credit_scenarios();
    }
    if(selected=="all" || selected=="g6"){
        apply_cancel_and_quiescent_queries();running_writer_read_barrier();compatible_apply_requires_current_state_refresh();
        released_candidate_keeps_cold_job_owned_but_cannot_register();retired_generation_admission_reclaims_after_last_owner();
        ordinary_release_keeps_budget_until_payload_destruction();
        persist_observes_committed_graph_while_actual_worker_runs();abandoned_history_query_releases_future_writer();
    }
    if(selected=="all" || selected=="g7"){
        repeated_pool_reuse_and_wakeup();running_cancel_resets_continuing_state_before_ack();
        queued_cancellation_and_input_ownership_do_not_leave_a_hole();owner_teardown_preserves_running_worker_lifetime();
    }
    require(selected=="all" || (selected.size()==2 && selected[0]=='g' && selected[1]>='1' && selected[1]<='7'),"registered graph scheduler scenario selected");
    std::printf("graph scheduler %.*s PASS\n",int(selected.size()),selected.data());
}
