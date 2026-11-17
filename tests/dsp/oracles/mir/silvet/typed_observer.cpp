// SPDX-License-Identifier: GPL-2.0-or-later
// Same whole-source capture contract, executed through actual native Registry/Session.
#include <mir_native_execution/reference_registry.h>
#include <native_kiss_backend.h>
#include "mir_silvet_ports/pipeline.h"
#include "native_pocketfft_service.h"
#include "observer_case.h"
#include <array>
#include <iostream>
namespace {
namespace rt=mir_native_runtime;
using namespace mir_e_test;
void ok(const rt::Error& error) {if (error.code!=rt::Code::Ok) throw std::runtime_error(error.source_class+": "+error.message);}
const rt::EventGroups& features(const rt::Result& result) {
    ok(result.error);
    if (result.outputs.size()!=1 || result.outputs[0].name!="features") throw std::runtime_error("typed feature output contract");
    return std::get<rt::EventGroups>(result.outputs[0].value);
}
int source_hop(const Request& request,const std::shared_ptr<const mir_fourier::NativeFourierService>& service) {
    mir_silvet_ports::Pipeline geometry(request.rate,service);
    geometry.setParameter("mode",request.variant=="live"?0.f:1.f);
    for (const auto& [name,parameter]:request.parameters) geometry.setParameter(name,parameter);
    if (!geometry.initialise(1,request.block,request.block)) throw std::runtime_error("source descriptor geometry rejection");
    return geometry.source_column_hop();
}
struct ObserverProfile {bool silvet;int step;std::string kind;std::size_t outputs;};
ObserverProfile profile(const Request& r) {
    bool silvet=r.variant=="live" || r.variant=="hq";
    int step=r.step;
    if (step<=0) step=silvet?int(r.block):2048;
    if (silvet) return {true,step,"mir.silvet.pipeline",7};
    if (r.variant=="chordino") return {false,step,"mir.nnls_chroma.chordino_pcm",4};
    if (r.variant=="tuning") return {false,step,"mir.nnls_chroma.tuning_pcm",2};
    return {false,step,"mir.nnls_chroma.pcm",6};
}
rt::Settings source_settings(const Request& r,int step) {
    rt::Settings settings{{"sampleRate",float(r.rate)},{"block",std::int64_t(r.block)},{"step",std::int64_t(step)},{"mode",r.variant=="live"?0.f:1.f}};
    for (const auto& [name,parameter]:r.parameters) settings[name]=parameter;
    return settings;
}

int execute(const Request& r) {
    const auto p=profile(r);
    auto service=mir_fourier::make_pocketfft_native_service(1u<<20);
    std::shared_ptr<const rt::Registry> registry;
    ok(mir_native_execution::make_reference_registry(mir_fourier::make_native_kiss_backend(1u<<20),service,registry));
    rt::Session session;ok(registry->open(p.kind,source_settings(r,p.step),{1u<<24,1u<<28,32},session));
    std::vector<EventColumns> events(p.outputs);CallGroups groups;
    int calls=feed(r,p.step,[&](auto& pcm,auto time,int call) {
        if (call==r.reset_at) ok(session.reset_native());
        const std::array values{rt::NamedValue{"pcm",pcm},rt::NamedValue{"timestampSec",time.sec},rt::NamedValue{"timestampNsec",time.nsec}};
        auto result=session.execute(values,rt::Event::Continue);append(events,features(result),call,&groups);
    });
    auto remaining=session.execute({},rt::Event::EndOfStream);append(events,features(remaining),-1,&groups);
    write(r,metadata(r,p.silvet?source_hop(r,service):62),events,calls,p.step,&groups);return 0;
}
}
int main(int argc,char** argv) {
    try {return execute(mir_e_test::request(argc,argv));}
    catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 21;}
}
