#include "mir_test_cases.h"
#include <native_kiss_backend.h>
#include <kiss_backend.h>
#include <ooura_backend.h>
#include <dsp_kernels/dsp.h>
#include <mir_reference_ports/aubio_ooura.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <vector>

namespace {
using namespace dsp_kernels;
using namespace mir_fourier;
void check(bool value) {
    if(!value){std::fputs("MIR native Fourier assertion failed\n",stderr);std::abort();}
}
void near(float actual,double expected) {
    check(std::abs(double(actual)-expected)<=5e-5*(1+std::abs(expected)));
}
std::vector<float> complex_input(std::size_t n) {
    std::vector<float> values(2*n);
    for(std::size_t i=0;i<n;++i){values[2*i]=float(.2*std::sin(.37*double(i))+.03*double(i%3));values[2*i+1]=float(.1*std::cos(.21*double(i)));}
    return values;
}
std::vector<std::complex<double>> direct_dft(std::span<const float> input) {
    const auto n=input.size()/2;std::vector<std::complex<double>> result(n);
    for(std::size_t k=0;k<n;++k)for(std::size_t j=0;j<n;++j){
        const double angle=-2*std::numbers::pi*double(k)*double(j)/double(n);
        result[k]+=std::complex<double>(input[2*j],input[2*j+1])*std::polar(1.,angle);
    }
    return result;
}
void non_power_of_two_complex(std::size_t n) {
    auto factory=make_native_kiss_backend(24000);check(bool(factory));
    auto forward=factory->prepare_native({n,FourierBackendTransform::ComplexForward});check(bool(forward));
    const auto input=complex_input(n);std::vector<float> output(2*n),restored(2*n);
    check(forward->process(input,output));const auto expected=direct_dft(input);
    for(std::size_t k=0;k<n;++k){near(output[2*k],expected[k].real());near(output[2*k+1],expected[k].imag());}
    auto inverse=factory->prepare_native({n,FourierBackendTransform::ComplexInverse});check(bool(inverse));
    check(inverse->process(output,restored));
    for(std::size_t i=0;i<input.size();++i)near(restored[i],input[i]);
    auto clone=forward->clone();factory.reset();check(bool(clone));
    std::vector<float> cloned(2*n);check(clone->process(input,cloned));check(cloned==output);
}
void non_power_of_two_real(std::size_t n) {
    const auto source=complex_input(n);std::vector<float> input(n),complex(2*n),output(n+2),restored(n);
    for(std::size_t i=0;i<n;++i){input[i]=source[2*i];complex[2*i]=input[i];}
    const auto expected=direct_dft(complex);auto factory=make_native_kiss_backend(24000);
    auto forward=factory->prepare_native({n,FourierBackendTransform::RealForward});check(bool(forward));
    check(forward->process_ieee(input,output));
    for(std::size_t k=0;k<=n/2;++k){near(output[2*k],expected[k].real());near(output[2*k+1],expected[k].imag());}
    auto inverse=factory->prepare_native({n,FourierBackendTransform::RealInverse});check(bool(inverse));
    check(inverse->process(output,restored));
    for(std::size_t i=0;i<n;++i)near(restored[i],input[i]);
}
void explicit_bounds_and_original_integer_domain() {
    check(!make_native_kiss_backend(0));
    check(!make_native_kiss_backend(std::size_t(std::numeric_limits<int>::max())+1));
    auto factory=make_native_kiss_backend(24000);FourierBackendResources resource{1,2,3,4};
    check(!factory->query({0,FourierBackendTransform::RealForward},resource));check(resource.owned_bytes==1);
    check(!factory->query({7,FourierBackendTransform::RealForward},resource));check(resource.cold_peak_bytes==2);
    check(!factory->query({24002,FourierBackendTransform::RealForward},resource));
    check(!factory->query({6,static_cast<FourierBackendTransform>(99)},resource));
    check(factory->query({22,FourierBackendTransform::RealForward},resource));
    check(resource.owned_bytes>44*sizeof(float) && resource.cold_peak_bytes==resource.owned_bytes);
}
void above_old_provider_cap() {
    constexpr std::size_t n=24000;auto factory=make_native_kiss_backend(n);
    auto plan=factory->prepare_native({n,FourierBackendTransform::RealForward});check(bool(plan));
    std::vector<float> input(n,.125f),output(n+2);check(plan->process(input,output));
    near(output[0],double(n)*.125);near(output[1],0);
    for(std::size_t i=2;i<output.size();++i)check(std::abs(output[i])<.005f);
}
void raw_ieee_is_explicit_and_shape_errors_atomic() {
    auto factory=make_native_kiss_backend(22);auto plan=factory->prepare_native({6,FourierBackendTransform::RealForward});
    std::vector<float> input(6,.1f),output(8,123.f),untouched=output;
    input[2]=std::numeric_limits<float>::quiet_NaN();
    check(!plan->process(input,output));check(output==untouched);
    check(plan->process_ieee(input,output));
    check(std::any_of(output.begin(),output.end(),[](float value){return !std::isfinite(value);}));
    output=untouched;check(!plan->process_ieee(std::span(input).first(5),output));check(output==untouched);
    auto complex=factory->prepare_native({6,FourierBackendTransform::ComplexForward});std::vector<float> same(12,.2f);
    const auto copy=same;check(!complex->process_ieee(same,same));check(same==copy);
}
using Transform=FourierBackendTransform;
constexpr std::size_t ooura_size=128;

void same_spectrum(std::span<const float> first,std::span<const float> second) {
    check(first.size()==second.size());
    for(std::size_t i=0;i<first.size();++i)
        check(std::bit_cast<std::uint32_t>(first[i])==std::bit_cast<std::uint32_t>(second[i]));
}
void resources(const FourierBackendFactory& factory,FourierBackendRequest request,const FourierBackend& plan) {
    FourierBackendResources expected;
    check(factory.query(request,expected));
    const auto actual=plan.resources();
    check(actual.owned_bytes==expected.owned_bytes && actual.cold_peak_bytes==expected.cold_peak_bytes);
    check(actual.shared_bytes==expected.shared_bytes && actual.hot_stack_bytes==expected.hot_stack_bytes);
}
void kiss_policy_identity() {
    const auto& finite=desktop_fourier::kiss_backend_factory();
    auto native=desktop_fourier::make_native_kiss_backend(24000);
    check(finite.id()==std::string_view("kiss_fft130_float32"));
    check(native && native->id()==std::string_view("mir_kiss_fft130_native_float32"));
    check(!finite.supports_ieee() && native->supports_ieee());
    FourierBackendResources budget;
    check(!finite.query64({22,Transform::RealForward},budget));
    const auto max=std::min(max_fft_samples,std::size_t(16384));
    check(finite.query({max,Transform::ComplexForward},budget) && budget.hot_stack_bytes==16384);
    check(!finite.query({max+1,Transform::ComplexForward},budget));
    check(native->query({24000,Transform::RealForward},budget));
    check(budget.hot_stack_bytes==std::size_t(std::bit_width(24000u)+4)*1024);
}
void kiss_shared_execution() {
    constexpr FourierBackendRequest request{22,Transform::ComplexForward};
    const auto& finite=desktop_fourier::kiss_backend_factory();
    auto native=desktop_fourier::make_native_kiss_backend(request.samples);
    auto ordinary=finite.prepare(request);
    auto source=native->prepare_native(request);
    const auto input=complex_input(request.samples);
    std::array<float,44> first{},second{};
    check(ordinary && source && !ordinary->supports_ieee() && source->supports_ieee());
    resources(finite,request,*ordinary);
    resources(*native,request,*source);
    check(ordinary->process(input,first));
    check(source->process_ieee(input,second));
    same_spectrum(first,second);
    check(!ordinary->process_ieee(input,second));
    same_spectrum(first,second);
    PreparedFourierBackend finite_owner,native_owner;
    check(finite_owner.prepare(request,finite) && native_owner.prepare(request,*native));
    auto clone=native_owner;
    native.reset();
    check(clone.state_compatible(native_owner) && !clone.state_compatible(finite_owner));
    check(clone.process_ieee(input,second));
    same_spectrum(first,second);
}

std::array<float,ooura_size> evolving_tones() {
    constexpr std::array frequencies{1.,2.5,5.,9.,15.,23.};
    std::array<float,ooura_size> result{};
    for(std::size_t index=0;index<result.size();++index){
        const auto time=double(index)/result.size();
        for(const auto frequency:frequencies)
            result[index]+=float(.08*std::sin(2*std::numbers::pi*(frequency*time+.17*time*time)));
    }
    return result;
}
void ooura_compare_dft(std::span<const float> input,std::span<const float> packed) {
    std::vector<float> complex(input.size()*2);
    for(std::size_t i=0;i<input.size();++i)complex[2*i]=input[i];
    const auto expected=direct_dft(complex);
    for(std::size_t bin=0;bin<=input.size()/2;++bin){
        near(packed[bin*2],expected[bin].real());
        near(packed[bin*2+1],expected[bin].imag());
    }
    check(!std::signbit(packed[1]) && !std::signbit(packed.back()));
}
void ooura_policy_identity() {
    const auto& finite=desktop_fourier::ooura_backend_factory();
    const AubioOouraBackendFactory native(32768);
    FourierBackendResources budget;
    check(finite.id()==std::string_view("aubio_ooura_fft8g_float32") && !finite.supports_ieee());
    check(native.id()==std::string_view("aubio-native-ooura-f32") && native.supports_ieee());
    check(!finite.query({32768,Transform::RealForward},budget));
    check(native.query({32768,Transform::RealForward},budget));
    check(!native.query({65536,Transform::RealForward},budget));
    check(!native.query({14,Transform::RealForward},budget));
    check(!native.query({16,Transform::ComplexForward},budget));
}
void ooura_shared_execution() {
    const auto& finite=desktop_fourier::ooura_backend_factory();
    const AubioOouraBackendFactory native(ooura_size);
    const auto input=evolving_tones();
    std::array<float,ooura_size+2> first{},second{};
    constexpr FourierBackendRequest forward{ooura_size,Transform::RealForward};
    constexpr FourierBackendRequest inverse{ooura_size,Transform::RealInverse};
    auto ordinary=finite.prepare(forward);
    auto source=native.prepare_native(forward);
    auto ordinary_inverse=finite.prepare(inverse);
    auto source_inverse=native.prepare_native(inverse);
    check(ordinary && source && ordinary_inverse && source_inverse);
    resources(finite,forward,*ordinary);
    resources(native,forward,*source);
    check(ordinary->process(input,first) && source->process_ieee(input,second));
    same_spectrum(first,second);
    ooura_compare_dft(input,first);
    std::array<float,ooura_size> time_finite{},time_native{};
    first[1]=-0.f;
    first.back()=-0.f;
    check(ordinary_inverse->process(first,time_finite) && source_inverse->process_ieee(first,time_native));
    same_spectrum(time_finite,time_native);
    for(std::size_t i=0;i<input.size();++i)near(time_finite[i],input[i]);
}
void ooura_ieee_rejection_and_clone() {
    PreparedFourierBackend forward,inverse;
    {
        const AubioOouraBackendFactory short_lived(ooura_size);
        check(forward.prepare({ooura_size,Transform::RealForward},short_lived));
        check(inverse.prepare({ooura_size,Transform::RealInverse},short_lived));
    }
    auto clone=forward;
    check(clone.state_compatible(forward) && !clone.state_compatible(inverse));
    auto input=evolving_tones();
    std::array<float,ooura_size+2> packed{};
    check(forward.process(input,packed));
    const auto expected=packed;
    input[3]=std::numeric_limits<float>::quiet_NaN();
    check(!clone.process(input,packed));
    same_spectrum(expected,packed);
    check(clone.process_ieee(input,packed));
    check(std::any_of(packed.begin(),packed.end(),[](float value){return !std::isfinite(value);}));
    auto inverse_input=expected;
    inverse_input.back()=1.f;
    std::array<float,ooura_size> time{};
    check(!inverse.process_ieee(inverse_input,time));
    check(std::all_of(time.begin(),time.end(),[](float value){return value==0.f;}));
    check(!clone.process_ieee(std::span<float>(packed).first(ooura_size),packed));
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--kiss-policy", [] { kiss_policy_identity(); kiss_shared_execution(); }},
        {"--ooura-policy", [] { ooura_policy_identity(); ooura_shared_execution(); ooura_ieee_rejection_and_clone(); }},
        {"--non-power-of-two", [] { non_power_of_two_complex(1); for (auto n : {2u, 6u, 10u, 14u, 22u}) { non_power_of_two_complex(n); non_power_of_two_real(n); } }},
        {"--admission-and-ieee", [] { explicit_bounds_and_original_integer_domain(); above_old_provider_cap(); raw_ieee_is_explicit_and_shape_errors_atomic(); }}
    });
}
