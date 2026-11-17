// SPDX-License-Identifier: Zlib
// LibXtract vector.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_selection.h"
namespace mir_classical_ports::libxtract {
int xtract_harmonic_spectrum(const double* data,int N,const void* argv,double* result) {
    if(!detail::paired_size(N) || !argv)return XTRACT_ARGUMENT_ERROR;
    auto* args=static_cast<const double*>(argv);double f0=args[0],threshold=args[1];
    if(!std::isfinite(f0) || f0<0. || !(threshold>=0. && threshold<=1.))return XTRACT_ARGUMENT_ERROR;
    if(f0==0.){std::memset(result,0,N*sizeof(double));return XTRACT_NO_RESULT;}
    int n=N/2;while(n--)detail::select_harmonic(data,N/2,n,f0,threshold,result);
    return XTRACT_SUCCESS;
}
}
