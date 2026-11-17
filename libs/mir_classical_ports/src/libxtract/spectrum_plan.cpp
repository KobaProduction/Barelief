// SPDX-License-Identifier: Zlib
#include <mir_classical_ports/libxtract/spectrum_plan.h>
#include <mir_classical_ports/libxtract/features.h>
#include <mir_reference_ports/fftsg_backend.h>
#include <cmath>

namespace mir_classical_ports::libxtract {
int SpectrumPlan::initialize(int n) {
    if(n<2 || (n&(n-1)))return XTRACT_ARGUMENT_ERROR;
    dsp_kernels::PreparedFourierBackend plan;
    if(!plan.prepare64({std::size_t(n),dsp_kernels::FourierBackendTransform::RealForward},mir_fourier::fftsg64_backend_factory()))
        return XTRACT_ARGUMENT_ERROR;
    std::vector<double> output(std::size_t(n)+2);
    fft_=std::move(plan);
    ordered_=std::move(output);
    size_=n;
    return XTRACT_SUCCESS;
}
void SpectrumPlan::release() noexcept {
    size_=0;
    fft_={};
    std::vector<double>().swap(ordered_);
}
int SpectrumPlan::magnitude(const double* data,int n,double q,double* result) {
    if(size_!=n || size_==0)return XTRACT_BAD_STATE;
    if(!fft_.process_ieee({data,std::size_t(n)},ordered_))return XTRACT_BAD_STATE;
    if(q==0)q=44100./n;
    const int m=n/2;
    for(int i=0;i<m;++i){
        const int bin=i+1;
        const double real=ordered_[2*bin],imag=ordered_[2*bin+1];
        result[i]=sqrt(real*real+imag*imag)/double(n);
        result[m+i]=bin*q;
    }
    return XTRACT_SUCCESS;
}
}
