// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48: native allocating API over local reusable stages.
#include "pcm_pitch_workspace.h"
#include <mir_classical_ports/libxtract/pipeline.h>
#include <new>
namespace mir_classical_ports::libxtract {
int xtract_f0(const double* data,int N,const void* argv,double* result) try {
    std::vector<double> workspace;return detail::f0_with_workspace(data,N,argv,result,workspace);
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
int PcmPipeline::f0(const double* data,int N,const void* argv,double* result) try {
    return detail::f0_with_workspace(data,N,argv,result,input_);
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
}
