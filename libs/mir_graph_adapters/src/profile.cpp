#include <mir_graph_adapters/profile.h>
#include <utility>

namespace mir_graph_adapters {
signal_contracts::Status install_mir_operations(dataflow_runtime::NumericRuntimeProfile& profile,
    std::vector<OperationRegistration> registrations) {
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory> next;
    const auto status=make_mir_operation_factory({profile.operation_factory,std::move(registrations)},next);
    if (status!=signal_contracts::Status::ok) return status;
    profile.operation_factory=std::move(next);
    return signal_contracts::Status::ok;
}
}
