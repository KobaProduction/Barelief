#include "mir_test_cases.h"
// SPDX-License-Identifier: MIT
#include <native_pocketfft_service.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <stdexcept>
namespace {
void check(bool value,int line) { if(!value){std::fprintf(stderr,"native service failure at %d\n",line);std::exit(1);} }
#define CHECK(x) check(bool(x),__LINE__)
using mir_fourier::Normalization;
template<class T> void close(std::complex<T> actual,std::complex<long double> expected,std::size_t n) {
    const auto tolerance=std::numeric_limits<T>::epsilon()*100*static_cast<long double>(n);
    CHECK(std::abs(std::complex<long double>(actual)-expected)<tolerance);
}
long double factor(std::size_t n,bool inverse,Normalization norm) {
    if(norm==Normalization::Ortho)return 1/std::sqrt(static_cast<long double>(n));
    return (norm==Normalization::Backward?inverse:!inverse)?1/static_cast<long double>(n):1;
}
template<class T> std::complex<long double> direct(std::span<const std::complex<T>> input,std::size_t k,bool inverse,Normalization norm) {
    std::complex<long double> result{};
    for(std::size_t j=0;j<input.size();++j){
        const auto angle=(inverse?2:-2)*std::numbers::pi_v<long double>*static_cast<long double>(j)*k/input.size();
        result+=std::complex<long double>(input[j])*std::polar(1.L,angle);
    }
    return result*factor(input.size(),inverse,norm);
}
template<class T> std::vector<std::complex<T>> signal(std::size_t n) {
    std::vector<std::complex<T>> result(n);
    for(std::size_t j=0;j<n;++j)result[j]={T(std::sin(double(j)*.17)+.1),T(std::cos(double(j)*.11)-.2)};
    return result;
}
template<class T> void complex_case(const mir_fourier::NativeFourierService& service,std::size_t n,Normalization norm) {
    const auto input=signal<T>(n);
    for(bool inverse:{false,true}){
        const auto output=service.fft(std::span(input),inverse,norm);
        CHECK(output.size()==n);
        for(std::size_t k=0;k<n;++k)close(output[k],direct(std::span(input),k,inverse,norm),n);
    }
    const auto forward=service.fft(std::span(input),false,norm);
    const auto back=service.fft(std::span(forward),true,norm);
    for(std::size_t j=0;j<n;++j)close(back[j],std::complex<long double>(input[j]),n);
}
template<class T> void real_case(const mir_fourier::NativeFourierService& service,std::size_t n,Normalization norm) {
    auto full=signal<T>(n);std::vector<T> input(n);
    for(std::size_t j=0;j<n;++j){input[j]=full[j].real();full[j]={input[j],0};}
    auto output=service.rfft(std::span<const T>(input),norm);CHECK(output.size()==n/2+1);
    for(std::size_t k=0;k<output.size();++k)close(output[k],direct(std::span<const std::complex<T>>(full),k,false,norm),n);
    output[0].imag(T(97));if(n%2==0)output.back().imag(T(-31));
    const auto back=service.irfft(std::span<const std::complex<T>>(output),n,norm);
    CHECK(back.size()==n);
    for(std::size_t j=0;j<n;++j)close(std::complex<T>(back[j],0),{input[j],0},n);
}
template<class T> void geometry(const mir_fourier::NativeFourierService& service) {
    for(const auto n:std::array<std::size_t,6>{1,2,3,6,17,257})
        for(const auto norm:{Normalization::Backward,Normalization::Forward,Normalization::Ortho}){
            complex_case<T>(service,n,norm);real_case<T>(service,n,norm);
        }
}
template<class Operation> void rejected(Operation operation) {
    bool threw=false;try{operation();}catch(const std::invalid_argument&){threw=true;}CHECK(threw);
}
void admission(const mir_fourier::NativeFourierService& service) {
    rejected([&]{service.rfft(std::span<const float>{});});
    std::array<double,258> huge{};rejected([&]{service.rfft(huge);});
    std::array<std::complex<double>,1> wrong{};rejected([&]{service.irfft(wrong,3);});
    rejected([&]{service.irfft(wrong,0);});
    std::array<std::complex<float>,1> one{};rejected([&]{service.fft(one,false,Normalization(97));});
}
void precision_and_ieee(const mir_fourier::NativeFourierService& service) {
    const std::array<double,3> input{1.,1.e-12,-1.};
    const auto output=service.rfft(input);CHECK(std::abs(output[0].real()-1.e-12)<1.e-15);
    const std::array<std::complex<double>,1> complex{{{1.+1.e-12,-1.-1.e-12}}};
    CHECK(service.fft(complex)[0]==complex[0]);
    const std::array<float,3> ieee{0,std::numeric_limits<float>::quiet_NaN(),1};
    const auto observed=service.rfft(ieee);CHECK(observed.size()==2 && std::isnan(observed[0].real()));
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--arbitrary-geometry-and-scaling", [] { const auto service = mir_fourier::make_pocketfft_native_service(257); CHECK(service && service->maximum_samples()==257); geometry<float>(*service); geometry<double>(*service); }},
        {"--precision-ieee-and-admission", [] { const auto service = mir_fourier::make_pocketfft_native_service(257); CHECK(service); admission(*service); precision_and_ieee(*service); }}
    });
}
