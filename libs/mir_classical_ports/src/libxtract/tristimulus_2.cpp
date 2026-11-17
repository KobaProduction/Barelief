// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
int xtract_tristimulus_2(const double* data,int N,const void* argv,double* result) {
    return detail::harmonic_ratio(data,N,argv,result,2);
}
}
