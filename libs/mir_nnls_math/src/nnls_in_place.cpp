// SPDX-License-Identifier: GPL-2.0-or-later
// Lawson/Hanson Float32 mutation contract from NNLS-Chroma pin4c5f214a.
#include "nnls_active_set.h"
namespace mir_nnls_math::detail {
void ActiveSet::seed_workspace(const float* dual,const float* workspace) {
    for (int j=1;j<=columns_;++j) dual_[j]=dual[j-1];
    for (int i=1;i<=rows_;++i) z_[i]=workspace[i-1];
}
void ActiveSet::export_state(float* matrix,int leading,float* target,float* x,float* dual,float* workspace,int* index) const {
    for (int j=1;j<=columns_;++j) {
        for (int i=1;i<=rows_;++i) matrix[(j-1)*leading+i-1]=matrix_[j*(rows_+1)+i];
        x[j-1]=x_[j];dual[j-1]=dual_[j];index[j-1]=index_[j];
    }
    for (int i=1;i<=rows_;++i) {target[i-1]=b_[i];workspace[i-1]=z_[i];}
}
}
namespace mir_nnls_math {
namespace {
std::vector<float> dense_matrix(const float* a,int leading,int rows,int columns) {
    std::vector<float> matrix(std::size_t(rows)*columns);
    for (int j=0;j<columns;++j) for (int i=0;i<rows;++i) matrix[j*rows+i]=a[j*leading+i];
    return matrix;
}
}
int solve_in_place(float* a,int leading,int rows,int columns,float* b,float* x,
                   float* residual,float* dual,float* workspace,int* index,int* mode) {
    *mode=1;
    if (rows<=0 || columns<=0) {*mode=2;return 0;}
    auto matrix=dense_matrix(a,leading,rows,columns);
    detail::ActiveSet state(matrix,rows,columns,std::span<const float>(b,rows));
    state.seed_workspace(dual,workspace);
    auto result=state.solve();
    state.export_state(a,leading,b,x,dual,workspace,index);
    *residual=result.residual;*mode=result.mode;
    return 0;
}
}
