// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "private.h"
namespace mir_classical_ports::libxtract {
int xtract_flatness_db(const double *data, const int N, const void *argv, double *result)
{
    double flatness;

    if (argv == NULL)
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }

    flatness = *(double *)argv;
    if (!(flatness >= 0.0 && flatness <= 1.0))
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }
    if (flatness <= 0)
        flatness = XTRACT_LOG_LIMIT;

    *result = 10 * log10(flatness);

    return XTRACT_SUCCESS;
}
}
