#include <dataflow_runtime/task_scheduler.h>
#include <array>
#include <cstdio>

namespace {
using namespace dataflow_runtime;
using signal_contracts::Status;
struct Hooks final:ReadyTaskExecutor {
    unsigned wakes=0,completions=0;
    void ready(ReadyTaskQueue&) noexcept override {++wakes;}
    void completed() noexcept override {++completions;}
};
struct Counter {
    unsigned calls=0;
    TaskResult result{TaskTerminal::Succeeded,Status::ok};
    static TaskResult run(void* raw) noexcept {
        auto& counter=*static_cast<Counter*>(raw);++counter.calls;return counter.result;
    }
};
struct Acknowledgements {
    std::array<TaskAcknowledgement,8> values{};
    std::size_t count=0;
    static void collect(void* raw,const TaskAcknowledgement& value) noexcept {
        auto& out=*static_cast<Acknowledgements*>(raw);
        if(out.count<out.values.size())out.values[out.count++]=value;
    }
};
TaskInvocation invocation(std::size_t strand,Counter& counter) {
    TaskInvocation result;result.strand=strand;result.execute=Counter::run;result.context=&counter;return result;
}

bool dependency_and_no_result_advance() {
    Hooks hooks;TaskScheduler scheduler(4,2,2,hooks,2);
    Counter before,after;before.result={TaskTerminal::NoResult,Status::ok};
    const auto first=scheduler.submit(invocation(0,before));
    const std::array dependencies{first.ticket};
    const auto second=scheduler.submit(invocation(1,after),dependencies);
    if(first.admission!=TaskAdmission::Accepted || second.admission!=TaskAdmission::Accepted)return false;
    auto queue=scheduler.queue();Acknowledgements acknowledgements;
    if(!queue->run_one() || queue->run_one() || after.calls)return false;
    if(scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1)return false;
    if(acknowledgements.values[0].result.terminal!=TaskTerminal::NoResult || !queue->run_one())return false;
    if(scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1)return false;
    return before.calls==1 && after.calls==1 && acknowledgements.count==2 && !scheduler.has_pending_tasks();
}

bool cancelled_waiter_does_not_release_another_writer() {
    Hooks hooks;TaskScheduler scheduler(4,1,1,hooks,2);
    Counter first,second,third;Acknowledgements acknowledgements;
    const auto a=scheduler.submit(invocation(0,first));
    const auto b=scheduler.submit(invocation(0,second));
    const auto c=scheduler.submit(invocation(0,third));
    scheduler.cancel(b.ticket);
    if(scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1)return false;
    auto queue=scheduler.queue();
    if(!queue->run_one() || queue->run_one() || first.calls!=1 || third.calls)return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    if(!queue->run_one())return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    scheduler.cancel(a.ticket);scheduler.cancel(b.ticket);scheduler.cancel(c.ticket);
    return second.calls==0 && third.calls==1 && acknowledgements.count==3 && !scheduler.has_pending_tasks();
}

bool stale_cancel_cannot_cancel_reused_slot() {
    Hooks hooks;TaskScheduler scheduler(1,1,0,hooks,1);
    Counter counter;Acknowledgements acknowledgements;
    const auto old=scheduler.submit(invocation(0,counter));
    scheduler.cancel(old.ticket);
    if(scheduler.queue()->run_one())return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    const auto current=scheduler.submit(invocation(0,counter));
    if(current.ticket.generation==old.ticket.generation)return false;
    scheduler.cancel(old.ticket);
    if(!scheduler.queue()->run_one())return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    return counter.calls==1 && acknowledgements.count==2 &&
        acknowledgements.values[0].result.terminal==TaskTerminal::Cancelled &&
        acknowledgements.values[1].result.terminal==TaskTerminal::Succeeded;
}

bool bounded_service_rearms_remaining_acknowledgements() {
    Hooks hooks;TaskScheduler scheduler(4,4,0,hooks,4);
    std::array<Counter,4> counters;Acknowledgements acknowledgements;
    for(std::size_t at=0;at<counters.size();++at)
        if(scheduler.submit(invocation(at,counters[at])).admission!=TaskAdmission::Accepted)return false;
    for(std::size_t at=0;at<counters.size();++at)if(!scheduler.queue()->run_one())return false;
    const auto wakes=hooks.completions;
    if(scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1 || hooks.completions<=wakes)return false;
    for(std::size_t at=0;at<3;++at)scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    return acknowledgements.count==4 && !scheduler.has_pending_tasks() && !scheduler.has_ready_completions();
}
bool released_strand_wakes_only_its_ordered_waiters() {
    Hooks hooks;TaskScheduler scheduler(5,4,0,hooks,2,2,6);
    Counter oldest,follower,unrelated,other;
    const std::array<std::size_t,1> required{1};
    auto first=invocation(0,oldest);first.additional_strands=required;
    if(!scheduler.pin_strand(1) || !scheduler.pin_strand(3))return false;
    if(scheduler.submit(first).admission!=TaskAdmission::Accepted ||
       scheduler.submit(invocation(0,follower)).admission!=TaskAdmission::Accepted ||
       scheduler.submit(invocation(2,unrelated)).admission!=TaskAdmission::Accepted ||
       scheduler.submit(invocation(3,other)).admission!=TaskAdmission::Accepted)return false;
    auto queue=scheduler.queue();Acknowledgements acknowledgements;
    if(!queue->run_one() || queue->run_one() || unrelated.calls!=1)return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    scheduler.unpin_strand(1);scheduler.retry_ready();
    if(!queue->run_one() || queue->run_one() || oldest.calls!=1 || follower.calls || other.calls)return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    if(!queue->run_one() || follower.calls!=1 || other.calls)return false;
    scheduler.service(1,Acknowledgements::collect,&acknowledgements);
    scheduler.unpin_strand(3);scheduler.retry_ready();
    if(!queue->run_one() || other.calls!=1)return false;
    return scheduler.service(1,Acknowledgements::collect,&acknowledgements)==1 &&
        acknowledgements.count==4 && !scheduler.has_pending_tasks();
}
bool continuously_refilled_low_entries_cannot_starve_higher_waiter() {
    Hooks hooks;TaskScheduler scheduler(3,3,0,hooks,1,1);
    std::array<Counter,3> counters;Acknowledgements acknowledgements;
    for(std::size_t at=0;at<3;++at)
        if(scheduler.submit(invocation(at,counters[at])).admission!=TaskAdmission::Accepted)return false;
    std::array<unsigned,2> previous{};
    for(std::size_t turn=0;turn<3;++turn){
        if(!scheduler.queue()->run_one() || scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1)return false;
        if(counters[2].calls){scheduler.cancel_all();scheduler.service(3,Acknowledgements::collect,&acknowledgements);return true;}
        const auto changed=counters[0].calls!=previous[0]?std::size_t{0}:std::size_t{1};
        previous[changed]=counters[changed].calls;
        if(scheduler.submit(invocation(changed,counters[changed])).admission!=TaskAdmission::Accepted)return false;
    }
    scheduler.cancel_all();scheduler.service(3,Acknowledgements::collect,&acknowledgements);return false;
}
bool cancelled_low_entries_cannot_starve_a_terminal_acknowledgement() {
    Hooks hooks;TaskScheduler scheduler(3,3,0,hooks,1,1);
    std::array<Counter,3> counters;Acknowledgements acknowledgements;
    std::array<TaskTicket,3> tickets;
    for(std::size_t at=0;at<3;++at){
        const auto submitted=scheduler.submit(invocation(at,counters[at]));tickets[at]=submitted.ticket;
        if(submitted.admission!=TaskAdmission::Accepted)return false;
    }
    scheduler.cancel_all();
    for(std::size_t turn=0;turn<3;++turn){
        if(scheduler.service(1,Acknowledgements::collect,&acknowledgements)!=1)return false;
        if(acknowledgements.values[turn].ticket==tickets[2]){
            scheduler.cancel_all();scheduler.service(3,Acknowledgements::collect,&acknowledgements);return true;
        }
        const auto slot=acknowledgements.values[turn].ticket.slot;
        const auto refill=scheduler.submit(invocation(slot,counters[slot]));
        if(refill.admission!=TaskAdmission::Accepted)return false;
        scheduler.cancel(refill.ticket);
    }
    scheduler.cancel_all();scheduler.service(3,Acknowledgements::collect,&acknowledgements);return false;
}
}

int main() {
    if(dependency_and_no_result_advance() && cancelled_waiter_does_not_release_another_writer() &&
       stale_cancel_cannot_cancel_reused_slot() && bounded_service_rearms_remaining_acknowledgements() &&
       released_strand_wakes_only_its_ordered_waiters() &&
       continuously_refilled_low_entries_cannot_starve_higher_waiter() &&
       cancelled_low_entries_cannot_starve_a_terminal_acknowledgement())return 0;
    std::fputs("Portable task scheduler dependency, cancellation, or progress contract failed.\n",stderr);return 1;
}
