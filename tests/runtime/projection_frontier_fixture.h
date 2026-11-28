#pragma once
#include "graph_scheduler_fixture.h"
#include <graph_core/frame_contract.h>

namespace projection_frontier_fixture {
using namespace graph_scheduler_fixture;
namespace frames=graph_core::frames;
inline NumericProcessingGraph source_graph() {
    auto input=source(1);
    const ProcessingPort second{1,PortDirection::Output,input.outputs[0].contract};
    input.outputs.insert(input.outputs.begin()+1,second);
    return {"projection-local-frontier",{},{std::move(input)},{}};
}
inline NumericRuntimeProfile settings(Workers& workers) {
    auto result=profile();result.projection_slots=4;result.ready_task_workers=2;result.ready_task_slots=4;
    result.ready_task_executor=&workers;
    result.resources.retained_working_bytes=frames::Pool::reservation_bytes(8,{1,128,1024,8192,64,1024}).value_or(SIZE_MAX);
    return result;
}
struct Completion {
    PortId port=0;
    std::uint64_t sequence=0,producer=0,generation=0;
    frames::ProjectionResult result;
    frames::OwnedFrame retained;
};
struct Observer;
struct Job {
    Observer* observer=nullptr;
    PortId port=0;
    std::uint64_t sequence=0,producer=0,generation=0;
    bool active=false;
    frames::OwnedFrame retained;
};
struct Observer {
    GraphExecutor& executor;
    frames::Pool pool{8,{1,128,1024,8192,64,1024}};
    std::weak_ptr<Observer> lifetime;
    std::array<Job,4> jobs{};
    std::array<Completion,16> completions{};
    std::array<frames::TerminalEvent,16> terminals{};
    std::size_t accepted=0,completed=0,terminal_count=0,history_markers=0;
    std::uint64_t held_sequence=1;
    frames::Status first_status=frames::Status::ok;
    frames::PublicationToken first_token,obsolete_token;
    bool probe_aba=false,aba_rejected=false,observe_history_sink=false;
    std::mutex gate_mutex;
    std::condition_variable gate_changed;
    bool hold=false,entered=false,released=false;
    explicit Observer(GraphExecutor& owner):executor(owner){for(auto& job:jobs)job.observer=this;}
    static void check_marker(const frames::PortFrame& frame) noexcept {
        require(frame.node==4 && frame.direction==frames::Direction::Input && frame.status==frames::Status::unavailable &&
            !frame.frame.stamp.available && frame.frame.stamp.sequence==2 && frame.frame.stamp.producer_epoch==71 &&
            frame.frame.stamp.generation==1,"held sink marker preserves its status, stamp and lineage");
        const auto& value=std::get<frames::NumericView>(frame.frame.payload);
        require(value.contract && value.actual==std::array<std::size_t,2>{2,2} && value.ring.capacity==4 && value.ring.oldest==0,
            "unavailable sink retains its typed logical and physical geometry");
        require(value.storage.empty() && value.planes.empty() && value.coordinates.axes[0].empty() &&
            value.coordinates.axes[1].empty() && value.ring.silence_mask.empty(),"unavailable sink borrows no numeric buffers");
    }
    static frames::Status project(void* raw,const frames::PortFrame& frame) noexcept {
        auto& job=*static_cast<Job*>(raw);
        auto& observer=*job.observer;
        if(job.sequence==observer.held_sequence && job.port==0) {
            observer.wait_first();
            if(observer.observe_history_sink)check_marker(frame);
            if(observer.first_status!=frames::Status::ok)return observer.first_status;
        }
        return job.observer->pool.retain(frame.frame,job.retained);
    }
    static void finish(void* raw,frames::ProjectionResult result) noexcept {
        auto& job=*static_cast<Job*>(raw);auto& observer=*job.observer;
        require(observer.completed<observer.completions.size(),"bounded completion audit storage");
        frames::OwnedFrame visible;
        if(result.disposition==frames::ProjectionDisposition::Publish && result.status==frames::Status::ok)visible=std::move(job.retained);
        else job.retained={};
        observer.completions[observer.completed++]={job.port,job.sequence,job.producer,job.generation,result,std::move(visible)};
        job.active=false;
    }
    static void output(void* raw,const frames::PortFrame& frame) {
        auto& self=*static_cast<Observer*>(raw);
        const auto free=std::find_if(self.jobs.begin(),self.jobs.end(),[](const auto& value){return !value.active;});
        require(free!=self.jobs.end(),"prepared observer slot remains bounded");
        auto& job=*free;job.active=true;job.port=frame.port;job.sequence=frame.frame.stamp.sequence;
        job.producer=frame.frame.stamp.producer_epoch;job.generation=frame.frame.stamp.generation;
        frames::ProjectionRequest request{frame,&job,project,nullptr,finish,self.lifetime.lock()};
        if(self.probe_aba)self.check_aba(request);
        if(!self.accepted)self.first_token=frame.publication;
        require(self.executor.defer_projection(request)==frames::Status::ok,"accept bounded committed projection");++self.accepted;
    }
    void check_aba(const frames::ProjectionRequest& current) {
        auto old=current;std::get<frames::PortFrame>(old.source).publication=obsolete_token;
        aba_rejected=executor.defer_projection(old)==frames::Status::invalid_argument;
        require(aba_rejected,"prior-context token cannot acquire a reused publication slot");probe_aba=false;
    }
    static void terminal(void* raw,const frames::TerminalEvent& event) noexcept {
        auto& self=*static_cast<Observer*>(raw);
        require(self.terminal_count<self.terminals.size(),"bounded terminal audit storage");
        self.terminals[self.terminal_count++]=event;
    }
    static void history(void* raw,const frames::HistoryRow& row) noexcept {
        if(row.endpoint.node!=4 || row.event!=frames::HistoryEvent::Unavailable)return;
        check_marker(row.endpoint);
        require(row.filled_count==2 && row.capacity==4 && row.accepted_row_ordinal==101,"History marker keeps retained fill and provider ordinal");
        ++static_cast<Observer*>(raw)->history_markers;
    }
    frames::Callbacks callbacks() noexcept {
        if(observe_history_sink)return {nullptr,output,history,this,terminal};
        return {output,nullptr,nullptr,this};
    }
    void wait_first() {
        std::unique_lock lock(gate_mutex);if(!hold)return;
        entered=true;gate_changed.notify_all();
        require(gate_changed.wait_for(lock,std::chrono::seconds(2),[this]{return released;}),"held actual first copy is released within its bounded schedule");
    }
    bool first_entered() {std::lock_guard lock(gate_mutex);return entered;}
    void release_first() {
        {std::lock_guard lock(gate_mutex);released=true;}gate_changed.notify_all();
    }
    std::size_t publications(PortId port) const noexcept {
        return std::count_if(completions.begin(),completions.begin()+completed,[port](const auto& value){
            return value.port==port && value.result.disposition==frames::ProjectionDisposition::Publish;});
    }
};
struct Running {
    Workers workers;
    NumericRuntimeProfile profile=settings(workers);
    NumericProcessingGraph graph;
    GraphExecutor executor{profile};
    std::shared_ptr<Observer> observer=std::make_shared<Observer>(executor);
    explicit Running(NumericProcessingGraph definition=source_graph()):graph(std::move(definition)) {
        workers.paused_node=workers.second_paused_node=-2;workers.traces.reserve(2048);
        observer->lifetime=observer;prepare();workers.start(2);
    }
    void prepare() {
        graph_core::PreparedExecution candidate;
        require(executor.prepare_numeric(graph,{profile.admission,profile.resources},candidate)==Status::ok,"prepare projection frontier graph");
        require(executor.apply(std::move(candidate))==Status::ok,"apply quiescent projection frontier graph");
    }
    void commit() {require(executor.commit_frames({1,1},observer->callbacks())==frames::Status::ok,"service bounded projection frontier");}
    void feed(PortId port,std::uint64_t sequence,float value,std::uint64_t generation=1,std::uint64_t producer=7) {
        const auto contract=std::get<NumericContract>(graph.nodes[0].outputs[port].contract.view());
        const PlaneLayout plane{0,{4,0}};FrameStamp stamp;
        stamp.sequence=stamp.source_sequence=sequence;stamp.producer_epoch=producer;stamp.generation=generation;
        stamp.has_sample_interval=true;stamp.sample_begin=stamp.timestamp_ticks=std::int64_t(sequence-1);stamp.sample_count=1;
        const DataFrameView frame{stamp,NumericView{&contract,std::as_bytes(std::span(&value,1)),std::span(&plane,1),{1,1}}};
        require(executor.submit_numeric_ports(1,port,frame,{1,1}).admission==NumericAdmission::Accepted,"accept actual source event");
    }
    template<class Predicate> void until(Predicate predicate) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        for(;;){
            commit();if(predicate())return;
            require(std::chrono::steady_clock::now()<deadline,"bounded projection rendezvous makes progress");
            std::unique_lock lock(workers.mutex);workers.changed.wait_for(lock,std::chrono::milliseconds(1));
        }
    }
    void hold_first() {std::lock_guard lock(observer->gate_mutex);observer->hold=true;}
    void release_first() {observer->release_first();}
    void await_held() {until([this]{return observer->first_entered();});}
    void await_finished(std::uint64_t sequence) {
        until([this,sequence]{std::lock_guard lock(workers.mutex);return finished_packet(workers,-1,sequence) && executor.scheduler_diagnostics().terminal!=0;});
    }
    void drain() {until([this]{return !executor.has_pending_tasks();});}
};
inline const Completion& visible(const Observer& observer,PortId port,std::uint64_t sequence) {
    const auto found=std::find_if(observer.completions.begin(),observer.completions.begin()+observer.completed,[port,sequence](const auto& value){
        return value.port==port && value.sequence==sequence && value.result.disposition==frames::ProjectionDisposition::Publish;});
    require(found!=observer.completions.begin()+observer.completed,"required visible projection exists");return *found;
}
inline void zero_credits(const Running& run) {
    const auto value=run.executor.scheduler_diagnostics();
    require(!value.active_projections && !value.active_tasks && !value.active_output_leases && !value.pinned_history &&
        !value.ready && !value.finished,"all projection/DSP/queue/storage credits are reclaimed");
    require(value.peak_projections<=value.projection_capacity,"projection/reorder storage stays within prepared capacity");
}
}
