#pragma once
#include "mir_reference_ports/native_fourier_backend.h"

namespace mir_essentia_native::standard {
using NativeProvider = std::shared_ptr<const mir_fourier::NativeFourierBackendFactory>;
extern thread_local NativeProvider construction_provider;

// The source constructors create their child stages through a local factory.
// This scoped construction context forwards an explicitly supplied dependency;
// each resulting FFT stage owns its shared provider and its independent plan.
class NativeProviderScope {
    NativeProvider previous_;
public:
    explicit NativeProviderScope(NativeProvider provider)
        : previous_(construction_provider) {
        construction_provider = std::move(provider);
    }
    ~NativeProviderScope() { construction_provider = std::move(previous_); }
    NativeProviderScope(const NativeProviderScope&) = delete;
    NativeProviderScope& operator=(const NativeProviderScope&) = delete;
};
}
