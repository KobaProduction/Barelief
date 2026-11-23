// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <mir_native_execution/classical_registry.h>
#include <mir_native_execution/reference_graph.h>
#include <mir_reference_ports/native_fourier_service.h>
#include <dsp_kernels/prepared_resampler.h>

namespace mir_native_execution {
struct ReferenceProviders {
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> gist_fourier;
    std::shared_ptr<const mir_fourier::NativeFourierService> librosa_fourier;
    std::shared_ptr<const dsp_kernels::ResamplerBackendFactory> window_resampler;
};
// Refusal preserves the current registry. The created registry owns its providers.
mir_native_runtime::Error make_reference_registry(
    ReferenceProviders providers, std::shared_ptr<const mir_native_runtime::Registry>& output);

// Opt-in desktop source composition. The Registry provides the existing typed
// sessions and owns the selected factories for their full lifetime.
mir_native_runtime::Error make_reference_registry(
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> gist_fourier,
    std::shared_ptr<const mir_fourier::NativeFourierService> librosa_fourier,
    std::shared_ptr<const mir_native_runtime::Registry>& output);
// Uses the same host-native Fourier providers as the opt-in command-line runner.
mir_native_runtime::Error make_reference_registry(std::shared_ptr<const mir_native_runtime::Registry>& output);
}
