#include "mir_test_cases.h"
// SPDX-License-Identifier: AGPL-3.0-or-later
#include <dsp_kernels/prepared_resampler.h>
#include <mir_native_execution/reference_registry.h>
#include <mir_classical_ports/gist/WindowFunctions.h>
#include <mir_classical_ports/rubber_band/moving_median.h>
#include <mir_reference_ports/fftsg_backend.h>
#include <mir_silvet_ports/source_resampler.h>
#include <native_kiss_backend.h>
#include <native_pocketfft_service.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <numbers>

namespace {
using namespace dsp_kernels;
namespace rt=mir_native_runtime;
std::size_t allocations=0;
void check(bool ok,const char* reason) {
    if(ok)return;
    std::fprintf(stderr,"MIR shared reuse: %s\n",reason);
    std::abort();
}
template<class T> bool raw_equal(T left,T right) {
    return std::bit_cast<std::array<std::byte,sizeof(T)>>(left)==std::bit_cast<std::array<std::byte,sizeof(T)>>(right);
}
template<class T>
T original_window(int kind,int i,int size) {
    const auto ratio=T(i)/T(size-1);
    const double phase=(2.*std::numbers::pi)*ratio;
    if(kind==0)return T(.5*(1-std::cos(phase)));
    if(kind==1)return T(.54-.46*std::cos(phase));
    return T(.42-.5*std::cos(phase)+.08*std::cos((4.*std::numbers::pi)*ratio));
}
template<class T> void gist_windows() {
    using namespace mir_classical_ports::gist;
    constexpr std::array kinds{HanningWindow,HammingWindow,BlackmanWindow};
    for(std::size_t method=0;method<kinds.size();++method){
        const auto type=kinds[method];
        check(WindowFunctions<T>::createWindow(0,type).empty(),"empty Gist window");
        check(std::isnan(WindowFunctions<T>::createWindow(1,type).front()),"source singleton IEEE result");
        for(int size:{9,10,1536}){
            const auto actual=WindowFunctions<T>::createWindow(size,type);
            for(int i=0;i<size;++i)
                check(raw_equal(actual[i],original_window<T>(int(method),i,size)),"source ratio/cosine/cast order");
        }
    }
}
template<class T> void lower_median() {
    mir_classical_ports::rubber_band::MovingMedian<T> stage(4);
    stage.push(T(4));
    check(stage.get()==T(4),"warm-up uses one value");
    stage.push(T(2));
    check(stage.get()==T(2),"even warm-up uses lower midpoint");
    stage.push(std::numeric_limits<T>::quiet_NaN());
    stage.push(std::numeric_limits<T>::infinity());
    check(stage.get()==T(2),"NaN becomes zero; infinite sample is ordered");
    stage.push(T(8));
    check(stage.get()==T(2),"drop oldest before insertion");
    stage.reset();
    stage.push(T(9));
    check(stage.get()==T(9),"source reset starts a new warm-up");
}
void fftsg_profiles() {
    constexpr FourierBackendRequest request{128,FourierBackendTransform::RealForward};
    const auto& factory=mir_fourier::fftsg64_backend_factory();
    FourierBackendResources bounds;
    check(factory.query64(request,bounds) && !factory.query(request,bounds),"FFTSG has Double profile only");
    PreparedFourierBackend plan;
    check(plan.prepare64(request,factory) && plan.supports_ieee64(),"prepare native Double FFTSG");
    std::array<double,128> input{};
    std::array<double,130> output{};
    input[0]=1.+std::ldexp(1.,-40);
    check(plan.process(input,output),"finite Double impulse");
    for(std::size_t i=0;i<output.size();i+=2)check(output[i]==input[0] && output[i+1]==0.,"ordered DC, Nyquist and Double mantissa");
    const auto preserved=output;
    input[2]=std::numeric_limits<double>::quiet_NaN();
    check(!plan.process(input,output) && output==preserved,"finite path rejects atomically");
    auto clone=plan;
    check(clone.state_compatible(plan) && clone.process_ieee(input,output),"explicit IEEE plan after cold clone");
    check(std::any_of(output.begin(),output.end(),[](double x){return std::isnan(x);}),"nonfinite source class retained");
}

constexpr ResamplerStream64Config rates{48000,44100};
std::array<double,703> tones() {
    constexpr std::array frequency{151.,263.,401.,598.,829.,1211.};
    std::array<double,703> result{};
    for(std::size_t n=0;n<result.size();++n){
        const double time=double(n)/rates.input_rate;
        for(auto f:frequency)result[n]+=.07*std::sin(2.*std::numbers::pi*(f*time+151.*time*time));
    }
    return result;
}
void stream_state() {
    const auto factory=mir_silvet_ports::cq::source_resampler_factory(100,.02);
    PreparedResampler stage;
    ResamplerResources bound;
    check(PreparedResampler::stream64_resource_requirements(rates,*factory,bound),"typed stream resources");
    check(stage.prepare_stream64(rates,*factory) && stage.resources().owned_bytes==bound.owned_bytes,"actual prepared resources");
    check(stage.output_rate()==44100 && stage.stream64_latency()>0,"source output clock and latency");
    const auto input=tones();
    std::array<double,703> left{},right{};
    std::size_t first=0,a=0,b=0;
    check(stage.process_stream64(std::span(input).first(271),left,first),"prime noninteger source phase");
    auto clone=stage;
    const auto before=allocations;
    const auto tail=std::span(input).subspan(271);
    check(stage.process_stream64(tail,left,a) && clone.process_stream64(tail,right,b),"prepared and cloned continuation");
    check(a==b && std::equal(left.begin(),left.begin()+a,right.begin()),"clone retains Double queue and phase");
    check(stage.process_stream64({},right,b) && b==0,"empty packet has no synthetic output");
    stage.reset();
    check(stage.produced()==0 && stage.copy_state_from(clone),"copy compatible typed stream state");
    check(allocations==before,"stream process/empty/reset/state copy allocate nothing");
}
void preserve_float_stream() {
    PreparedResampler stage;
    const std::array input{.1f,.2f,.3f,.4f};
    std::vector<float> output(PreparedResampler::maximum_output(input.size(),48000,48000));
    std::size_t written=0;
    check(stage.prepare({ResamplerMode::Bypass,48000,48000,1,5}),"legacy Float32 bypass remains available");
    check(stage.process(input,input.size(),input.size(),output,output.size(),written) && written==input.size() &&
        std::equal(input.begin(),input.end(),output.begin()),"legacy Float32 bypass output and count");
    std::array<double,4> unprepared{};
    check(!stage.process_stream64({},unprepared,written) && written==0,"typed source profile requires its own preparation");
}
std::shared_ptr<const rt::Registry> reference_registry() {
    std::shared_ptr<const rt::Registry> registry;
    check(mir_native_execution::make_reference_registry(mir_fourier::make_native_kiss_backend(1u<<20),
        mir_fourier::make_pocketfft_native_service(1u<<20),registry).code==rt::Code::Ok,"actual opt-in composition");
    return registry;
}
#if defined(BARELIEF_MIR_WITH_ESSENTIA)
void essentia_admission() {
    auto registry=reference_registry();
    rt::Session session;
    constexpr std::array restored{"mir.essentia.multi_pitch_klapuri","mir.essentia.pitch_yin_probabilistic",
                              "mir.essentia.pitch_yin_probabilities","mir.essentia.nnls_chroma"};
    for(const auto* kind:restored)
        check(registry->open(kind,{}, {4096,16384,32},session).code==rt::Code::Ok,"source-domain corrected Essentia kind opens");
    check(registry->open("mir.essentia.pitch_yin_probabilities_hmm",{}, {4096,16384,32},session).code==rt::Code::Ok,
        "standalone Essentia HMM remains executable");
}
#endif
class TestWindowResampler final : public ResamplerBackendFactory {
    std::unique_ptr<ResamplerBackend> prepare(const ResamplerConfig&) const override { return {}; }
};

void reference_provider_ownership() {
    auto registry = reference_registry();
    const auto original = registry;
    const auto gist = mir_fourier::make_native_kiss_backend(1u<<20);
    const auto fourier = mir_fourier::make_pocketfft_native_service(1u<<20);
    check(mir_native_execution::make_reference_registry({gist, fourier, {}}, registry).code == rt::Code::InvalidArgument,
          "registry refuses a missing window resampler");
    check(registry == original, "provider refusal must preserve the active registry");
    auto resampler = std::make_shared<TestWindowResampler>();
    std::weak_ptr<const ResamplerBackendFactory> registered = resampler;
    check(mir_native_execution::make_reference_registry({gist, fourier, resampler}, registry).code == rt::Code::Ok,
          "registry accepts explicitly selected SDK providers");
    resampler.reset();
    check(!registered.expired(), "registry owns its selected window resampler");
    registry.reset();
    check(registered.expired(), "registry releases its providers");
}

const rt::Value& value(const rt::Result& result,std::string_view name) {
    check(result.error.code==rt::Code::Ok,"typed stage succeeds");
    for(const auto& output:result.outputs)if(output.name==name)return output.value;
    std::abort();
}
void registered_silvet_packet(rt::Session& session,mir_silvet_ports::cq::Resampler& source_stage,
                               std::span<const double> samples) {
    const std::array packet{rt::NamedValue{"samples",rt::Float64Vector(samples.begin(),samples.end())}};
    const auto result=session.execute(packet,rt::Event::Continue);
    const auto expected=source_stage.process(samples.data(),int(samples.size()));
    check(std::get<rt::Float64Vector>(value(result,"samples"))==expected,"registered Double packet and retained phase");
    check(std::get<std::int32_t>(value(result,"latency"))==source_stage.getLatency(),"source output latency");
}
void registered_silvet_stream() {
    auto registry=reference_registry();
    rt::Session stream;
    const rt::Settings settings{{"sourceRate",std::int64_t(rates.input_rate)},{"targetRate",std::int64_t(rates.output_rate)}};
    check(registry->open("mir.silvet.resampler",settings,{4096,16384,32},stream).code==rt::Code::Ok,"open existing resampler");
    mir_silvet_ports::cq::Resampler inspected(rates.input_rate,rates.output_rate);
    const auto input=tones();
    registered_silvet_packet(stream,inspected,std::span(input).first(271));
    registered_silvet_packet(stream,inspected,std::span(input).subspan(271,0));
    registered_silvet_packet(stream,inspected,std::span(input).subspan(271));
    check(stream.reset_native().code==rt::Code::InvalidArgument,"native reset remains unsupported");
    auto eof=stream.execute({},rt::Event::EndOfStream);
    check(eof.error.code==rt::Code::Ok && eof.outputs.empty(),"native EOF has no implicit flush");
}
}
void* operator new(std::size_t size) {
    ++allocations;
    if(auto* ptr=std::malloc(size?size:1))return ptr;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete[](void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
void operator delete[](void* p,std::size_t) noexcept {std::free(p);}

int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--source-window-and-lower-median", [] { gist_windows<float>(); gist_windows<double>(); lower_median<float>(); lower_median<double>(); }},
        {"--fftsg-profiles", [] { fftsg_profiles(); }},
        {"--source-resampler-state", [] { stream_state(); preserve_float_stream(); }},
        {"--silvet-registered-stream", [] { registered_silvet_stream(); }},
        {"--reference-provider-ownership", [] { reference_provider_ownership(); }},
#if defined(BARELIEF_MIR_WITH_ESSENTIA)
        {"--essentia-tool-admission", [] { essentia_admission(); }},
#endif
    });
}
