// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/essentia/native_processor.h>
namespace mir_native_execution {
// Exact locally implemented full methods and reusable selected source stages.
// All callbacks are synchronous cold/batch; no prepared hot-path claim.
std::shared_ptr<const mir_native_runtime::Factory> make_essentia_reference_factory(
    mir_reference_ports::essentia::ExecutionOptions);
std::vector<mir_native_runtime::Registration> essentia_reference_registrations(
    std::shared_ptr<const mir_native_runtime::Factory>);
}
