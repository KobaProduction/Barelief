// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_workers.h"
#include <desktop/compute_workers.h>
#include <dataflow_runtime/numeric_operation.h>
#include <QJsonArray>
#include <algorithm>
#include <cfenv>
#include <mutex>
#include <stdexcept>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sched.h>
#include <time.h>
#include <unistd.h>
#endif
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
#include <xmmintrin.h>
#endif

using namespace dataflow_runtime;
std::uint32_t comparison_os_thread_id() noexcept {
#if defined(_WIN32)
    return std::uint32_t(GetCurrentThreadId());
#elif defined(__linux__) && defined(__GLIBC__) && defined(_GNU_SOURCE)
#if __GLIBC_PREREQ(2,30)
    const auto tid=gettid();
    return tid>0?std::uint32_t(tid):0;
#else
    return 0;
#endif
#else
    return 0;
#endif
}
namespace {
#if defined(_WIN32)
std::optional<std::uint64_t> windows_cpu(bool process) noexcept {
    FILETIME creation{},exit{},kernel{},user{};
    const auto ok=process?GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user):
        GetThreadTimes(GetCurrentThread(),&creation,&exit,&kernel,&user);
    if(!ok)return {};
    const auto ticks=[](const FILETIME& time){return (std::uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime;};
    return (ticks(kernel)+ticks(user))*100;
}
#elif defined(__linux__)
std::optional<std::uint64_t> posix_cpu(clockid_t clock) noexcept {
    timespec stamp{};
    if(clock_gettime(clock,&stamp)!=0)return {};
    return std::uint64_t(stamp.tv_sec)*1000000000+std::uint64_t(stamp.tv_nsec);
}
#endif
std::optional<std::uint64_t> thread_cpu() noexcept {
#if defined(_WIN32)
    return windows_cpu(false);
#elif defined(__linux__)
    return posix_cpu(CLOCK_THREAD_CPUTIME_ID);
#else
    return {};
#endif
}
constexpr bool can_read_mxcsr() noexcept {
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
    return true;
#else
    return false;
#endif
}
std::uint32_t mxcsr_controls() noexcept {
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
    return _mm_getcsr() & 0xffc0u;
#else
    return 0;
#endif
}
#if defined(_WIN32)
void windows_cpu_sets(ComparisonThreadEnvironment& result) noexcept {
    using Query=BOOL(WINAPI*)(HANDLE,PULONG,ULONG,PULONG);
    static const auto module=GetModuleHandleW(L"kernel32.dll");
    static const auto selected=reinterpret_cast<Query>(GetProcAddress(module,"GetThreadSelectedCpuSets"));
    static const auto defaults=reinterpret_cast<Query>(GetProcAddress(module,"GetProcessDefaultCpuSets"));
    std::array<ULONG,256> ids{};ULONG count=0;
    if(!selected || !defaults || !selected(GetCurrentThread(),ids.data(),ULONG(ids.size()),&count))return;
    if(!count && !defaults(GetCurrentProcess(),ids.data(),ULONG(ids.size()),&count))return;
    if(count>ids.size())return;
    std::copy_n(ids.begin(),count,result.cpu_sets.begin());
    result.cpu_set_count=count;result.cpu_sets_available=true;
}
void current_stack_reservation(ComparisonThreadStack& stack) noexcept {
    using Query=VOID(WINAPI*)(PULONG_PTR,PULONG_PTR);
    static const auto query=reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetCurrentThreadStackLimits"));
    if(!query)return;
    ULONG_PTR low=0,high=0;
    query(&low,&high);
    const auto current=reinterpret_cast<std::uintptr_t>(&low);
    MEMORY_BASIC_INFORMATION memory{};
    if(current<low || current>=high || !VirtualQuery(&low,&memory,sizeof(memory)))return;
    const auto base=reinterpret_cast<std::uintptr_t>(memory.AllocationBase);
    if(!base || base>low || memory.State!=MEM_COMMIT)return;
    stack.base=base;stack.high=high;
}
bool stack_region(const ComparisonThreadStack& stack,std::uintptr_t at,MEMORY_BASIC_INFORMATION& region) noexcept {
    return VirtualQuery(reinterpret_cast<const void*>(at),&region,sizeof(region)) &&
        reinterpret_cast<std::uintptr_t>(region.AllocationBase)==stack.base &&
        reinterpret_cast<std::uintptr_t>(region.BaseAddress)==at && region.RegionSize && region.RegionSize<=stack.high-at &&
        (region.State==MEM_COMMIT || region.State==MEM_RESERVE);
}
std::optional<std::uint64_t> committed_stack(const ComparisonThreadStack& stack) noexcept {
    if(!stack.base || stack.high<=stack.base)return {};
    std::uint64_t committed=0;
    for(auto at=stack.base;at<stack.high;){
        MEMORY_BASIC_INFORMATION region{};
        if(!stack_region(stack,at,region))return {};
        if(region.State==MEM_COMMIT)committed+=region.RegionSize;
        at+=region.RegionSize;
    }
    return committed;
}
#endif
void current_affinity(ComparisonThreadEnvironment& result) noexcept {
#if defined(_WIN32)
    GROUP_AFFINITY affinity{};
    if(GetThreadGroupAffinity(GetCurrentThread(),&affinity)){
        result.windows_group=affinity.Group;result.affinity_masks[0]=std::uint64_t(affinity.Mask);result.affinity_available=true;
    }
    windows_cpu_sets(result);
#elif defined(__linux__)
    cpu_set_t affinity{};
    if(sched_getaffinity(0,sizeof(affinity),&affinity)!=0 || std::size_t(CPU_SETSIZE)>result.affinity_masks.size()*64)return;
    for(int cpu=0;cpu<CPU_SETSIZE;++cpu)if(CPU_ISSET(cpu,&affinity))
        result.affinity_masks[std::size_t(cpu)/64]|=UINT64_C(1)<<(cpu%64);
    result.affinity_available=true;
#else
    (void)result;
#endif
}
QJsonValue observed_ns(bool valid,std::uint64_t value) {
    return valid?QJsonValue(QString::number(value)):QJsonValue(QJsonValue::Null);
}
QJsonObject thread_affinity(const ComparisonThreadEnvironment& sample) {
    QJsonArray masks,sets;
    const auto count=sample.windows_group<0?sample.affinity_masks.size():std::size_t{1};
    for(std::size_t i=0;i<count;++i)masks.append(QString::number(sample.affinity_masks[i],16));
    for(std::size_t i=0;i<sample.cpu_set_count;++i)sets.append(qint64(sample.cpu_sets[i]));
    return {{"hard_masks_hex",sample.affinity_available?QJsonValue(masks):QJsonValue(QJsonValue::Null)},
        {"windows_primary_group",sample.windows_group<0?QJsonValue(QJsonValue::Null):QJsonValue(sample.windows_group)},
        {"windows_selected_or_inherited_cpu_set_ids",sample.cpu_sets_available?QJsonValue(sets):QJsonValue(QJsonValue::Null)}};
}
QJsonObject thread_fenv(const ComparisonThreadObservation& sample) {
    const auto& first=sample.environment;
    return {{"rounding_first",first.rounding},{"rounding_last",sample.ending_rounding},
        {"mxcsr_controls_first",observed_ns(first.mxcsr_available,first.mxcsr)},
        {"mxcsr_controls_last",observed_ns(first.mxcsr_available,sample.ending_mxcsr)}};
}
std::size_t checked_workers(std::size_t workers) {
    if(!workers || workers>comparison_maximum_threads)throw std::invalid_argument("Compute workers must be1..16");
    return workers;
}
std::uint64_t now() noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
ComparisonReadyTrace::Identity compact_identity(const ReadyTaskIdentity& identity) noexcept {
    const auto& stamp=identity.stamp;
    return {identity.node,identity.output_port,identity.ticket,identity.slot_generation,identity.causal_ticket,
        identity.delivery_revision,identity.delivery_epoch,
        {stamp.epoch,stamp.graph_revision,stamp.producer_epoch,stamp.generation,stamp.sequence,stamp.source_sequence,stamp.timestamp_ticks},
        {identity.causal_frame.sequence,identity.causal_frame.timestamp_ticks},identity.workspace};
}
struct DispatchTiming {
    struct Waiting {std::uint64_t ticket=0,generation=0,ready_ns=0;};
    std::array<Waiting,ReadyTaskQueue::maximum_slots> pending{};
    ComparisonDispatchTiming values;

