#include "mir_test_cases.h"
// Affected integration checks: real family registry execution, source lifecycle,
// exact typed IEEE transport, and kernel state copies under an allocation trap.
#include <mir_classical_bindings/factories.h>
#include <mir_native_binding_support/typed_io.h>
#include <mir_classical_ports/aubio/pitch.h>
#include <native_kiss_backend.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
namespace {
std::size_t allocations=0;
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
using namespace mir_native_runtime;
Settings geometry(){return {{"frame_size",std::int32_t(64)},{"hop_size",std::int32_t(16)},{"sample_rate",std::int32_t(48000)}};}
Settings settings(const MethodDescription& d){
    auto result=geometry();if(d.library=="libxtract"){result["spectrum_size"]=std::int32_t(128);result["initialize_wavelet"]=true;}
    if(d.library=="rubber_band"){
        result["fft_size"]=std::int32_t(64);result["bin_count"]=std::int32_t(33);result["horizontal_filter_length"]=std::int32_t(5);
        result["horizontal_filter_lag"]=std::int32_t(2);result["vertical_filter_length"]=std::int32_t(3);result["harmonic_threshold"]=2.;result["percussive_threshold"]=2.;
    }
    return result;
}
Float64Vector lib_arguments(std::string_view kind){
    if(kind.ends_with("noisiness"))return {2.,4.};if(kind.ends_with("tonality"))return {-20.};if(kind.ends_with("flatness_db"))return {.5};
    if(kind.ends_with("hps"))return {4.};if(kind.ends_with("rolloff"))return {100.,85.};if(kind.ends_with("peak_spectrum"))return {100.,10.};
    if(kind.ends_with("harmonic_spectrum"))return {440.,.1};return {48000.};
}
Value input_value(const MethodDescription& d,const PortDescription& port){
    if(port.name=="argv")return lib_arguments(d.kind);
    std::size_t count=port.name=="pcm"?(d.library=="gist"?64:16):33;
    if(port.name=="data"){Float64Vector data(128,1.);for(std::size_t i=0;i<64;++i)data[64+i]=100.*i;return data;}
    if(port.type==ValueType::Float32)return .5f;
    if(port.type==ValueType::Float64Vector)return Float64Vector(count,port.name=="phase"?0.:1.);
    return Float32Vector(count,port.name=="phase"?0.f:port.name=="pcm"?.1f:1.f);
}
std::vector<NamedValue> inputs(const MethodDescription& d){std::vector<NamedValue> result;for(const auto& port:d.inputs)result.push_back({port.name,input_value(d,port)});return result;}
void execute_one(const Registry& registry,const MethodDescription& d){
    Session session;auto error=registry.open(d.kind,settings(d),{100000,100000,64},session);check(error.code==Code::Ok,"open exact registered source kind");
    auto data=inputs(d);auto event=d.mode==Mode::ContinuingStream?Event::Continue:Event::BatchComplete;auto first=session.execute(data,event);check(first.error.code==Code::Ok,"execute full registered source method");check(first.outputs.size()==d.outputs.size(),"whole declared output set");
    if(d.native_reset==NativeReset::DelegateOnly)check(session.reset_native().code==Code::Ok,"delegate source reset");
    else check(session.recreate().code==Code::Ok,"explicit source lifetime reconstruction");
    auto next=session.execute(data,event);check(next.error.code==Code::Ok,"source continues after lifecycle adapter");
    if(d.mode==Mode::ContinuingStream){auto eof=session.execute({},Event::EndOfStream);check(eof.error.code==Code::Ok && eof.outputs.empty(),"EOF has no fabricated source frame");}
}
void registered_execution(){
    auto entries=mir_classical_bindings::aubio_registrations();auto append=[&](auto extra){entries.insert(entries.end(),extra.begin(),extra.end());};
    append(mir_classical_bindings::gist_registrations(mir_fourier::make_native_kiss_backend(4096)));
    append(mir_classical_bindings::libxtract_registrations());append(mir_classical_bindings::rubber_band_registrations());
    std::shared_ptr<const Registry> registry;check(Registry::create(entries,registry).code==Code::Ok,"compose four independent families");
    const auto catalogue=registry->catalogue();
    for(const auto* kind:{"mir.aubio.pitch.yin","mir.gist.pipeline.float32","mir.libxtract.f0",
                          "mir.rubber_band.BinClassifier.float64"})
        check(std::any_of(catalogue.begin(),catalogue.end(),[&](const auto& method){return method.kind==kind;}),
              kind);
    for(const auto& method:catalogue)execute_one(*registry,method);
}
template<class T> struct TypedFixture {
    signal_contracts::NumericBufferContract contract;std::array<T,2> samples{};std::array<signal_contracts::PlaneLayout,1> planes{{{0,{sizeof(T),0}}}};
    dataflow_runtime::NumericOperationOutput output;
    TypedFixture(){
        contract.dtype=signal_contracts::dtype_of<T>();contract.shape.rank=signal_contracts::Rank::Vector;
       contract.shape.extents={signal_contracts::ExtentBounds{2,2},signal_contracts::ExtentBounds{1,1}};
        output.value={&contract,std::as_writable_bytes(std::span(samples)),planes,{2,1}};
    }
    dataflow_runtime::NumericOperationInput input(){return {0,output.value.view(),output.origin,signal_contracts::Status::ok,{}};}
};
constexpr signal_contracts::FrameLimits limits{1,16,1024,1024,128,128};
void double_ieee_transport(){
    namespace b=mir_native_binding_support;using signal_contracts::ValueDomain;using signal_contracts::Status;
    TypedFixture<double> fixture;std::array<double,2> values{1.+std::ldexp(1.,-40),std::bit_cast<double>(std::uint64_t(0x7ff8000000000031))};
    check(b::write_values<double>(fixture.output,values,2,1,{},limits,ValueDomain::AnyIeee)==Status::ok,"explicit Float64 IEEE publication");
    std::array<double,2> result{};auto input=fixture.input();check(b::read_values<double>(input,fixture.contract,result,limits,ValueDomain::AnyIeee)==Status::ok,"Float64 exact native read");
    check(std::bit_cast<std::uint64_t>(result[0])==std::bit_cast<std::uint64_t>(values[0]) && std::bit_cast<std::uint64_t>(result[1])==std::bit_cast<std::uint64_t>(values[1]),"Float64 mantissa and NaN payload preserved");
    check(b::read_values<double>(input,fixture.contract,result,limits,ValueDomain::FiniteOnly)!=Status::ok,"finite interface unchanged");
}
void finite_parameter_defaults(){
    const dataflow_runtime::NumericOperationNodeView node;double result=0.;double nan=std::numeric_limits<double>::quiet_NaN();
    check(!mir_native_binding_support::number_parameter<double>(node,"missing",nan,result),"finite default parameter policy applies to fallback too");
    check(mir_native_binding_support::number_parameter<double>(node,"missing",nan,result,signal_contracts::ValueDomain::AnyIeee) && std::isnan(result),"explicit IEEE fallback admitted");
}
void unsigned_transport(){
    TypedFixture<std::uint32_t> fixture;std::array<std::uint32_t,2> values{UINT32_MAX,0};
    check(mir_native_binding_support::write_values<std::uint32_t>(fixture.output,values,2,1,{},limits,signal_contracts::ValueDomain::AnyIeee)==signal_contracts::Status::ok,"native unsigned publication");
    std::array<std::uint32_t,2> result{};auto input=fixture.input();check(mir_native_binding_support::read_values<std::uint32_t>(input,fixture.contract,result,limits,signal_contracts::ValueDomain::AnyIeee)==signal_contracts::Status::ok && result==values,"UInt32 does not become signed or Float64");
    check(!mir_native_binding_support::disjoint_operation_buffers(std::span(&input,1),std::span(&fixture.output,1)),"public alias detection");
}
void kernel_copy(mir_classical_ports::aubio::PitchMethod method){
    using namespace mir_classical_ports::aubio;PitchKernel source(method,64,16,48000),destination(method,64,16,48000);
    std::vector<float> pcm(64),magnitude(33,1),phase(33);for(std::size_t i=0;i<pcm.size();++i)pcm[i]=.1f*std::sin(float(i)*.17f);
    auto step=[&](PitchKernel& p,float& out){return method==PitchMethod::Mcomb?p.process_spectrum(magnitude,phase,out):p.process_frame(pcm,out);};
    float a=0,b=0;check(step(source,a),"source stage advance");PitchKernel cold(source);auto before=allocations;
    check(destination.copy_state_from(source),"compatible deep state copy");check(step(source,a) && step(destination,b) && a==b,"copied analytical history continues");
    source.reconstruct();destination.reconstruct();check(step(source,a) && step(destination,b) && a==b,"explicit adapter restarts history");check(allocations==before,"kernel copy/process/reconstruct allocate nothing");
    std::size_t required=0;check(PitchKernel::required_bytes(method,64,16,48000,required) && required>=source.owned_bytes(),"source resource query covers owned payload");
}
void source_constructor_boundaries(){
    auto entries=mir_classical_bindings::aubio_registrations();auto factory=entries.front().factory;
    auto tss=factory->create("mir.aubio.tss",{{"frame_size",std::uint32_t(0)},{"hop_size",std::uint32_t(0)}});
    std::array<NamedValue,2> values{{{"magnitude",Float32Vector{1.f}},{"phase",Float32Vector{0.f}}}};
    auto output=tss->process(values,Event::Continue);check(output.size()==4 && std::get<Float32Vector>(output[0].value)==Float32Vector{0.f},"source TSS permits zero geometry without unrelated Fs");
    mir_classical_ports::aubio::PitchPipeline pitch("yin",64,16,48000);check(pitch.set_unit("Hertz")==0,"native Hertz alias admitted");
}
void source_schmitt_conversion_domain(){
    using namespace mir_classical_ports::aubio;float pitch=0;
    std::array<float,4> valid{-1.f,std::nextafter(-1.f,-2.f),0.f,std::nextafter(1.f,0.f)};
    check(schmitt_input_cast_defined(valid),"all representable source S16 truncations retained");
    std::array<float,1> undefined{1.f};check(!schmitt_input_cast_defined(undefined),"undefined positive S16 conversion rejected");
    undefined[0]=std::numeric_limits<float>::quiet_NaN();
    PitchPipeline stage("schmitt",64,1,48000),baseline(stage);pitch=123.f;
    check(!stage.process_hop(undefined,pitch) && pitch==123.f,"undefined source cast rejected atomically");
    std::array<float,1> valid_hop{.1f};float expected=0;
    check(stage.process_hop(valid_hop,pitch) && baseline.process_hop(valid_hop,expected) && pitch==expected,"rejected conversion leaves source history unchanged");
}
void kernel_states(){using M=mir_classical_ports::aubio::PitchMethod;for(auto method:{M::Schmitt,M::Fcomb,M::Mcomb,M::Yin,M::Yinfast,M::Yinfft,M::Specacf})kernel_copy(method);}
}
void* operator new(std::size_t count){++allocations;if(auto* p=std::malloc(count?count:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t count){return ::operator new(count);}
void operator delete(void* p) noexcept {std::free(p);}void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}void operator delete[](void* p,std::size_t) noexcept {std::free(p);}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--registered-method-lifecycle", [] { registered_execution(); }},
        {"--binding-dtypes-and-ieee", [] { double_ieee_transport(); finite_parameter_defaults(); unsigned_transport(); }},
        {"--pitch-state-and-source-admission", [] { source_constructor_boundaries(); source_schmitt_conversion_domain(); kernel_states(); }}
    });
}
