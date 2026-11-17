// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_smoothness(const double* data,int N,const void*,double* result) {
    if(N<3)return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    detail::SmoothnessTriplet stage;for(int n=1;n<N-1;++n)stage.advance(data,n);
    *result=stage.total;return XTRACT_SUCCESS;
}
}