    void enqueue(const ReadyTaskIdentity& identity,std::uint64_t timestamp) noexcept {
        ++values.ready;
        const auto free=std::ranges::find(pending,std::uint64_t{0},&Waiting::generation);
        if(free==pending.end()){++values.unmatched;return;}
        *free={identity.ticket,identity.slot_generation,timestamp};
    }
    void start(std::uint64_t timestamp,std::uint64_t ready_ns) noexcept {
        ++values.running;++values.started;
        values.peak_running=std::max(values.peak_running,values.running);
        if(timestamp<ready_ns){++values.unmatched;return;}
        const auto delay=timestamp-ready_ns;
        values.ready_to_start_total_ns+=delay;
        values.ready_to_start_maximum_ns=std::max(values.ready_to_start_maximum_ns,delay);
    }
    void finish() noexcept {
        ++values.finished;
        if(!values.running){++values.unmatched;return;}
        --values.running;
    }
    void record_wait_end(ReadyTaskEvent event,const ReadyTaskIdentity& identity,std::uint64_t timestamp) noexcept {
        const auto waiting=std::ranges::find_if(pending,[&](const auto& item){
            return item.ticket==identity.ticket&&item.generation==identity.slot_generation;
        });
        if(waiting==pending.end()){
            if(event==ReadyTaskEvent::Start)++values.unmatched;
            return;
        }
        if(event==ReadyTaskEvent::Start)start(timestamp,waiting->ready_ns);
        else ++values.discarded_before_start;
        *waiting={};
    }
    void record(ReadyTaskEvent event,const ReadyTaskIdentity& identity,std::uint64_t timestamp) noexcept {
        if(event==ReadyTaskEvent::Ready){enqueue(identity,timestamp);return;}
        if(event==ReadyTaskEvent::Finish){finish();return;}
        record_wait_end(event,identity,timestamp);
    }
};
bool dispatch_event(ReadyTaskEvent event) noexcept {
    return event==ReadyTaskEvent::Ready || event==ReadyTaskEvent::Start ||
           event==ReadyTaskEvent::Finish || event==ReadyTaskEvent::Discard;
}
struct ThreadObservations {
    std::array<ComparisonThreadObservation,comparison_maximum_threads> workers;
    std::size_t count=0;
    std::uint64_t unmatched=0;

