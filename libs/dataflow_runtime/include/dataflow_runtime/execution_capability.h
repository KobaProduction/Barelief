#pragma once
#include <domain/graph/processing_model.h>
#include <cstddef>
#include <string_view>

namespace dataflow_runtime {
struct NumericOperationPolicy;
enum class ExecutionClass { Pure, OrderedStream, IndependentWindow, Source, Join, Sink };
enum class ExecutionReadSide { QuiescentExclusive, Staged };
enum class ExecutionWorkspace { ExclusiveNode, PerInvocation };
enum class ExecutionThreadAffinity { AnyWorker, FixedLane, Unknown };
// This describes invocation ownership, not a claim that a kernel is reentrant.
// Zero emissions/pending inputs require graph/profile derivation at Prepare.
// Zero participants means unknown and cannot enter a bounded worker profile.
struct ExecutionCapability {
    ExecutionClass work=ExecutionClass::OrderedStream;
    ExecutionReadSide read_side=ExecutionReadSide::QuiescentExclusive;
    ExecutionWorkspace workspace=ExecutionWorkspace::ExclusiveNode;
    ExecutionThreadAffinity affinity=ExecutionThreadAffinity::Unknown;
    std::size_t backend_participants=0,max_emissions=0,max_pending_inputs=0;
    bool independent_invocations=false;
    // Diagnostic literals have process lifetime; this view never owns task data.
    std::string_view serial_reason="binding has no declared execution capability";
    bool operator==(const ExecutionCapability&) const=default;
};
ExecutionCapability execution_capability(domain::ProcessingOperation) noexcept;
ExecutionCapability execution_capability(const NumericOperationPolicy&) noexcept;
// Ordered streams may run in a worker under their exclusive strand lease.
// independent_invocations only authorizes additional disjoint workspaces.
// This profile supports one computing participant per task. Internal pools are
// refused until their participants can acquire the same scheduler permits.
bool execution_parallel_compatible(const ExecutionCapability&,std::size_t computing_workers) noexcept;
}
