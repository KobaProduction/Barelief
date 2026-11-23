#pragma once
#include <dataflow_runtime/numeric_operation.h>
#include <memory>

namespace dsp_graph_adapters {
class ClassicalModelProvider;
// Optional synchronous desktop service for TempogramSequence rows. The caller
// keeps all work alive until execute returns, including on failure.
class TempogramRowExecutor {
public:
    using Task=bool (*)(void*,std::size_t) noexcept;
    static constexpr std::size_t max_participants=4;
    virtual ~TempogramRowExecutor()=default;
    // This count remains fixed for the lifetime of the executor.
    virtual std::size_t participants() const noexcept=0;
    // Invoke every index once, including the caller's index zero, then join.
    virtual bool execute(void*,Task) const noexcept=0;
};
// Optional diagnostic observer on the calling thread of one serial batch.
// Both calls follow real numerical rows. The first is emitted only when
// additional rows remain, so a composition can coordinate their execution.
class TempogramBatchObserver {
public:
    virtual ~TempogramBatchObserver()=default;
    virtual void first_row() noexcept=0;
    virtual void last_row() noexcept=0;
};
struct DspOperationFactoryOptions {
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory> fallback;
    std::shared_ptr<const ClassicalModelProvider> models;
    std::shared_ptr<const TempogramRowExecutor> tempogram_rows={};
};
// Composition port: common numerical operations, source sequences, then the
// injected optional factory. No graph executor or platform/model I/O lives here.
std::shared_ptr<const dataflow_runtime::NumericOperationFactory>
make_dsp_operation_factory(DspOperationFactoryOptions={});
std::shared_ptr<const dataflow_runtime::NumericOperationFactory> observe_tempogram_batches(
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory>,domain::NodeId,std::shared_ptr<TempogramBatchObserver>);
}