    ComparisonThreadObservation* lookup(std::uint32_t tid,bool starting) noexcept {
        if(!tid)return nullptr;
        const auto active=std::span(workers).first(count);
        const auto found=std::ranges::find(active,tid,&ComparisonThreadObservation::os_tid);
        if(found!=active.end())return &*found;
        if(!starting || count==workers.size())return nullptr;
        return &workers[count++];
    }
    std::uint32_t record(ReadyTaskEvent event,std::uint64_t timestamp) noexcept {
        if(event!=ReadyTaskEvent::Start && event!=ReadyTaskEvent::Finish)return 0;
        const auto tid=comparison_os_thread_id();
        const bool starting=event==ReadyTaskEvent::Start;
        auto* thread=lookup(tid,starting);
        if(!thread){++unmatched;return tid;}
        if(starting)thread->begin(tid,timestamp);
        else thread->finish(timestamp);
        return tid;
    }
};
}
std::optional<std::uint64_t> comparison_process_cpu_ns() noexcept {
#if defined(_WIN32)
    return windows_cpu(true);
#elif defined(__linux__)
    return posix_cpu(CLOCK_PROCESS_CPUTIME_ID);
#else
    return {};
#endif
}
void ComparisonThreadStack::begin() noexcept {
#if defined(_WIN32)
    current_stack_reservation(*this);
    committed_first=committed_stack(*this);
#endif
}
void ComparisonThreadStack::end() noexcept {
#if defined(_WIN32)
    committed_end=committed_stack(*this);
#endif
}
QJsonObject ComparisonThreadStack::report() const {
    const auto peak=std::max(committed_first.value_or(0),committed_end.value_or(0));
    return {{"virtual_reserved_bytes",observed_ns(base && high>base,high-base)},
        {"committed_first_bytes",observed_ns(committed_first.has_value(),committed_first.value_or(0))},
        {"committed_end_bytes",observed_ns(committed_end.has_value(),committed_end.value_or(0))},
        {"committed_observed_max_bytes",observed_ns(committed_first || committed_end,peak)},
        {"sampling_scope","Windows virtual stack commitment at first measured entry and after drain; lower bound on peak committed bytes"}};
}
void ComparisonThreadObservation::begin(std::uint32_t tid,std::uint64_t timestamp) noexcept {
    ++starts;
    if(starts!=1)return;
    os_tid=tid;monotonic_first_ns=timestamp;
    const auto cpu=thread_cpu();cpu_first_available=cpu.has_value();cpu_first_ns=cpu.value_or(0);
    environment.rounding=std::fegetround();environment.mxcsr_available=can_read_mxcsr();environment.mxcsr=mxcsr_controls();
    current_affinity(environment);
    stack.begin();
}
void ComparisonThreadObservation::finish(std::uint64_t timestamp) noexcept {
    ++finishes;monotonic_last_ns=timestamp;
    const auto cpu=thread_cpu();cpu_last_available=cpu.has_value();cpu_last_ns=cpu.value_or(0);
    ending_rounding=std::fegetround();ending_mxcsr=mxcsr_controls();
}
QJsonObject ComparisonThreadObservation::report(const char* role) const {
    const auto valid=cpu_first_available && cpu_last_available && cpu_last_ns>=cpu_first_ns;
    return {{"role",QString::fromLatin1(role)},{"os_tid",observed_ns(os_tid!=0,os_tid)},
        {"starts",qint64(starts)},{"finishes",qint64(finishes)},
        {"cpu_first_ns",observed_ns(cpu_first_available,cpu_first_ns)},{"cpu_last_ns",observed_ns(cpu_last_available,cpu_last_ns)},
        {"cpu_delta_ns",observed_ns(valid,valid?cpu_last_ns-cpu_first_ns:0)},
        {"monotonic_first_ns",observed_ns(starts!=0,monotonic_first_ns)},{"monotonic_last_ns",observed_ns(finishes!=0,monotonic_last_ns)},
        {"affinity",thread_affinity(environment)},{"fenv",thread_fenv(*this)},{"stack",stack.report()}};
}
struct ComparisonReadyExecutor::Impl {
    mutable std::mutex tracing;
    std::vector<ComparisonReadyTrace> records;
    std::size_t record_count=0,count=0;
    bool trace_overflow=false;
    std::unique_ptr<DispatchTiming> dispatch;
    std::unique_ptr<ThreadObservations> threads;
    desktop::ComputeWorkers workers;
    Impl(std::size_t participants,std::size_t trace_limit,bool timing,bool measure_threads):records(trace_limit),count(participants),
        dispatch(timing?std::make_unique<DispatchTiming>():nullptr),
        threads(measure_threads?std::make_unique<ThreadObservations>():nullptr),workers(unsigned(participants)){}
    void append(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {
        const bool timed=dispatch&&dispatch_event(event);
        if(records.empty()&&!timed)return;
        const auto timestamp=now();
        const std::lock_guard lock(tracing);
        if(timed)dispatch->record(event,identity,timestamp);
        const auto tid=threads?threads->record(event,timestamp):0;
        if(records.empty())return;
        if(record_count==records.size()){trace_overflow=true;return;}
        records[record_count++]={event,tid,compact_identity(identity),timestamp};
    }
};
ComparisonReadyExecutor::ComparisonReadyExecutor(std::size_t workers,std::size_t trace_limit,bool measure_dispatch,bool measure_threads)
    :impl_(std::make_unique<Impl>(checked_workers(workers),trace_limit,measure_dispatch,measure_threads)){}
ComparisonReadyExecutor::~ComparisonReadyExecutor()=default;
void ComparisonReadyExecutor::stop() noexcept {impl_->workers.stop();}
void ComparisonReadyExecutor::ready(ReadyTaskQueue& queue) noexcept {impl_->workers.ready(queue);}
void ComparisonReadyExecutor::completed() noexcept {impl_->workers.completed();}
void ComparisonReadyExecutor::trace(ReadyTaskEvent event,const ReadyTaskIdentity& identity) noexcept {impl_->append(event,identity);}
std::uint64_t ComparisonReadyExecutor::completions() const noexcept {return impl_->workers.completions();}
bool ComparisonReadyExecutor::wait_after(std::uint64_t prior,std::chrono::steady_clock::time_point until) noexcept {
    return impl_->workers.wait_after(prior,until);
}
ComparisonWorkerStorage ComparisonReadyExecutor::storage() const {
    const auto objects=sizeof(*this)+sizeof(Impl);
    ComparisonWorkerStorage result{objects,objects,{}};
    for(std::size_t i=0;i<impl_->count;++i)result.stack_reservations[i]=desktop::ComputeWorkers::stack_bytes;
    const auto records=impl_->records.capacity()*sizeof(ComparisonReadyTrace);
    if(!numeric_operation_add_bytes(result.charged_bytes,records) ||
       (impl_->dispatch&&!numeric_operation_add_bytes(result.charged_bytes,sizeof(DispatchTiming))) ||
       (impl_->threads&&!numeric_operation_add_bytes(result.charged_bytes,sizeof(ThreadObservations))) ||
       !numeric_operation_add_bytes(result.charged_bytes,impl_->workers.reserved_bytes()-sizeof(desktop::ComputeWorkers)))
        throw std::overflow_error("Worker/trace reservation overflows");
    return result;
}
QJsonObject ComparisonReadyExecutor::thread_observation(const ComparisonThreadObservation& coordinator) const {
    const std::lock_guard lock(impl_->tracing);
    QJsonArray reports;
    const auto* threads=impl_->threads.get();
    if(threads)for(const auto& thread:std::span(threads->workers).first(threads->count))reports.append(thread.report("compute_worker"));
    return {{"coordinator",coordinator.report("coordinator")},{"workers",reports},
        {"requested_workers",qint64(impl_->count)},{"unmatched_worker_events",qint64(threads?threads->unmatched:0)}};
}
ComparisonDispatchTiming ComparisonReadyExecutor::dispatch_timing() const noexcept {
    const std::lock_guard lock(impl_->tracing);
    return impl_->dispatch?impl_->dispatch->values:ComparisonDispatchTiming{};
}
void ComparisonReadyExecutor::sample_stacks_after_drain() noexcept {
    const std::lock_guard lock(impl_->tracing);
    if(auto* threads=impl_->threads.get())
        for(auto& thread:std::span(threads->workers).first(threads->count))thread.stack.end();
}
std::span<const ComparisonReadyTrace> ComparisonReadyExecutor::events() const noexcept {
    const std::lock_guard lock(impl_->tracing);
    return std::span(impl_->records).first(impl_->record_count);
}
bool ComparisonReadyExecutor::overflow() const noexcept {
    const std::lock_guard lock(impl_->tracing);return impl_->trace_overflow;
}
