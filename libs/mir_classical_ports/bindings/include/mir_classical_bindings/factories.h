// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_runtime/registry.h>
#include <mir_reference_ports/native_fourier_backend.h>
namespace mir_classical_bindings {
// Each exact-kind family is separately installable. These are cold native
// source sessions; no PreparedNumericOperation/hot-memory promise is implied.
std::vector<mir_native_runtime::Registration> aubio_registrations();
std::vector<mir_native_runtime::Registration> gist_registrations(std::shared_ptr<const mir_fourier::NativeFourierBackendFactory>);
std::vector<mir_native_runtime::Registration> libxtract_registrations();
std::vector<mir_native_runtime::Registration> rubber_band_registrations();
}
