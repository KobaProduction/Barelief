// SPDX-License-Identifier: Zlib
// LibXtract vector.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_selection.h"
namespace mir_classical_ports::libxtract {
int xtract_peak_spectrum(const double* data,int N,const void* argv,double* result) {
    if(N<1 || !argv)return XTRACT_ARGUMENT_ERROR;
    auto* args=static_cast<const double*>(argv);double q=args[0],threshold=args[1];
    if(!std::isfinite(q) || q<0. || !(threshold>=0. && threshold<=100.))return XTRACT_ARGUMENT_ERROR;
    if(q==0.)q=XTRACT_SR_DEFAULT/(2.*N);
    threshold*=.01*detail::maximum_non_dc(data,N);result[0]=0;result[N]=0;
    for(int i=1;i<N;++i)detail::select_peak(data,N,i,threshold,q,result);
    return XTRACT_SUCCESS;
}
}
