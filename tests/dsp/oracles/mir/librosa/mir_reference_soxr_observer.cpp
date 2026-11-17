// SPDX-License-Identifier: AGPL-3.0-or-later
// Test capture using the same registry composition as mir_reference_inspect.
#include "runtime_observer_io.h"
#include "source_probe.h"
#include <mir_native_execution/reference_registry.h>
#include <native_kiss_backend.h>
#include <native_pocketfft_service.h>
#include <soxr_backend.h>
#include <iostream>

namespace {
namespace rt=mir_native_runtime;
namespace observation=mir_d_runtime_observer;

int observe_registered(const observation::Invocation& invocation,
    const std::shared_ptr<const mir_fourier::NativeFourierService>& fourier) {
    std::shared_ptr<const rt::Registry> registry;
    auto error=mir_native_execution::make_reference_registry(mir_fourier::make_native_kiss_backend(1u<<20),fourier,registry);
    if(error.code!=rt::Code::Ok)return observation::status(invocation.prefix,error);
    rt::Session session;
    error=registry->open(invocation.kind,invocation.settings,{1u<<26,1u<<26,32},session);
    if(error.code!=rt::Code::Ok)return observation::status(invocation.prefix,error);
    const auto result=session.execute(invocation.inputs,rt::Event::BatchComplete);
    if(result.error.code==rt::Code::Ok)observation::outputs(invocation.prefix,result.outputs);
    return observation::status(invocation.prefix,result.error);
}

int observe_source(const observation::Invocation& invocation,
    const std::shared_ptr<const mir_fourier::NativeFourierService>& fourier) {
    const auto& resampler=desktop_resampling::soxr_backend_factory();
    auto outputs=observation::source_probe(invocation,fourier,&resampler);
    observation::outputs(invocation.prefix,outputs);
    return observation::status(invocation.prefix,{});
}

int observe(const observation::Invocation& invocation) {
    const auto fourier=mir_fourier::make_pocketfft_native_service(1u<<24);
    if(invocation.kind.starts_with("mir.librosa.__"))return observe_source(invocation,fourier);
    return observe_registered(invocation,fourier);
}
}

int main(int argc,char** argv) {
    try {
        return observe(observation::invocation(argc,argv));
    } catch(const std::exception& error) {
        std::cerr<<"ObserverError: "<<error.what()<<'\n';
        return 1;
    }
}
