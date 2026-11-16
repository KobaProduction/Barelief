// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <dsp_graph_adapters/factory.h>
#include <array>

struct ComparisonWorkerStorage {
    std::size_t object_bytes=0;
    std::size_t charged_bytes=0;
    std::array<std::size_t,dsp_graph_adapters::TempogramRowExecutor::max_participants-1> stack_reservations{};
};
struct ComparisonTempogramExecutor {
    std::shared_ptr<const dsp_graph_adapters::TempogramRowExecutor> rows;
    ComparisonWorkerStorage storage;
};
ComparisonTempogramExecutor make_comparison_tempogram_executor(std::size_t participants);
