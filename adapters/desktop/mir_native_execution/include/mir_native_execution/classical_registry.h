// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/native_fourier_backend.h>
namespace mir_native_execution {
// Exact four source-family catalogues (groups1-6). Every created session keeps
// its source geometry/lifetime; sharing a plan factory does not share state.
mir_native_runtime::Error make_classical_registry(
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory>,
    std::shared_ptr<const mir_native_runtime::Registry>&,
    std::span<const mir_native_runtime::Registration> additional={});
}
