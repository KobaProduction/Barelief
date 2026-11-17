// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_native_execution/classical_registry.h>
#include <mir_classical_bindings/factories.h>
#include <iterator>
namespace mir_native_execution {
namespace {
using Registrations=std::vector<mir_native_runtime::Registration>;
void append(Registrations& target,Registrations source) {
    target.insert(target.end(),std::make_move_iterator(source.begin()),std::make_move_iterator(source.end()));
}
}
mir_native_runtime::Error make_classical_registry(
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> fourier,
    std::shared_ptr<const mir_native_runtime::Registry>& output,
    std::span<const mir_native_runtime::Registration> additional) {
    if(!fourier)return {mir_native_runtime::Code::InvalidArgument,{},"native Gist Fourier provider is required"};
    auto entries=mir_classical_bindings::aubio_registrations();
    append(entries,mir_classical_bindings::gist_registrations(std::move(fourier)));
    append(entries,mir_classical_bindings::libxtract_registrations());
    append(entries,mir_classical_bindings::rubber_band_registrations());
    entries.insert(entries.end(),additional.begin(),additional.end());
    return mir_native_runtime::Registry::create(entries,output);
}
}
