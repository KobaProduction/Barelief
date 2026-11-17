// SPDX-License-Identifier: GPL-2.0-or-later
#include "nnls_active_set.h"
namespace mir_nnls_math::detail {
void ActiveSet::initialize(std::span<const float> matrix,std::span<const float> target) {
    for (int j=1;j<=columns_;++j) for (int i=1;i<=rows_;++i) a(i,j)=matrix[(j-1)*rows_+i-1];
    for (int i=1;i<=rows_;++i) b_[i]=target[i-1];
    std::iota(index_.begin(),index_.end(),0);
}
float ActiveSet::positive_column_norm(int j) {
    float norm=0;
    for (int row=1;row<=positive_;++row) norm+=a(row,j)*a(row,j);
    return std::sqrt(norm);
}
void ActiveSet::apply_interpolation(float alpha) {
    for (int ip=1;ip<=positive_;++ip) x_[index_[ip]]+=alpha*(z_[ip]-x_[index_[ip]]);
}
bool ActiveSet::admit_next() {
    duals();
    int selected=select();
    Householder transformation{pivot_,pivot_+1,rows_};
    while (selected && !candidate(selected,transformation)) selected=select();
    if (!selected) return false;
    admit(selected,transformation);return true;
}
}
