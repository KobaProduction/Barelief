// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_spectral_inharmonicity(const double* data,int N,const void* argv,double* result) {
    double fund=0.;int status=detail::fundamental(N,argv,result,fund);if(status)return status;
    detail::InharmonicityMass sum;int n=N/2;
    while(n--)sum.add(data[n],data[N/2+n],fund);
    if(sum.denominator==0.)return detail::zero_result(result,XTRACT_NO_RESULT);
    *result=(2*sum.numerator)/(fund*sum.denominator);return XTRACT_SUCCESS;
}
}
