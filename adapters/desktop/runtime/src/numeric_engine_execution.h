#pragma once
#include <pipeline/numeric_engine.h>
#include <desktop/numeric_frame_profile.h>
#include <dataflow_runtime/runtime.h>
#include <QTimer>
#include <core/performance.h>
#include <chrono>
#include <mutex>

namespace pipeline::numeric_engine_detail {
using graph_core::frames::Status;
// Coordinate storage across both axes is charged to frame metadata. Async
// arenas must reserve this complete admitted ceiling, including descriptions.
inline constexpr auto history_coordinate_bytes=::desktop::numeric_profile::history_coordinate_bytes;
inline constexpr auto frame_limits=::desktop::numeric_profile::frame_limits;
inline std::uint64_t steady_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline QString failure(Status status) {return QStringLiteral("Numeric processing refused (%1)").arg(int(status));}
// One execution boundary serializes graph replacement, ingress and delivery state.
// Its mutex must cover all synchronous borrowed callbacks, never consumer calls.
struct ExecutionBoundary {
    enum class Hold : unsigned {Command=1,Graph=2,Shutdown=8,ComputeUnavailable=16};
    NumericEngine& owner;
    mutable std::mutex mutex;
    EngineSnapshot state;
    dataflow_runtime::GraphExecutor executor;
    ExecutionBoundary(NumericEngine& owner,const dataflow_runtime::NumericRuntimeProfile& profile):owner(owner),executor(profile){}
    bool admission_closed() const noexcept {return admission_holds!=0;}
#if BARELIEF_DEV_TELEMETRY
    unsigned admission_hold_mask() const noexcept {return admission_holds;}
#endif
    void hold(Hold reason) noexcept {admission_holds|=unsigned(reason);}
    void release(Hold reason) noexcept {admission_holds&=~unsigned(reason);}
private:
    unsigned admission_holds=0; // Access only under mutex.
};
}
