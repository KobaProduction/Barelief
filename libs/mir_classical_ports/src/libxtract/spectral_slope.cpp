// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_spectral_slope(const double* data,int N,const void*,double* result) {
    if(!detail::paired_size(N))return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    int m=N/2;auto s=detail::reverse_moments(data,m);
    double temp=double(m)*s.squared_frequency-s.frequency*s.frequency;
    if(s.amplitude==0. || temp==0.)return detail::zero_result(result,XTRACT_NO_RESULT);
    *result=(1./s.amplitude)*(double(m)*s.product-s.frequency*s.amplitude)/temp;
    return XTRACT_SUCCESS;
}
}
