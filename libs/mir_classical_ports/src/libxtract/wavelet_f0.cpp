// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "private.h"
#include <mir_classical_ports/libxtract/pipeline.h>
namespace mir_classical_ports::libxtract {
int PcmPipeline::wavelet_f0(const double *data, const int N, const void *argv, double *result) try
{
    double sr;

    if (N < 1 || argv == NULL)
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }

    sr = *(double *)argv;
    if (!isfinite(sr) || sr < 0.0)
    {
        *result = 0.0;
        return XTRACT_ARGUMENT_ERROR;
    }
    if (sr == 0)
        sr = 44100.0;

    *result = dywapitch_computepitch_workspace(&wavelet_state_, data, 0, N,wavelet_workspace_);

    if (*result == 0.0)
    {
        return XTRACT_NO_RESULT;
    }

    /* dywapitchtrack assumes 44100 Hz internally; scale for actual samplerate */
    *result *= sr / 44100.0;

    return XTRACT_SUCCESS;
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
}
