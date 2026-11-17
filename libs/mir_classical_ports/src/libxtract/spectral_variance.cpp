// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_selection.h"
namespace mir_classical_ports::libxtract {
int xtract_spectral_variance(const double* data,int N,const void* argv,double* result) {
    if(!detail::paired_size(N) || !argv)return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    auto sum=detail::variance_mass(data,N/2,*static_cast<const double*>(argv));*result=sum.sum;
    if(sum.amplitude==0.)return detail::zero_result(result,XTRACT_NO_RESULT);
    *result=*result/sum.amplitude;return XTRACT_SUCCESS;
}
}
