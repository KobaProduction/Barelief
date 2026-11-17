// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_spectral_entropy(const double* data,int N,const void*,double* result) {
    if(N<2)return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    auto sum=detail::entropy_mass(data,N);
    if(sum.total==0.)return detail::zero_result(result,XTRACT_NO_RESULT);
    *result=(log(sum.total)-sum.weighted_log/sum.total)/log(double(N));
    if(*result<0.)*result=0.;if(*result>1.)*result=1.;return XTRACT_SUCCESS;
}
}
