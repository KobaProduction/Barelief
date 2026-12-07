#include "../support/numeric_transport_fixture.h"
#include <control/numeric_desktop_host.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <set>
#include "cold_preparation_fixture.h"
#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include "../support/synthetic_capture.h"
#include <QEventLoop>
#include <QJsonDocument>
#include <QTimer>
#include <pipeline/test_signal.h>
#include <string_view>

using namespace transport_fixture;

static EngineCommand workers(unsigned count) {
    auto request=command(EngineCommand::ConfigureComputeWorkers);
    request.compute_workers=count;return request;
}
static void local_compute_budget() {
    NumericDesktopHost host;
    require(host.snapshot().compute_workers==4,"default four computing workers excludes coordinator");
    Replies replies(host);const auto graph=transport_fixture::graph("compute-budget");
    replies.accepted(apply(graph));
    FrameProbe probe(*host.local_engine(),sink(graph));
    for(const auto count:{1u,2u,4u,16u}){
        replies.accepted(workers(count));
        require(host.snapshot().compute_workers==count,"worker budget committed snapshot");
        feed(host,1,count,count+100);
        require(wait([&]{return probe.equals(count+100);}),"all worker budgets publish committed data");
    }
    const auto before=host.snapshot();
    for(const auto count:{0u,17u}){
        const auto reply=replies.submit(workers(count));
        require(!reply.accepted && reply.snapshot.compute_workers==before.compute_workers,"invalid budget rejected atomically");
    }
}
struct WorkerStartupFault {
    std::atomic_bool fail_restore=false;
    std::atomic_uint replacement_calls=0,restoration_calls=0;
    bool setup(unsigned index,unsigned budget) noexcept {
        if(budget==3){++replacement_calls;return index!=1;}
        if(budget==2){++restoration_calls;return !fail_restore || index!=1;}
        return true;
    }
};
static void require_pool_state(const EngineReply& reply,unsigned count,State analyzer,bool accepted) {
    const auto status=reply.snapshot.statuses.value(QStringLiteral("analyzer"));
    require(reply.accepted==accepted && reply.snapshot.compute_workers==count && status.state==analyzer,
        "worker command reports the effective pool and analyzer state");
    require(accepted?reply.error.isEmpty():!reply.error.isEmpty(),"worker command reports an explicit startup failure");
    if(analyzer==State::Failed)require(!status.error.isEmpty(),"unavailable pool reports the startup failure in the retained graph state");
}
static void admitted_packet_survives_pool_change(NumericEngine& engine,FrameProbe& probe,std::uint64_t expected) {
    const auto settled=engine.scheduler_diagnostics();
    require(settled.value("accepted")==settled.value("terminal") && settled.value("active_ingress").toString()==QStringLiteral("0"),
        "reconfiguration accounts for all already accepted packets before replacing the pool");
    require(wait([&]{return probe.equals(expected);}),"already accepted packet reaches its original sink after pool transition");
}
static void compute_worker_start_failure_recovers() {
    WorkerStartupFault fault;
    NumericEngine engine({},nullptr,{},4*1024*1024,2,{},[&](unsigned index,unsigned budget){return fault.setup(index,budget);});
    Replies replies(engine);const auto graph=transport_fixture::graph("worker-start-recovery");
    replies.accepted(apply(graph));FrameProbe probe(engine,sink(graph));
    feed(engine,1,1,11);
    require_pool_state(replies.submit(workers(3)),2,State::Running,false);
    require(fault.replacement_calls==3 && fault.restoration_calls==4,"new pool failed after real worker setup and restored all original workers");
    admitted_packet_survives_pool_change(engine,probe,11);
    fault.fail_restore=true;
    feed(engine,1,2,22);
    const auto failed=replies.submit(workers(3));
    require_pool_state(failed,0,State::Failed,false);
    require(fault.replacement_calls==6 && fault.restoration_calls==6 && failed.error.contains(QStringLiteral("could not be restored")),
        "both partial startups are joined and the previous budget is not reported active");
    admitted_packet_survives_pool_change(engine,probe,22);
    const auto snapshot=replies.submit(command(EngineCommand::Snapshot));
    require_pool_state(snapshot,0,State::Failed,true);
    require(snapshot.snapshot.processing && snapshot.snapshot.processing.id()==graph.graph_id &&
        snapshot.snapshot.graph_revision==failed.snapshot.graph_revision,"unavailable pool leaves the graph and owner command queue recoverable");
    const auto c=contract();const PlaneLayout plane{0,{8,0}};const std::uint64_t sample=33;
    const DataFrameView pending{feed_stamp(snapshot.snapshot,3),NumericView{&c,std::as_bytes(std::span(&sample,1)),{&plane,1},{1,1}}};
    const auto before=engine.scheduler_diagnostics();
    require(desktop_frame_fixture::feed(engine,0,pending)==Status::would_block && engine.scheduler_diagnostics().value("accepted")==before.value("accepted"),
        "a stopped worker pool cannot accept a packet it has no capacity to finish");
    require_pool_state(replies.submit(workers(4)),4,State::Running,true);
    require(desktop_frame_fixture::feed(engine,0,pending)==Status::ok && wait([&]{return probe.equals(33);}),
        "future configuration reopens admission and the same pending caller packet commits");
}
struct BudgetFrameDiagnostic {
    unsigned status=0;
    bool has_frame=false,available=false,value_known=false;
    std::uint64_t value=0,source_sequence=0,revision=0;
};
static BudgetFrameDiagnostic budget_frame_diagnostic(const DeliveredNumericFrame& frame) {
    BudgetFrameDiagnostic result;result.status=unsigned(frame.status);result.has_frame=bool(frame.frame);
    if(!result.has_frame)return result;
    const auto& stamp=frame.frame.stamp();result.available=stamp.available;
    result.source_sequence=stamp.source_sequence;result.revision=stamp.graph_revision;
    if(frame.status!=Status::ok || !result.available)return result;
    const auto borrowed=pipeline::frame_view(frame.frame);
    const auto* numeric=std::get_if<NumericView>(&borrowed.payload);
    if(!numeric || !numeric->contract || numeric->contract->dtype!=DType::UInt64 || validate_view(borrowed,sdk_frame_limits())!=Status::ok)return result;
    result.value_known=load_element(*numeric,{0,0,0},result.value)==Status::ok;
    return result;
}
struct BudgetCallbackDiagnostic {
    BudgetFrameDiagnostic frame;
    quint64 request_before=0,request_after=0;
};
struct BudgetTraceDiagnostic {
    bool enabled=std::getenv("BARELIEF_SYNC57_DIAGNOSTIC")!=nullptr;
    std::array<BudgetCallbackDiagnostic,4> events{};
    std::size_t total=0;
    std::size_t begin(const DeliveredNumericFrame& frame,quint64 request) {
        if(!enabled)return events.size();
        const auto index=total++;
        if(index<events.size()){events[index].frame=budget_frame_diagnostic(frame);events[index].request_before=request;}
        return index;
    }
    void end(std::size_t index,quint64 request) {
        if(enabled && index<events.size())events[index].request_after=request;
    }
};
struct BudgetProbeDiagnostic {BudgetFrameDiagnostic frame;std::size_t count=0;};
static BudgetProbeDiagnostic budget_probe_diagnostic(const FrameProbe& probe) {
    const auto frame=probe.latest();return {budget_frame_diagnostic(frame),probe.count()};
}
static void print_budget_frame(const char* label,const BudgetFrameDiagnostic& frame,std::size_t count) {
    std::fprintf(stderr,"SYNC57 worker %s count=%zu status=%u has_frame=%u available=%u value_known=%u value=%llu source_sequence=%llu revision=%llu\n",
        label,count,frame.status,unsigned(frame.has_frame),unsigned(frame.available),unsigned(frame.value_known),
        static_cast<unsigned long long>(frame.value),static_cast<unsigned long long>(frame.source_sequence),static_cast<unsigned long long>(frame.revision));
}
static void print_budget_diagnostic(const BudgetTraceDiagnostic& trace,const std::array<BudgetProbeDiagnostic,3>& probes,const EngineReply& reply,bool oracle) {
    if(!trace.enabled)return;
    const auto analyzer=reply.snapshot.statuses.value(QStringLiteral("analyzer"));
    std::fprintf(stderr,"SYNC57 worker reply accepted=%u error=%s state=%u budget=%u revision=%llu original_oracle=%u callbacks=%zu overflow=%u\n",
        unsigned(reply.accepted),qPrintable(reply.error),unsigned(analyzer.state),reply.snapshot.compute_workers,
        static_cast<unsigned long long>(reply.snapshot.graph_revision),unsigned(oracle),trace.total,unsigned(trace.total>trace.events.size()));
    constexpr std::array labels{"before_feed","after_feed","after_reply"};
    for(std::size_t i=0;i<probes.size();++i)print_budget_frame(labels[i],probes[i].frame,probes[i].count);
    for(std::size_t i=0;i<std::min(trace.total,trace.events.size());++i){
        print_budget_frame("callback",trace.events[i].frame,i);
        std::fprintf(stderr,"SYNC57 worker callback_order=%zu request_before=%llu request_after=%llu\n",i,
            static_cast<unsigned long long>(trace.events[i].request_before),static_cast<unsigned long long>(trace.events[i].request_after));
    }
    std::fflush(stderr);
}
static void reentrant_command_and_delivery() {
    NumericDesktopHost host;Replies replies(host);const auto graph=transport_fixture::graph("reentrant-budget");
    replies.accepted(apply(graph));
    FrameProbe probe(*host.local_engine(),sink(graph));
    require(host.subscribe_numeric_frames({sink(graph)}),"reentrant preview subscription");
    BudgetTraceDiagnostic trace;std::array<BudgetProbeDiagnostic,3> probes{};
    quint64 reentrant=0;
    host.set_numeric_frame_handler([&](auto frame){
        const auto index=trace.begin(frame,reentrant);
        if(!reentrant && frame.frame && frame.status==Status::ok && frame.frame.stamp().available)reentrant=host.submit(workers(2));
        trace.end(index,reentrant);
    });
    if(trace.enabled)probes[0]=budget_probe_diagnostic(probe);
    feed(host,1,1,42);
    if(trace.enabled)probes[1]=budget_probe_diagnostic(probe);
    require(wait([&]{
        if(!reentrant || !replies.values.contains(reentrant))return false;
        return !replies.values.at(reentrant).accepted || probe.available();
    }),"delivery callback command and owning tap completed without recursion or deadlock");
    const bool original_oracle=replies.values.at(reentrant).accepted && probe.equals(42);
    if(trace.enabled)probes[2]=budget_probe_diagnostic(probe);
    print_budget_diagnostic(trace,probes,replies.values.at(reentrant),original_oracle);
    require(original_oracle,"reentrant budget preserved committed output");
    host.set_numeric_frame_handler({});
}
static domain::NumericProcessingGraph cold_graph() {
    auto graph=transport_fixture::graph("cold-owner-responsive");auto c=contract();c.dtype=DType::Float32;c.representation.alignment=4;
    domain::OwnedProcessingContract owned;
    require(domain::own_processing_contract(c,sdk_frame_limits(),16384,owned)==Status::ok,"cold scalar contract");
    graph.nodes[0].outputs[0].contract=owned;
    const domain::ProcessingAdmissionLimits limits{16,32,8,16,16384,65536,sdk_frame_limits()};
    domain::ConfiguredProcessingNode absolute;domain::NodeFactorySettings settings;
    require(bool(domain::make_processing_node("AbsoluteValue",2,limits,absolute,settings)),"cold registered numerical operation");
    require(bool(domain::configure_processing_input(absolute,c,limits)),"cold explicit source shape");
    graph.nodes[1].inputs[0].contract=absolute.outputs[0].contract;
    graph.nodes.push_back(std::move(absolute));graph.edges={{0,2,0,0},{2,1,0,0}};return graph;
}
static void cold_preparation_does_not_hold_coordinator() {
    auto gate=std::make_shared<cold_fixture::Gate>();
    NumericEngine engine({},nullptr,[gate](auto profile){
        require(bool(profile.operation_factory),"desktop numerical factory");
        profile.operation_factory=std::make_shared<cold_fixture::Factory>(profile.operation_factory,gate);return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);
    const auto preparation=engine.submit(apply(cold_graph()));
    require(wait([&]{return gate->entered.load();}),"cold numerical preparation entered");
    const auto snapshot=replies.submit(command(EngineCommand::Snapshot));
    require(snapshot.accepted && !gate->timed_out && !replies.values.contains(preparation),"coordinator services snapshot while cold kernel is held");
    require(gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()),"cold kernel runs outside coordinator");
    gate->release();
    require(wait([&]{return replies.values.contains(preparation);}) && replies.values.at(preparation).accepted,"cold result registers and applies exactly once");
}
static domain::NumericProcessingGraph live_graph(std::string_view source_kind="TestSignal") {
    const domain::ProcessingAdmissionLimits limits{16,32,8,16,16384,65536,sdk_frame_limits()};
    domain::NodeFactorySettings settings;settings.packet_samples=64;settings.fft_size=64;
    domain::ConfiguredProcessingNode source,absolute,output;output.id=1;output.kind="NetworkOutput";
    require(bool(domain::make_processing_node(source_kind,0,limits,source,settings)),"live bounded PCM source");
    require(bool(domain::make_processing_node("AbsoluteValue",2,limits,absolute,settings)),"live scalar arithmetic kernel");
    require(bool(domain::configure_processing_input(absolute,source.outputs[0].contract.view(),limits)),"live declared PCM contract");
    output.inputs.push_back({0,domain::PortDirection::Input,absolute.outputs[0].contract});
    domain::NumericProcessingGraph graph;graph.graph_id="live-overload";graph.nodes={source,absolute,output};graph.edges={{0,2,0,0},{2,1,0,0}};return graph;
}
static void prepared_contexts_retire_on_cold_thread() {
    for(const auto action:{EngineCommand::ApplyPrepared,EngineCommand::ReleasePrepared}){
        auto gate=std::make_shared<cold_fixture::Gate>();gate->release();
        auto retirement=std::make_shared<cold_fixture::Retirement>();cold_fixture::Release release{retirement->gate};
        NumericEngine engine({},nullptr,[gate,retirement](auto profile){
            profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate,retirement);return profile;
        });
        Replies replies(engine);replies.accepted(apply(cold_graph()));
        auto prepare=apply(cold_graph());prepare.kind=EngineCommand::PrepareGraph;
        const auto prepared=replies.submit(std::move(prepare));require(prepared.accepted,"retirement candidate prepared");
        retirement->armed=true;
        auto request=command(action);request.prepared_token=prepared.prepared_token;request.prepared_epoch=prepared.snapshot.epoch;
        replies.accepted(std::move(request));
        require(wait([&]{return retirement->gate->entered.load();}),"large retired context reaches cold destructor");
        require(replies.submit(command(EngineCommand::Snapshot)).accepted,"coordinator responds during held context destructor");
        require(retirement->gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()) && !retirement->gate->timed_out,"Apply/Release teardown occurs outside coordinator");
        retirement->gate->release();
    }
}
static void shutdown_retires_working_context_on_cold_thread() {
    auto gate=std::make_shared<cold_fixture::Gate>();gate->release();
    auto retirement=std::make_shared<cold_fixture::Retirement>();retirement->gate->release();
    {
        NumericEngine engine({},nullptr,[gate,retirement](auto profile){
            profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate,retirement);return profile;
        });
        Replies replies(engine);replies.accepted(apply(cold_graph()));retirement->armed=true;
    }
    require(retirement->gate->entered && retirement->gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()),"shutdown final working context destructor runs on joined cold thread");
}
static void verify_refreshed_arithmetic_route(NumericEngine& engine,const domain::NumericProcessingGraph& replacement,DataFrameView recovery) {
    FrameProbe output(engine,{replacement.graph_id,3,PortDirection::Input,0});
    recovery.stamp=feed_stamp(engine.snapshot(),2);
    require(desktop_frame_fixture::feed(engine,0,recovery)==Status::ok && wait([&]{return output.available();}),"refreshed candidate keeps the real arithmetic route working");
    float actual=0;
    const auto view=std::get<NumericView>(pipeline::frame_view(output.latest().frame).payload);
    require(load_element(view,{0,0,0},actual)==Status::ok && actual==3,"candidate state and output survive bounded credit retry");
}
static void cold_refresh_retries_after_retirement_credit_ack() {
    auto gate=std::make_shared<cold_fixture::Gate>();gate->release();
    auto retirement=std::make_shared<cold_fixture::Retirement>();cold_fixture::Release release{retirement->gate};
    NumericEngine engine({},nullptr,[gate,retirement](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate,retirement);return profile;
    });
    Replies replies(engine);const auto graph=cold_graph();replies.accepted(apply(graph));
    auto original_graph=graph;original_graph.nodes[2].id=4;original_graph.edges={{0,4,0,0},{4,1,0,0}};
    auto prepare=apply(original_graph);prepare.kind=EngineCommand::PrepareGraph;
    const auto original=replies.submit(prepare);
    require(original.accepted,"first prepared owner reserves retirement credit");
    retirement->target_generation=retirement->created.load();retirement->armed=true;
    auto replacement=graph;replacement.nodes[1].id=3;replacement.edges={{0,2,0,0},{2,3,0,0}};
    auto prepare_replacement=apply(replacement);prepare_replacement.kind=EngineCommand::PrepareGraph;
    const auto candidate=replies.submit(prepare_replacement);
    if(!candidate.accepted)std::fprintf(stderr,"replacement prepare rejected: %s\n",qPrintable(candidate.error));
    require(candidate.accepted,"replacement prepared owner reserves second credit before prior retirement");
    require(wait([&]{return retirement->gate->entered.load();}),"prior prepared context holds cold retirement credit");
    auto old=command(EngineCommand::ReleasePrepared);old.prepared_token=original.prepared_token;old.prepared_epoch=original.snapshot.epoch;
    require(candidate.prepared_token!=original.prepared_token && !replies.submit(old).accepted,"replacement invalidates the prior public token");
    const float sample=-3;const PlaneLayout plane{0,{4,0}};
    const auto c=std::get<NumericContract>(graph.nodes[0].outputs[0].contract.view());
    const DataFrameView frame{feed_stamp(engine.snapshot(),1),NumericView{&c,std::as_bytes(std::span(&sample,1)),std::span(&plane,1),{1,1}}};
    require(desktop_frame_fixture::feed(engine,0,frame)==Status::ok,"working state advances after candidate preparation");
    require(wait([&]{return engine.scheduler_diagnostics().value("active_tasks").toString().toULongLong()==0;}),"accepted arithmetic reaches committed state before Apply");
    auto request=command(EngineCommand::ApplyPrepared);request.prepared_token=candidate.prepared_token;request.prepared_epoch=candidate.snapshot.epoch;
    const auto id=engine.submit(request);settle(20);
    require(id && !replies.values.contains(id),"stale Apply retains original command while both credits are owned");
    require(replies.submit(command(EngineCommand::Snapshot)).accepted,"credit wait leaves coordinator responsive");
    retirement->gate->release();
    require(wait([&]{return replies.values.contains(id);}) && replies.values.at(id).accepted,"destructor ack retries the same Apply rather than stranding its command");
    require(engine.snapshot().graph_revision==candidate.snapshot.graph_revision+1 && !retirement->gate->timed_out,"successful refreshed Apply advances exactly one revision");
    verify_refreshed_arithmetic_route(engine,replacement,frame);
}
static void late_cold_result_retires_during_shutdown() {
    auto gate=std::make_shared<cold_fixture::Gate>();cold_fixture::Release release{gate};
    auto process_gate=std::make_shared<cold_fixture::Gate>();process_gate->release();
    auto retirement=std::make_shared<cold_fixture::Retirement>();retirement->gate->release();
    auto engine=std::make_unique<NumericEngine>(AudioSourceFactory{},nullptr,[gate,process_gate,retirement](auto profile){
        auto tracked=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,process_gate,retirement);
        profile.operation_factory=std::make_shared<cold_fixture::Factory>(std::move(tracked),gate);return profile;
    });
    require(engine->submit(apply(cold_graph()))!=0,"late cold request admitted");
    require(wait([&]{return gate->entered.load();}),"late cold preparation is running");
    retirement->armed=true;gate->release();engine.reset();
    require(retirement->gate->entered && retirement->gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()),"late unregistered candidate is destroyed on joined cold thread");
}
static void failed_cold_preparation_preserves_working_graph() {
    auto gate=std::make_shared<cold_fixture::Gate>();gate->release();
    auto retirement=std::make_shared<cold_fixture::Retirement>();retirement->gate->release();retirement->armed=true;
    NumericEngine engine({},nullptr,[gate,retirement](auto profile){
        auto tracked=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate,retirement);
        profile.operation_factory=std::make_shared<cold_fixture::Factory>(std::move(tracked),gate,true);return profile;
    });
    Replies replies(engine);replies.accepted(apply(transport_fixture::graph("retirement-failure-base")));
    const auto before=engine.snapshot().graph_revision;
    require(!replies.submit(apply(cold_graph())).accepted && engine.snapshot().graph_revision==before,"failed cold candidate leaves working revision unchanged");
    require(retirement->gate->entered && retirement->gate->thread!=reinterpret_cast<quintptr>(QThread::currentThreadId()),"failed operation cleanup executes on cold thread");
}
static std::uint64_t counter(const QJsonObject& object,const char* field) {return object.value(field).toString().toULongLong();}
static QJsonObject capture_queue(const NumericEngine& engine) {
    const auto queues=engine.snapshot().diagnostics.value("pcm_packet_queues").toArray();
    return queues.isEmpty()?QJsonObject{}:queues.first().toObject();
}
static std::uint64_t dropped(const NumericEngine& engine) {return counter(capture_queue(engine),"dropped_samples");}
static void failed_device_retries_the_same_fallback_interval() {
    auto gate=std::make_shared<cold_fixture::Gate>();
    NumericEngine engine(test_fixture::startup_capture_factory(true),nullptr,[gate](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate);return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);const auto graph=live_graph("AudioSource");
    std::uint64_t observed=0,sequence=0;std::int64_t next=0;bool incorrect=false;
    const auto tap=engine.subscribe_numeric_tap({{graph.graph_id,0,PortDirection::Output,0}},[&](const auto& frame){
        if(!frame.frame || frame.status!=Status::ok)return;
        const auto stamp=frame.frame.stamp();
        incorrect|=stamp.sample_begin!=next || stamp.sample_count!=64 || stamp.source_sequence!=sequence+1 || stamp.discontinuity!=(!observed);
        float sample=1;const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
        incorrect|=load_element(view,{0,0,0},sample)!=Status::ok || sample!=0;
        next=stamp.sample_begin+std::int64_t(stamp.sample_count);sequence=stamp.source_sequence;++observed;
    },{});
    require(tap!=0,"failed capture fallback observation");replies.accepted(apply(graph));
    require(wait([&]{return gate->entered.load() && counter(engine.scheduler_diagnostics(),"not_accepted")>0;}),
        "held worker forces retryable pressure on the failed-device fallback");
    require(counter(engine.scheduler_diagnostics(),"dropped_packets")==0 && dropped(engine)==0,
        "synthetic pressure records no physical capture loss");
    gate->release();require(wait([&]{return observed>=8;}),"fallback recovers through the original interval");
    require(!incorrect && !gate->timed_out && counter(engine.scheduler_diagnostics(),"dropped_packets")==0,
        "fallback preserves every interval and sequence with only its initial boundary");
    engine.unsubscribe_numeric_tap(tap);
}
static void generated_test_signal_retries_under_pressure() {
    auto gate=std::make_shared<cold_fixture::Gate>();
    NumericEngine engine([](auto kind){
        require(kind==AudioSourceKind::TestSignal,"configured TestSignal uses its own generator");return make_test_signal_source();
    },nullptr,[gate](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate);return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);const auto graph=live_graph();
    std::uint64_t observed=0,sequence=0;std::int64_t next=0;bool incorrect=false,nonzero=false;
    const auto tap=engine.subscribe_numeric_tap({{graph.graph_id,0,PortDirection::Output,0}},[&](const auto& frame){
        if(!frame.frame || frame.status!=Status::ok)return;
        const auto stamp=frame.frame.stamp();
        incorrect|=stamp.sample_begin!=next || !stamp.sample_count || stamp.source_sequence!=sequence+1 || stamp.discontinuity!=(!observed);
        const auto view=std::get<NumericView>(pipeline::frame_view(frame.frame).payload);
        float sample=0;incorrect|=load_element(view,{0,0,0},sample)!=Status::ok;nonzero|=sample!=0;
        next=stamp.sample_begin+std::int64_t(stamp.sample_count);sequence=stamp.source_sequence;++observed;
    },{});
    require(tap!=0,"observe generated TestSignal source");replies.accepted(apply(graph));
    require(wait([&]{return gate->entered.load() && counter(engine.scheduler_diagnostics(),"not_accepted")>0;}),
        "held computation forces real generated PCM admission pressure");
    require(counter(engine.scheduler_diagnostics(),"dropped_packets")==0,"generated PCM does not use the physical drop policy");
    gate->release();require(wait([&]{return observed>=10;}),"real TestSignal commits at least ten output frames after pressure");
    require(!incorrect && !gate->timed_out && nonzero && counter(engine.scheduler_diagnostics(),"dropped_packets")==0,
        "retry preserves the same nonzero generated PCM interval, sequence and single initial boundary");
    engine.unsubscribe_numeric_tap(tap);
}
struct GeneratedCutoverTrace {
    std::array<FrameStamp,64> inputs{};
    std::size_t count=0;
    static void observe(void* opaque,const dataflow_runtime::NumericExecutionSample& sample) noexcept {
        auto& trace=*static_cast<GeneratedCutoverTrace*>(opaque);
        if(sample.node!=2 || sample.analysis_frame || !sample.stamp.available || trace.count==trace.inputs.size())return;
        auto stamp=sample.stamp;stamp.stream_id={};trace.inputs[trace.count++]=stamp;
    }
    std::span<const FrameStamp> stamps() const {return std::span(inputs).first(count);}
};
static void verify_cutover_trace(const GeneratedCutoverTrace& trace,std::uint64_t head,const EngineSnapshot& before,const EngineSnapshot& after) {
    const auto stamps=trace.stamps();
    const auto first=std::find_if(stamps.begin(),stamps.end(),[head](const auto& stamp){return stamp.source_sequence==head;});
    require(first!=stamps.end() && first!=stamps.begin() && std::next(first)!=stamps.end(),"worker trace includes the retained head and its neighbors");
    const auto& prior=*std::prev(first);const auto& retained=*first;const auto& next=*std::next(first);
    require(prior.source_sequence+1==head && next.source_sequence==head+1,"each accepted generated interval is processed once in sequence");
    require(prior.sample_count && retained.sample_count && next.sample_count &&
        prior.sample_begin+std::int64_t(prior.sample_count)==retained.sample_begin && retained.sample_begin+std::int64_t(retained.sample_count)==next.sample_begin,
        "cutover preserves the retained PCM interval and its adjacent samples");
    require(prior.epoch==before.epoch && prior.graph_revision==before.graph_revision &&
        retained.epoch==after.epoch && retained.graph_revision==after.graph_revision && next.epoch==after.epoch && next.graph_revision==after.graph_revision,
        "actual worker input switches to the active delivery identity on the retained head");
    require(prior.producer_epoch==retained.producer_epoch && retained.producer_epoch==next.producer_epoch &&
        prior.generation==retained.generation && retained.generation==next.generation && !retained.discontinuity && !next.discontinuity,
        "compatible Apply preserves the generator incarnation and does not invent a gap");
    require(std::count_if(stamps.begin(),stamps.end(),[head](const auto& stamp){return stamp.source_sequence==head;})==1,
        "the retained head is never replayed after acceptance");
}
static void generated_head_crosses_compatible_apply() {
    auto gate=std::make_shared<cold_fixture::Gate>();GeneratedCutoverTrace trace;
    NumericEngine engine([](auto){return make_test_signal_source();},nullptr,[&](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate);
        profile.execution_sample=GeneratedCutoverTrace::observe;profile.execution_sample_user=&trace;return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);const auto graph=live_graph();
    replies.accepted(apply(graph));const auto before=engine.snapshot();
    require(wait([&]{return gate->entered.load() && counter(engine.scheduler_diagnostics(),"not_accepted")>0;}),
        "actual TestSignal has an unaccepted head while the compute participant is held");
    const auto request=engine.submit(apply(graph));
    require(request && replies.submit(command(EngineCommand::Snapshot)).accepted && !replies.values.contains(request),
        "compatible cutover fences admission before the held worker returns");
    const auto head=counter(engine.scheduler_diagnostics(),"accepted")+1;
    gate->release();
    require(wait([&]{return replies.values.contains(request);}) && replies.values.at(request).accepted,"compatible Apply commits");
    const auto after=engine.snapshot();require(after.graph_revision==before.graph_revision+1,"working delivery revision advances once");
    require(wait([&]{return std::ranges::any_of(trace.stamps(),[head](const auto& stamp){return stamp.source_sequence==head+1;});}),
        "original retained TestSignal head and the next packet reach actual worker processing");
    verify_cutover_trace(trace,head,before,after);
    const auto diagnostics=engine.scheduler_diagnostics();
    require(!gate->timed_out && !counter(diagnostics,"dropped_packets") && !counter(diagnostics,"stale"),
        "generated head survives cutover without a stale terminal or capture drop");
}
class ControlledPhysicalCapture final:public IAudioSource {
    AudioSourceKind kind_;
    bool automatic_=true,running_=false;
    QTimer timer_;
    AudioFrame block_;
    AudioHandler audio_;
    StatusHandler status_;
    void deliver() {
        if(!audio_)return;
        block_.timestamp_ns=std::int64_t(block_.sample_position*1000000000/block_.sample_rate);
        block_.discontinuity=block_.sequence++==0;
        audio_(block_);block_.sample_position+=block_.frame_count;
    }
public:
    explicit ControlledPhysicalCapture(AudioSourceKind kind,bool automatic=true):kind_(kind),automatic_(automatic) {
        block_.sample_rate=48000;block_.channel_count=1;block_.frame_count=128;block_.generation=1;
        block_.samples.assign(block_.frame_count,.25f);
        timer_.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer_,&QTimer::timeout,&timer_,[this]{deliver();});
    }
    void start() override {running_=true;if(automatic_)resume();if(status_)status_(true,{});}
    void stop() override {timer_.stop();running_=false;}
    void resume() {timer_.start(3);running_=true;}
    std::uint64_t produced() const {return block_.sample_position;}
    bool is_running() const override {return running_;}
    void send(std::uint64_t begin,std::size_t count,float value,bool discontinuity) {
        AudioFrame frame=block_;frame.sequence=++block_.sequence;frame.sample_position=begin;frame.frame_count=count;
        frame.timestamp_ns=std::int64_t(begin*1000000000/frame.sample_rate);frame.discontinuity=discontinuity;
        frame.samples.assign(count,value);audio_(frame);
    }
    AudioSourceKind source() const override {return kind_;}
    void set_audio_handler(AudioHandler handler) override {audio_=std::move(handler);}
    void set_status_handler(StatusHandler handler) override {status_=std::move(handler);}
    void set_lifecycle_handler(LifecycleHandler) override {}
};
static void verify_gapped_capture(const std::vector<DeliveredNumericFrame>& frames,
    std::span<const std::int64_t> begins,std::size_t gap_index) {
    require(frames.size()==begins.size(),"each original and post-gap PCM block publishes exactly once");
    const auto producer=frames.front().frame.stamp().producer_epoch;
    for(std::size_t i=0;i<begins.size();++i){
        const auto view=pipeline::frame_view(frames[i].frame);const auto stamp=view.stamp;
        require(stamp.producer_epoch==producer && stamp.generation==1 && stamp.source_sequence==i+1,
            "same-generation gap preserves producer lineage and exact source order");
        require(stamp.sample_begin==begins[i] && stamp.sample_count==64 && stamp.discontinuity==(i==0 || i==gap_index),
            "the later gap belongs to its own first interval, after the queued prefix");
        const auto& pcm=std::get<NumericView>(view.payload);
        for(std::size_t sample=0;sample<64;++sample){
            float value=0;
            require(load_element(pcm,{0,sample,0},value)==Status::ok && value==(i<gap_index?.25f:.5f),
                "held retry and post-gap packets reach the worker with their original samples");
        }
    }
}
static void capture_gap_preserves_owned_prefix(bool explicit_gap) {
    auto gate=std::make_shared<cold_fixture::Gate>();ControlledPhysicalCapture* capture=nullptr;
    std::vector<DeliveredNumericFrame> frames;
    NumericEngine engine([&](auto kind){
        require(kind!=AudioSourceKind::TestSignal,"same-generation gap uses a physical source");
        auto source=std::make_unique<ControlledPhysicalCapture>(kind,false);capture=source.get();return source;
    },nullptr,[gate](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate);return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);const auto graph=live_graph("AudioSource");
    const auto tap=engine.subscribe_numeric_tap({sink(graph)},[&](const auto& frame){
        if(frame.frame && frame.status==SessionStatus::ok && frame.frame.stamp().available)frames.push_back(frame);
    },{});
    require(tap!=0,"same-generation capture gap tap");replies.accepted(apply(graph));
    require(capture!=nullptr,"controlled physical provider opened");capture->send(0,256,-.25f,true);
    require(wait([&]{return gate->entered && counter(engine.scheduler_diagnostics(),"not_accepted")>0;}),
        "real worker pressure leaves an exact PCM retry staged with more capture already queued");
    const auto blocked=counter(engine.scheduler_diagnostics(),"not_accepted");
    const std::uint64_t incomplete=explicit_gap?0:32;
    if(incomplete)capture->send(256,incomplete,-.125f,false);
    const std::int64_t start=explicit_gap?256:352;
    capture->send(std::uint64_t(start),128,-.5f,explicit_gap);
    QEventLoop posted;
    QMetaObject::invokeMethod(&posted,&QEventLoop::quit,Qt::QueuedConnection);
    posted.exec();
    require(counter(engine.scheduler_diagnostics(),"not_accepted")==blocked,
        "a posted capture drain leaves the retained head alone while the worker holds its credit");
    const auto queue=capture_queue(engine);
    require(!counter(queue,"overflow_packets") && frames.empty(),"the gap arrives with queue capacity and before any held processing is visible");
    gate->release();await_terminal(engine,6);
    require(wait([&]{return frames.size()>=6;}),"complete retained prefix and both post-gap PCM blocks");
    const std::array<std::int64_t,6> expected{0,64,128,192,start,start+64};
    verify_gapped_capture(frames,expected,4);
    require(wait([&]{const auto queue=capture_queue(engine);return counter(queue,"accepted_samples")==384+incomplete &&
        counter(queue,"dropped_samples")==incomplete && !counter(queue,"overflow_packets");}) && !gate->timed_out,
        "the provider gap preserves every complete block and counts only the unpublishable partial segment");
    engine.unsubscribe_numeric_tap(tap);
}
static std::uint64_t capture_overflow(const NumericEngine& engine) {
    const auto queue=capture_queue(engine);
    const auto overflow=counter(queue,"overflow_packets");
    const bool full=counter(queue,"queued_packets")==counter(queue,"capacity_packets") ||
        counter(queue,"capacity_samples")-counter(queue,"queued_samples")<64;
    return overflow && full &&
        counter(queue,"dropped_samples")==overflow*64?overflow:0;
}
struct LiveCaptureProgress {
    std::uint64_t end=0,skipped=0;
    unsigned frames=0,gaps=0;
    bool ordered=true;
    static void observe(void* user,const dataflow_runtime::NumericExecutionSample& event) noexcept {
        if(event.node==2 && !event.analysis_frame && event.stamp.available)
            static_cast<LiveCaptureProgress*>(user)->accept(event.stamp);
    }
    void accept(const FrameStamp& stamp) noexcept {
        ordered&=stamp.sample_count==64 && stamp.source_sequence==frames+1 && stamp.sample_begin>=std::int64_t(end);
        if(stamp.discontinuity && stamp.sample_begin>0){
            ++gaps;skipped+=std::uint64_t(stamp.sample_begin)-end;
        }else ordered&=stamp.sample_begin==std::int64_t(end);
        end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;++frames;
    }
};
struct LiveOverloadEvidence {
    QElapsedTimer clock;
    QJsonArray landmarks;
    LiveOverloadEvidence(){clock.start();}
    ~LiveOverloadEvidence(){print();}
    void record(const char* phase,const NumericEngine& engine,const LiveCaptureProgress& progress,
                std::uint64_t produced,std::uint64_t delivered) {
        const auto elapsed=clock.nsecsElapsed();
        const auto exact=[](std::uint64_t value){return QString::number(qulonglong(value));};
        landmarks.append(QJsonObject{{"phase",QString::fromLatin1(phase)},{"elapsed_ns",elapsed},
            {"producer_samples",exact(produced)},{"published_samples_end",exact(progress.end)},
            {"delivered_samples_end",exact(delivered)},{"published_frames",int(progress.frames)},
            {"recovery_gaps",int(progress.gaps)},{"pcm_queue_snapshot",capture_queue(engine)},
            {"scheduler",engine.scheduler_diagnostics()}});
    }
    void print() const {
        const QJsonObject report{{"schema","qt-live-overload-timeline.v1"},
            {"time_basis","monotonic_ns_since_fixture_start"},{"landmarks",landmarks}};
        std::fprintf(stdout,"QT_LIVE_OVERLOAD_TIMELINE %s\n",QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
    }
};
static bool await_pcm_prefix(const LiveCaptureProgress& progress,std::uint64_t expected_end) {
    QEventLoop events;
    QTimer deadline;
    deadline.setSingleShot(true);
    deadline.setTimerType(Qt::PreciseTimer);
    deadline.start(3000);
    // Completion and capture draining each post owner events. Let Qt service
    // their wakeups without imposing a sleep between those turns.
    while(progress.end!=expected_end && deadline.isActive())events.processEvents(QEventLoop::WaitForMoreEvents);
    return progress.end==expected_end;
}
static void verify_released_pcm_prefix(const NumericEngine& engine,const LiveCaptureProgress& progress,
    std::uint64_t produced,std::uint64_t losses,const std::uint64_t& delivered_end,LiveOverloadEvidence& evidence) {
    evidence.record("worker-released",engine,progress,produced,delivered_end);
    const auto drained=await_pcm_prefix(progress,produced-losses);
    if(!drained)evidence.record("prefix-drain-timeout",engine,progress,produced,delivered_end);
    require(drained,"all queued PCM before the rejected interval commits in order");
    require(progress.ordered && progress.gaps==0,"pressure cannot clear already owned PCM or report a gap before the loss");
    evidence.record("prefix-drained",engine,progress,produced,delivered_end);
}
static void live_overload_recovers_and_prepared_storage_plateaus() {
    LiveOverloadEvidence evidence;
    auto gate=std::make_shared<cold_fixture::Gate>();
    ControlledPhysicalCapture* capture=nullptr;LiveCaptureProgress progress;
    NumericEngine engine([&](auto kind){
        require(kind!=AudioSourceKind::TestSignal,"physical pressure fixture requires an AudioSource provider");
        auto source=std::make_unique<ControlledPhysicalCapture>(kind);capture=source.get();return source;
    },nullptr,[&](auto profile){
        profile.operation_factory=std::make_shared<cold_fixture::ProcessFactory>(profile.operation_factory,gate);
        profile.execution_sample=LiveCaptureProgress::observe;profile.execution_sample_user=&progress;return profile;
    });
    cold_fixture::Release release{gate};Replies replies(engine);const auto graph=live_graph("AudioSource");
    std::uint64_t delivered_end=0;
    const auto tap=engine.subscribe_numeric_tap({sink(graph)},[&](const auto& frame){
        if(frame.frame && frame.status==SessionStatus::ok){const auto stamp=frame.frame.stamp();
            delivered_end=std::uint64_t(stamp.sample_begin)+stamp.sample_count;}
    },{});
    require(tap!=0,"live committed observation tap");replies.accepted(apply(graph));
    require(wait([&]{return gate->entered.load();}),"controlled running kernel for live overload");
    evidence.record("worker-held",engine,progress,capture->produced(),delivered_end);
    require(wait([&]{return capture_overflow(engine)>0;}),
        "physical capture drops new whole packets only when its owning queue is full");
    evidence.record("queue-full",engine,progress,capture->produced(),delivered_end);
    capture->stop();const auto produced=capture->produced();
    require(wait([&]{const auto queue=capture_queue(engine);return counter(queue,"accepted_samples")+counter(queue,"dropped_samples")==produced;}),
        "captured prefix and whole rejected intervals account for every produced sample");
    const auto losses=dropped(engine);require(losses>0 && !gate->timed_out && !counter(engine.scheduler_diagnostics(),"dropped_packets"),
        "bounded physical loss is accounted once at the adapter admission boundary");
    evidence.record("capture-stopped",engine,progress,produced,delivered_end);
    gate->release();verify_released_pcm_prefix(engine,progress,produced,losses,delivered_end,evidence);
    capture->resume();require(wait([&]{return progress.gaps>0 && progress.frames>32 && delivered_end>produced;}),"live explicit gap recovers through the output after finite overload");
    require(progress.ordered && progress.gaps==1 && progress.skipped==losses,"post-pressure capture reports exactly the rejected whole-sample interval");
    evidence.record("gap-recovered",engine,progress,capture->produced(),delivered_end);
    const auto warm=engine.scheduler_diagnostics();const auto first_frames=progress.frames;
    const auto turnovers=std::max<std::uint64_t>({512,8*counter(warm,"ingress_capacity"),4*counter(warm,"task_capacity")});
    require(wait([&]{return progress.frames>=first_frames+turnovers;},45000),"paced long-run traverses every ingress/task pool repeatedly");
    const auto final=engine.scheduler_diagnostics();
    require(counter(final,"prepared_reserved_bytes")==counter(warm,"prepared_reserved_bytes"),"prepared memory reservation reaches a plateau");
    require(counter(final,"peak_tasks")<=counter(final,"task_capacity") && counter(final,"peak_ingress")<=counter(final,"ingress_capacity"),"observed queue peaks stay inside prepared capacities");
    evidence.record("plateau",engine,progress,capture->produced(),delivered_end);
    std::fprintf(stdout,"QT_LIVE_OVERLOAD_PLATEAU dropped_samples=%llu recovery_gaps=%u delivered=%u scheduler=%s\n",static_cast<unsigned long long>(losses),progress.gaps,progress.frames,QJsonDocument(final).toJson(QJsonDocument::Compact).constData());
    engine.unsubscribe_numeric_tap(tap);
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        if(argc>1 && std::string_view(argv[1])=="--live-overload-plateau"){live_overload_recovers_and_prepared_storage_plateaus();return 0;}
        if(argc>1 && std::string_view(argv[1])=="--capture-credit"){
            local_compute_budget();capture_gap_preserves_owned_prefix(true);capture_gap_preserves_owned_prefix(false);return 0;
        }
        local_compute_budget();compute_worker_start_failure_recovers();reentrant_command_and_delivery();cold_preparation_does_not_hold_coordinator();prepared_contexts_retire_on_cold_thread();cold_refresh_retries_after_retirement_credit_ack();shutdown_retires_working_context_on_cold_thread();late_cold_result_retires_during_shutdown();failed_cold_preparation_preserves_working_graph();failed_device_retries_the_same_fallback_interval();generated_test_signal_retries_under_pressure();generated_head_crosses_compatible_apply();capture_gap_preserves_owned_prefix(true);capture_gap_preserves_owned_prefix(false);live_overload_recovers_and_prepared_storage_plateaus();return 0;
    }
    catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
