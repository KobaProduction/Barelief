// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "private.h"
namespace mir_classical_ports::libxtract {
int xtract_noisiness(const double *data, const int N, const void *argv, double *result)
{
    double h, i, p; /*harmonics, inharmonics, partials */

    if (argv == NULL)
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }

    h = *(double *)argv;
    p = *((double *)argv + 1);

    if (p == 0)
    {
        *result = 0;
        return XTRACT_NO_RESULT;
    }

    i = p - h;

    *result = i / p;

    return XTRACT_SUCCESS;
}
}
