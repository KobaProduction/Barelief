#pragma once
#include <dataflow_runtime/numeric_operation.h>
#include <mir_reference_ports/source_catalogue.h>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace mir_graph_adapters {
struct OperationPlacement;
using OperationDefault = bool (*)(std::string_view, const OperationPlacement&, domain::ConfiguredProcessingNode&);
struct OperationRegistration {
    mir_reference_ports::SourceLibrary library;
    std::string kind;
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory> factory;
    std::string_view display_name_key = "Source operation (%1)";
    OperationDefault placement_default = nullptr;
    bool musical_analysis = false;
    std::span<const domain::ParameterDescriptor> editable_parameters{};
};
std::string_view registration_source_slug(const OperationRegistration&) noexcept;
struct MirOperationFactoryOptions {
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory> fallback;
    std::vector<OperationRegistration> registrations;
};
// Cold, explicit composition over the existing operation/executor protocol.
// Every exact kind has one owner; unknown kinds go to the explicit fallback.
// Registered-but-invalid operations never fall through to another algorithm.
// Source catalogue membership grants no capability. No models, upstream
// libraries, subprocesses, parameters or runtime budgets are loaded here.
// Failure preserves output. Descriptors retain their family factory identity.
signal_contracts::Status make_mir_operation_factory(MirOperationFactoryOptions,
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory>& output);
}
