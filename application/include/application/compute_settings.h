#pragma once
namespace pipeline {
// Compute capacity excludes the coordinator and GUI. Backend computing participants
// consume this same budget; the initial bounded profile requires one per task.
inline constexpr unsigned DefaultComputeWorkers=4;
inline constexpr unsigned MaximumComputeWorkers=16;
constexpr bool valid_compute_workers(unsigned value) noexcept {
    return value>=1 && value<=MaximumComputeWorkers;
}
}
