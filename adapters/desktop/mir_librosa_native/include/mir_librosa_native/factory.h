// SPDX-License-Identifier: ISC
#pragma once
#include <mir_librosa_ports/native.h>
#include <mir_native_runtime/registry.h>
namespace mir_librosa_native {
// Explicit cold composition. Resampling is injected; this target never links LGPL.
std::shared_ptr<const mir_native_runtime::Factory> make_factory(mir_librosa_ports::FourierService,
                                                                const dsp_kernels::ResamplerBackendFactory *);
std::vector<mir_native_runtime::Registration> registrations(mir_librosa_ports::FourierService,
                                                            const dsp_kernels::ResamplerBackendFactory *);
} // namespace mir_librosa_native
