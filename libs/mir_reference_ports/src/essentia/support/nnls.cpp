// SPDX-License-Identifier: GPL-2.0-or-later
// Shared Lawson/Hanson math, provenance retained in mir_nnls_math/NOTICE.
// Native source signature and all in-place mutation semantics are preserved.
#include "nnls.h"
#include <mir_nnls_math/nnls.h>
int nnls(float* a,int mda,int m,int n,float* b,float* x,float* rnorm,
         float* w,float* zz,int* index,int* mode) {
    return mir_nnls_math::solve_in_place(a,mda,m,n,b,x,rnorm,w,zz,index,mode);
}
