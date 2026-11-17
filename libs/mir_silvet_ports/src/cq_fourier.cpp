// SPDX-License-Identifier: MIT
// CQ Double forward unscaled/inverse1/N and full conjugate output semantics.
#include "cq/src/dsp/FFT.h"
#include <algorithm>
#include <cmath>
namespace mir_silvet_ports::cq {
void FFT::process(bool inverse,const double* real,const double* imag,double* out_real,double* out_imag) {
    std::vector<std::complex<double>> input(n_);
    for (int i=0;i<n_;++i) input[i]={real[i],imag?imag[i]:0.0};
    auto output=service_->fft(input,inverse);
    for (int i=0;i<n_;++i) {out_real[i]=output[i].real();out_imag[i]=output[i].imag();}
}
void FFTReal::forward(const double* real,double* out_real,double* out_imag) {
    auto output=service_->rfft(std::span<const double>(real,n_));
    for (int i=0;i<n_;++i) {
        auto value=i<=n_/2?output[i]:std::conj(output[n_-i]);
        out_real[i]=value.real();out_imag[i]=value.imag();
    }
}
void FFTReal::forwardMagnitude(const double* real,double* magnitude) {
    std::vector<double> imag(n_);
    forward(real,magnitude,imag.data());
    for (int i=0;i<n_;++i) magnitude[i]=std::sqrt(magnitude[i]*magnitude[i]+imag[i]*imag[i]);
}
void FFTReal::inverse(const double* real,const double* imag,double* out_real) {
    std::vector<std::complex<double>> input(n_/2+1);
    for (int i=0;i<=n_/2;++i) input[i]={real[i],imag[i]};
    auto output=service_->irfft(input,n_);
    std::copy(output.begin(),output.end(),out_real);
}
}
