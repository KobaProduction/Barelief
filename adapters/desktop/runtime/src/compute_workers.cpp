#include <desktop/compute_workers.h>
#include "numeric_ready_workers.h"
#include <algorithm>

namespace desktop {
struct ComputeWorkers::Impl {
    pipeline::numeric_engine_detail::NumericReadyWorkers workers{[]{}};
    unsigned count;
    explicit Impl(unsigned value):count(value){workers.start(value);}
};
ComputeWorkers::ComputeWorkers(unsigned count):impl_(std::make_unique<Impl>(count)){}
ComputeWorkers::~ComputeWorkers()=default;
bool ComputeWorkers::initialize_current_thread() noexcept {return pipeline::numeric_engine_detail::initialize_numeric_thread();}
const char* ComputeWorkers::environment_description() noexcept {
#if defined(_M_X64) || defined(__SSE__) || (defined(_M_IX86_FP) && _M_IX86_FP>=1)
    return "FE_DFL_ENV; FE_TONEAREST verified; SSE FTZ/DAZ disabled";
#else
    return "FE_DFL_ENV; FE_TONEAREST verified; platform default subnormal mode";
#endif
}
void ComputeWorkers::ready(dataflow_runtime::ReadyTaskQueue& queue) noexcept {impl_->workers.ready(queue);}
void ComputeWorkers::completed() noexcept {impl_->workers.completed();}
std::uint64_t ComputeWorkers::completions(){return impl_->workers.completions();}
bool ComputeWorkers::wait_after(std::uint64_t prior,std::chrono::steady_clock::time_point until){
    const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(until-std::chrono::steady_clock::now()).count();
    return impl_->workers.wait_after(prior,QDeadlineTimer(std::max<qint64>(0,remaining)));
}
std::size_t ComputeWorkers::reserved_bytes() const noexcept {
    return sizeof(*this)+sizeof(Impl)+impl_->count*(pipeline::numeric_engine_detail::NumericReadyWorkers::stack_bytes+64*1024);
}
void ComputeWorkers::stop() noexcept {impl_->workers.stop();}
}
