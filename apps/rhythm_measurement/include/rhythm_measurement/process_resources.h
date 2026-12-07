// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <cstdint>
#include <optional>
#include <string_view>

struct ComparisonProcessMemory {
    std::uint64_t working_set_bytes=0,lifetime_peak_working_set_bytes=0;
    std::uint64_t private_commit_bytes=0,lifetime_peak_private_commit_bytes=0;
};
using ComparisonMemoryQuery=std::optional<ComparisonProcessMemory>(*)() noexcept;
struct ComparisonMemorySnapshot {
    bool supported=false;
    std::optional<ComparisonProcessMemory> values;
    QJsonObject report() const;
};
// Passing a query is an app-owned seam for deterministic query failure tests.
ComparisonMemorySnapshot comparison_memory_snapshot(ComparisonMemoryQuery) noexcept;
ComparisonMemorySnapshot comparison_process_memory() noexcept;
struct ComparisonProcessResources {
    std::string_view platform="other",cpu_provider="unsupported",memory_provider="unsupported";
    std::uint64_t process_id=0;
    std::optional<std::uint64_t> cpu_first_ns,cpu_last_ns;
    ComparisonMemorySnapshot before_process,after_eof_drain_before_report;
    QJsonObject cpu_report() const;
    QJsonObject report() const;
};
ComparisonProcessResources comparison_process_resources() noexcept;
std::optional<std::uint64_t> comparison_process_cpu_ns() noexcept;
