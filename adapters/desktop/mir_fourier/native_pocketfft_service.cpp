// SPDX-License-Identifier: BSD-3-Clause
// Existing mreineck/pocketfft@9367142748fcc9696a1c9e5a99b76ed9897c9daa,
// local storage-only patch in libs/dsp_kernels/vendor/pocketfft/PIN.json.
// Public allocating math entrypoints reused; no private DSP helper copied.
#include "native_pocketfft_service.h"
#define POCKETFFT_NO_MULTITHREADING
#include "pocketfft_hdronly.h"
#include <cmath>
#include <limits>
#include <stdexcept>
namespace mir_fourier {
namespace {
void check(std::size_t n,std::size_t maximum,Normalization norm) {
    if(!n || n>maximum || n>std::size_t(PTRDIFF_MAX)/sizeof(std::complex<double>) || unsigned(norm)>unsigned(Normalization::Ortho))
        throw std::invalid_argument("native Fourier size/normalization outside explicit resource contract");
}
template<class T> T scale(std::size_t n,bool inverse,Normalization norm) noexcept {
    if(norm==Normalization::Ortho)return T(1)/std::sqrt(T(n));
    return (norm==Normalization::Backward?inverse:!inverse)?T(1)/T(n):T(1);
}
template<class T> std::vector<std::complex<T>> complex_transform(std::span<const std::complex<T>> input,bool inverse,Normalization norm,std::size_t maximum) {
    const auto n=input.size();check(n,maximum,norm);std::vector<std::complex<T>> output(n);
    const pocketfft::shape_t shape{n},axes{0};const pocketfft::stride_t stride{std::ptrdiff_t(sizeof(std::complex<T>))};
    pocketfft::c2c(shape,stride,stride,axes,!inverse,input.data(),output.data(),scale<T>(n,inverse,norm),1);return output;
}
template<class T> std::vector<std::complex<T>> real_forward(std::span<const T> input,Normalization norm,std::size_t maximum) {
    const auto n=input.size();check(n,maximum,norm);std::vector<std::complex<T>> output(n/2+1);
    const pocketfft::shape_t shape{n};const pocketfft::stride_t in{std::ptrdiff_t(sizeof(T))},out{std::ptrdiff_t(sizeof(std::complex<T>))};
    pocketfft::r2c(shape,in,out,0,true,input.data(),output.data(),scale<T>(n,false,norm),1);return output;
}
template<class T> std::vector<T> real_inverse(std::span<const std::complex<T>> input,std::size_t n,Normalization norm,std::size_t maximum) {
    check(n,maximum,norm);if(input.size()!=n/2+1)throw std::invalid_argument("native inverse real Fourier half-spectrum shape mismatch");
    std::vector<T> output(n);const pocketfft::shape_t shape{n};
    const pocketfft::stride_t in{std::ptrdiff_t(sizeof(std::complex<T>))},out{std::ptrdiff_t(sizeof(T))};
    pocketfft::c2r(shape,in,out,0,false,input.data(),output.data(),scale<T>(n,true,norm),1);return output;
}
class Service final:public NativeFourierService {
public:
    explicit Service(std::size_t maximum):maximum_(maximum){}
    const char* id() const noexcept override {return "local-pocketfft-936714-native-cold";}
    std::size_t maximum_samples() const noexcept override {return maximum_;}
    std::vector<std::complex<float>> fft(std::span<const std::complex<float>> x,bool inverse,Normalization norm) const override {return complex_transform(x,inverse,norm,maximum_);}
    std::vector<std::complex<double>> fft(std::span<const std::complex<double>> x,bool inverse,Normalization norm) const override {return complex_transform(x,inverse,norm,maximum_);}
    std::vector<std::complex<float>> rfft(std::span<const float> x,Normalization norm) const override {return real_forward(x,norm,maximum_);}
    std::vector<std::complex<double>> rfft(std::span<const double> x,Normalization norm) const override {return real_forward(x,norm,maximum_);}
    std::vector<float> irfft(std::span<const std::complex<float>> x,std::size_t n,Normalization norm) const override {return real_inverse(x,n,norm,maximum_);}
    std::vector<double> irfft(std::span<const std::complex<double>> x,std::size_t n,Normalization norm) const override {return real_inverse(x,n,norm,maximum_);}
private:std::size_t maximum_;
};
}
std::shared_ptr<const NativeFourierService> make_pocketfft_native_service(std::size_t maximum) {return std::make_shared<Service>(maximum);}
}
