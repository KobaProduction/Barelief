// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_native_execution/reference_registry.h>
#include <mir_librosa_native/factory.h>
#include <mir_libfmp_native/factory.h>
#include <mir_silvet_chordino/factory.h>
#if defined(BARELIEF_MIR_WITH_ESSENTIA)
#include <mir_native_execution/essentia_factory.h>
#endif
#include <iterator>
#include <new>
#include <kiss_backend.h>
#include <native_pocketfft_service.h>
#include <soxr_backend.h>

namespace mir_native_execution {
namespace {
using Registrations=std::vector<mir_native_runtime::Registration>;
void append(Registrations& entries,Registrations additional) {
    entries.insert(entries.end(),std::make_move_iterator(additional.begin()),std::make_move_iterator(additional.end()));
}
}
mir_native_runtime::Error make_reference_registry(
    ReferenceProviders providers, std::shared_ptr<const mir_native_runtime::Registry>& output) {
    using mir_native_runtime::Code;
    if (!providers.gist_fourier)
        return {Code::InvalidArgument, {}, "native Gist Fourier provider is required"};
    if (!providers.librosa_fourier)
        return {Code::InvalidArgument, {}, "native Librosa Fourier provider is required"};
    if (!providers.window_resampler)
        return {Code::InvalidArgument, {}, "native Librosa resampler is required"};
    try {
        auto additional = mir_librosa_native::registrations(providers.librosa_fourier,
                                                             std::move(providers.window_resampler));
        append(additional, mir_libfmp_native::registrations());
        append(additional, mir_e_native::registrations(std::move(providers.librosa_fourier)));
#if defined(BARELIEF_MIR_WITH_ESSENTIA)
        append(additional, essentia_reference_registrations(make_essentia_reference_factory({providers.gist_fourier})));
#endif
        return make_classical_registry(std::move(providers.gist_fourier), output, additional);
    } catch (const std::bad_alloc&) {
        return {Code::AllocationFailure, {}, "native provider allocation failed"};
    }
}
mir_native_runtime::Error make_reference_registry(
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> gist_fourier,
    std::shared_ptr<const mir_fourier::NativeFourierService> librosa_fourier,
    std::shared_ptr<const mir_native_runtime::Registry>& output) {
    // The stock SDK factory has static lifetime. The registry owns any
    // nonstatic factory supplied through ReferenceProviders.
    mir_librosa_native::ResamplerFactory resampler(
        mir_librosa_native::ResamplerFactory{}, &desktop_resampling::soxr_backend_factory());
    return make_reference_registry({std::move(gist_fourier), std::move(librosa_fourier), std::move(resampler)}, output);
}
mir_native_runtime::Error make_reference_registry(std::shared_ptr<const mir_native_runtime::Registry>& output) {
    try {
        return make_reference_registry(desktop_fourier::make_native_kiss_backend(1u<<20),
            mir_fourier::make_pocketfft_native_service(1u<<24),output);
    }catch(const std::bad_alloc&){return {mir_native_runtime::Code::AllocationFailure,{},"native provider allocation failed"};}
}
}
