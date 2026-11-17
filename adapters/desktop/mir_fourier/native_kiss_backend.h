#pragma once
#include <mir_reference_ports/native_fourier_backend.h>

namespace mir_fourier {
// Local prefixed KISS FFT130 sources are reused, not an installed MIR runtime.
// The caller supplies a resource limit; no power-of-two or fixed 16384 bound
// is imposed. Real transforms require even N>=2; complex transforms N>=1.
// Counts above the original KISS int domain or overflowing storage reject.
// Real plan sizing additionally requires N/2<=INT_MAX/3 because its unchanged
// vendor allocator computes signed (N/2)*3. Unsafe requests reject atomically.
// Forward is raw; inverse includes exactly one 1/N, matching the common API.
std::shared_ptr<const NativeFourierBackendFactory> make_native_kiss_backend(std::size_t maximum_samples);
}
