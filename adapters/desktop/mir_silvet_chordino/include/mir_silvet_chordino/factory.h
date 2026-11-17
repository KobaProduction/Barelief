// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/native_fourier_service.h>
namespace mir_e_native {
// Explicit optional research composition. Never installed/linked by the MIT SDK.
std::vector<mir_native_runtime::Registration> registrations(std::shared_ptr<const mir_fourier::NativeFourierService>);
}
