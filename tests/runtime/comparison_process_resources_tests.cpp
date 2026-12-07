// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_measurement/process_resources.h>
#include <QCoreApplication>
#include <QJsonDocument>
#include <array>
#include <cstdio>
#include <cstdlib>

namespace {
void check(bool condition,const char* message) {
    if(condition)return;
    std::fprintf(stderr,"process resource receipt: %s\n",message);std::exit(1);
}
ComparisonProcessResources sample() {
    ComparisonProcessResources result;
    result.platform="windows";result.cpu_provider="windows.GetProcessTimes";
    result.memory_provider="windows.GetProcessMemoryInfo";result.process_id=9007199254740993ULL;
    result.cpu_first_ns=9007199254740993ULL;result.cpu_last_ns=UINT64_MAX;
    return result;
}
void exact_cpu_and_valid_zero() {
    auto resource=sample();const auto report=resource.report(),cpu=report.value("cpu").toObject();
    check(report.value("process_id")=="9007199254740993","process identity retains exact decimal");
    check(cpu.value("first_ns")=="9007199254740993" && cpu.value("last_ns")=="18446744073709551615","UInt64 counters never pass through Double");
    check(cpu.value("delta_ns")=="18437736874454810622","CPU difference matches independent literal UInt64 arithmetic");
    check(cpu.value("availability")=="available" && cpu.value("reason").isNull(),"valid CPU has no failure reason");
    resource.cpu_last_ns=resource.cpu_first_ns;
    check(resource.cpu_report().value("delta_ns")=="0","coarse provider can yield a valid exact zero");
    const auto decoded=QJsonDocument::fromJson(QJsonDocument(report).toJson()).object();
    check(decoded==report,"JSON serialization preserves every exact decimal and null");
}
void missing_and_decreasing_cpu() {
    auto resource=sample();resource.cpu_first_ns.reset();
    check(resource.cpu_report().value("reason")=="first_sample_unavailable","missing first has explicit reason");
    check(resource.cpu_report().value("last_ns")=="18446744073709551615","available last is preserved");
    resource=sample();resource.cpu_last_ns.reset();
    check(resource.cpu_report().value("reason")=="last_sample_unavailable","missing last has explicit reason");
    resource.cpu_first_ns.reset();
    check(resource.cpu_report().value("reason")=="both_samples_unavailable","missing pair differs from zero");
    check(resource.cpu_report().value("delta_ns").isNull(),"missing counters never fabricate zero CPU");
    resource=sample();resource.cpu_first_ns=10;resource.cpu_last_ns=9;
    const auto reversed=resource.cpu_report();
    check(reversed.value("availability")=="invalid_counter_order" && reversed.value("reason")=="counter_decreased" && reversed.value("delta_ns").isNull(),"decreasing counters cannot yield a performance delta");
    resource.cpu_provider="unsupported";
    check(resource.cpu_report().value("reason")=="unsupported_platform","unsupported platform takes precedence over readings");
}
std::optional<ComparisonProcessMemory> failed_query() noexcept {return {};}
std::optional<ComparisonProcessMemory> exact_query() noexcept {
    return ComparisonProcessMemory{9007199254740993ULL,UINT64_MAX,9007199254740995ULL,UINT64_MAX-1};
}
void memory_failure_and_exact_fields() {
    const auto supported=comparison_memory_snapshot(exact_query).report();
    check(supported.value("availability")=="available" && supported.value("reason").isNull(),"valid injected query");
    check(supported.value("working_set_bytes")=="9007199254740993" && supported.value("private_commit_bytes")=="9007199254740995","current resident and private commit remain distinct exact metrics");
    check(supported.value("lifetime_peak_working_set_bytes")=="18446744073709551615" && supported.value("lifetime_peak_private_commit_bytes")=="18446744073709551614","lifetime peaks remain distinct exact metrics");
    for(const auto query:std::array<ComparisonMemoryQuery,2>{nullptr,failed_query}){
        const auto report=comparison_memory_snapshot(query).report();
        check(report.value("availability")=="unsupported_or_query_failed","unavailable query is explicit");
        check(report.value("reason")==QJsonValue(query?"query_failed":"unsupported_platform"),"unsupported and failed queries differ without OS mutation");
        for(const auto* key:{"working_set_bytes","lifetime_peak_working_set_bytes","private_commit_bytes","lifetime_peak_private_commit_bytes"})check(report.value(key).isNull(),"one failed query makes all four values null");
    }
}
void boundary_and_coverage_guards() {
    const auto resources=sample().report();const auto memory=resources.value("memory").toObject();
    check(resources.value("schema")=="rhythm-process-resources.v1","stable receipt schema");
    check(!resources.value("graph_peak_ram_complete").toBool() && resources.value("mcu_ram_admissible").isNull(),"process evidence does not establish graph or MCU peak RAM");
    check(memory.value("current_scope")=="snapshot" && memory.value("peak_scope")=="process_start_through_snapshot","current and lifetime scopes are explicit");
    check(!resources.contains("complete") && !resources.contains("processing_status") && !resources.contains("processed_extents"),"root processing validity remains authoritative");
    check(resources.value("cpu").toObject().value("boundary_order")=="memory.before_process > steady.started > optional_causal.begin > cpu.first > process.ingest_and_eof_drain > cpu.last > steady.finished > optional_causal.end_and_stack_queries > memory.after_eof_drain_before_report > report.encoding_and_writes","frozen boundary order is reported exactly");
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);exact_cpu_and_valid_zero();missing_and_decreasing_cpu();
    memory_failure_and_exact_fields();boundary_and_coverage_guards();
    std::puts("Process CPU and memory receipt serialization passed");
}
