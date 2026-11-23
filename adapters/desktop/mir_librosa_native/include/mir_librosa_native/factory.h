// SPDX-License-Identifier: ISC
#pragma once
#include <mir_librosa_ports/native.h>
#include <mir_native_runtime/registry.h>
namespace mir_librosa_native {
using ResamplerFactory = std::shared_ptr<const dsp_kernels::ResamplerBackendFactory>;
// Explicit cold composition. Resampling is injected; this target never links LGPL.
std::shared_ptr<const mir_native_runtime::Factory> make_factory(mir_librosa_ports::FourierService,
                                                                ResamplerFactory);
std::vector<mir_native_runtime::Registration> registrations(mir_librosa_ports::FourierService,
                                                            ResamplerFactory);
} // namespace mir_librosa_native
