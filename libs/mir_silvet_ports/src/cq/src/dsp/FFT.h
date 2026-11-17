// SPDX-License-Identifier: MIT
// CQ source FFT contract over the public shared native Fourier service.
#pragma once
#include <mir_reference_ports/native_fourier_service.h>
#include <stdexcept>
namespace mir_silvet_ports::cq {
class FFT {
public:
    FFT(int n,std::shared_ptr<const mir_fourier::NativeFourierService> service):n_(n),service_(std::move(service)) {
        if (!service_) throw std::invalid_argument("CQT requires an explicit Fourier service");
    }
    void process(bool inverse,const double*,const double*,double*,double*);
private:
    int n_;
    std::shared_ptr<const mir_fourier::NativeFourierService> service_;
};
class FFTReal {
public:
    FFTReal(int n,std::shared_ptr<const mir_fourier::NativeFourierService> service):n_(n),service_(std::move(service)) {
        if (n%2 || !service_) throw std::invalid_argument("real CQT Fourier plan requires even N and a service");
    }
    void forward(const double*,double*,double*);
    void forwardMagnitude(const double*,double*);
    void inverse(const double*,const double*,double*);
private:
    int n_;
    std::shared_ptr<const mir_fourier::NativeFourierService> service_;
};
}
