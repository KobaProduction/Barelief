#pragma once
#include "streaming_timing_adapter.h"
#include <rhythm_replay/replay.h>
#include <dataflow_runtime/runtime.h>

namespace rhythm_replay::detail {
// Private test adapter. Default measured CLI uses no hooks. The fixture is
// consumed cold; its ClockSource owner remains pinned by the functional port.
// It cannot substitute the Session ledger or dependency resolver.
struct StreamingRunHooks {
    const StreamingClockFixture* clock_fixture=nullptr;
    void (*prepared)(void*,const dataflow_runtime::PreparedGraph&,dataflow_runtime::RuntimeContext&)=nullptr;
    void (*output)(void*,const dataflow_runtime::NumericPortFrameView&)=nullptr;
    void (*hot_begin)(void*) noexcept=nullptr;
    void (*hot_end)(void*) noexcept=nullptr;
    void* user=nullptr;
};
Result run_streaming_for_test(const Options&,const StreamingRunHooks&);
}
