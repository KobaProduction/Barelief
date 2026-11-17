// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_rolloff(const double* data,int N,const void* argv,double* result) {
    if(N<1 || !argv)return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    auto* args=static_cast<const double*>(argv);double q=args[0],percentile=args[1];
    if(!std::isfinite(q) || q<0. || !(percentile>=0. && percentile<=100.))return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    double pivot=detail::reverse_sum(data,N);pivot*=percentile/100.;
    double temp=0.;int n=0;for(;n<N && temp<pivot;++n)temp+=data[n];
    *result=n*q;return XTRACT_SUCCESS;
}
}
