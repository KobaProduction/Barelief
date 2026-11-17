// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "private.h"
namespace mir_classical_ports::libxtract {
int xtract_spread(const double *data, const int N, const void *argv, double *result)
{
    return xtract_spectral_variance(data, N, argv, result);
}
}
