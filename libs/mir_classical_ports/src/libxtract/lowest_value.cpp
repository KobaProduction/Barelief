// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "private.h"
namespace mir_classical_ports::libxtract {
int xtract_lowest_value(const double *data, const int N, const void *argv, double *result)
{
    int n = N;

    if (N < 1 || argv == NULL)
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }

    *result = DBL_MAX;

    while (n--)
    {
        if (data[n] > *(double *)argv)
            *result = XTRACT_MIN(*result, data[n]);
    }

    if (*result == DBL_MAX)
    {
        *result = 0.0;
        return XTRACT_NO_RESULT;
    }

    return XTRACT_SUCCESS;
}
}
