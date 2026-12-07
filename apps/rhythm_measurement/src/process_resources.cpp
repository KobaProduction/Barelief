// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_measurement/process_resources.h>
#include <QCoreApplication>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <time.h>
#include <unistd.h>
#endif

namespace {
QJsonValue exact(std::optional<std::uint64_t> value) {
    return value?QJsonValue(QString::number(qulonglong(*value))):QJsonValue(QJsonValue::Null);
}
QString text(std::string_view value) {return QString::fromUtf8(value.data(),qsizetype(value.size()));}
const char* cpu_reason(const ComparisonProcessResources& sample) noexcept {
    if(sample.cpu_provider=="unsupported")return "unsupported_platform";
    if(!sample.cpu_first_ns && !sample.cpu_last_ns)return "both_samples_unavailable";
    if(!sample.cpu_first_ns)return "first_sample_unavailable";
    if(!sample.cpu_last_ns)return "last_sample_unavailable";
    if(*sample.cpu_last_ns<*sample.cpu_first_ns)return "counter_decreased";
    return nullptr;
}
#if defined(_WIN32)
std::optional<ComparisonProcessMemory> windows_memory() noexcept {
    PROCESS_MEMORY_COUNTERS_EX counters{};counters.cb=sizeof(counters);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters)))return {};
    return ComparisonProcessMemory{std::uint64_t(counters.WorkingSetSize),std::uint64_t(counters.PeakWorkingSetSize),
        std::uint64_t(counters.PrivateUsage),std::uint64_t(counters.PeakPagefileUsage)};
}
std::optional<std::uint64_t> windows_cpu() noexcept {
    FILETIME creation{},exit{},kernel{},user{};
    const auto ok=GetProcessTimes(GetCurrentProcess(),&creation,&exit,&kernel,&user);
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
}
std::optional<std::uint64_t> comparison_process_cpu_ns() noexcept {
#if defined(_WIN32)
    return windows_cpu();
#elif defined(__linux__)
    return posix_cpu(CLOCK_PROCESS_CPUTIME_ID);
#else
    return {};
#endif
}
ComparisonMemorySnapshot comparison_memory_snapshot(ComparisonMemoryQuery query) noexcept {
    return {query!=nullptr,query?query():std::nullopt};
}
ComparisonMemorySnapshot comparison_process_memory() noexcept {
#if defined(_WIN32)
    return comparison_memory_snapshot(windows_memory);
#else
    return comparison_memory_snapshot(nullptr);
#endif
}
ComparisonProcessResources comparison_process_resources() noexcept {
    ComparisonProcessResources result;
    result.process_id=std::uint64_t(QCoreApplication::applicationPid());
#if defined(_WIN32)
    result.platform="windows";result.cpu_provider="windows.GetProcessTimes";
    result.memory_provider="windows.GetProcessMemoryInfo";result.process_id=GetCurrentProcessId();
#elif defined(__linux__)
    result.platform="linux";result.cpu_provider="posix.clock_gettime.CLOCK_PROCESS_CPUTIME_ID";
    result.process_id=std::uint64_t(getpid());
#endif
    return result;
}
QJsonObject ComparisonMemorySnapshot::report() const {
    const auto reason=supported?"query_failed":"unsupported_platform";
    const bool valid=supported && values.has_value();
    return {{"availability",valid?"available":"unsupported_or_query_failed"},
        {"reason",valid?QJsonValue(QJsonValue::Null):QJsonValue(reason)},
        {"working_set_bytes",valid?exact(values->working_set_bytes):exact({})},
        {"lifetime_peak_working_set_bytes",valid?exact(values->lifetime_peak_working_set_bytes):exact({})},
        {"private_commit_bytes",valid?exact(values->private_commit_bytes):exact({})},
        {"lifetime_peak_private_commit_bytes",valid?exact(values->lifetime_peak_private_commit_bytes):exact({})}};
}
QJsonObject ComparisonProcessResources::cpu_report() const {
    const auto* reason=cpu_reason(*this);
    const auto availability=!reason?"available":std::string_view(reason)=="counter_decreased"?"invalid_counter_order":"unsupported_or_query_failed";
    return {{"metric_kind","process_kernel_plus_user_cpu"},{"unit","ns"},
        {"first_ns",exact(cpu_first_ns)},{"last_ns",exact(cpu_last_ns)},
        {"delta_ns",!reason?exact(*cpu_last_ns-*cpu_first_ns):exact({})},
        {"availability",availability},{"reason",reason?QJsonValue(reason):QJsonValue(QJsonValue::Null)},
        {"boundary_order","memory.before_process > steady.started > optional_causal.begin > cpu.first > process.ingest_and_eof_drain > cpu.last > steady.finished > optional_causal.end_and_stack_queries > memory.after_eof_drain_before_report > report.encoding_and_writes"}};
}
QJsonObject ComparisonProcessResources::report() const {
    return {{"schema","rhythm-process-resources.v1"},{"platform",text(platform)},{"process_id",exact(process_id)},
        {"provider",QJsonObject{{"cpu",text(cpu_provider)},{"memory",text(memory_provider)}}},
        {"cpu",cpu_report()},{"memory",QJsonObject{{"unit","bytes"},{"current_scope","snapshot"},
            {"peak_scope","process_start_through_snapshot"},{"before_process",before_process.report()},
            {"after_eof_drain_before_report",after_eof_drain_before_report.report()}}},
        {"graph_peak_ram_complete",false},{"mcu_ram_admissible",QJsonValue(QJsonValue::Null)}};
}
