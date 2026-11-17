// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48: native allocating API over local reusable stages.
#include "pcm_pitch_workspace.h"
#include <mir_classical_ports/libxtract/pipeline.h>
#include <new>
namespace mir_classical_ports::libxtract {
int xtract_mcleod_f0(const double* data,int N,const void* argv,double* result) try {
    std::vector<double> workspace;return detail::mcleod_with_workspace(data,N,argv,result,workspace);
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
int PcmPipeline::mcleod_f0(const double* data,int N,const void* argv,double* result) try {
    return detail::mcleod_with_workspace(data,N,argv,result,nsdf_);
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
}
