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
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> gist_fourier,
    std::shared_ptr<const mir_fourier::NativeFourierService> librosa_fourier,
    std::shared_ptr<const mir_native_runtime::Registry>& output) {
    if(!librosa_fourier)
        return {mir_native_runtime::Code::InvalidArgument,{},"native Librosa Fourier provider is required"};
    const auto& resampler=desktop_resampling::soxr_backend_factory();
    auto additional=mir_librosa_native::registrations(librosa_fourier,&resampler);
    append(additional,mir_libfmp_native::registrations());
    append(additional,mir_e_native::registrations(std::move(librosa_fourier)));
#if defined(BARELIEF_MIR_WITH_ESSENTIA)
    append(additional,essentia_reference_registrations(make_essentia_reference_factory({gist_fourier})));
#endif
    return make_classical_registry(std::move(gist_fourier),output,additional);
}
mir_native_runtime::Error make_reference_registry(std::shared_ptr<const mir_native_runtime::Registry>& output) {
    try {
        return make_reference_registry(desktop_fourier::make_native_kiss_backend(1u<<20),
            mir_fourier::make_pocketfft_native_service(1u<<24),output);
    }catch(const std::bad_alloc&){return {mir_native_runtime::Code::AllocationFailure,{},"native provider allocation failed"};}
}
}
