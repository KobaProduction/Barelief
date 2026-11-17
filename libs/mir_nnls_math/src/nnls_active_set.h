// SPDX-License-Identifier: GPL-2.0-or-later
// Lawson/Hanson NNLS, decomposed from pinned NNLS-Chroma nnls.c.
#pragma once
#include "mir_nnls_math/nnls.h"
#include "nnls_householder.h"
#include <numeric>
namespace mir_nnls_math::detail {
class ActiveSet {
public:
    ActiveSet(std::span<const float>,int,int,std::span<const float>);
    NnlsResult solve();
    void seed_workspace(const float* dual,const float* workspace);
    void export_state(float* matrix,int leading,float* target,float* x,float* dual,float* workspace,int* index) const;
private:
    int rows_,columns_,first_=1,last_,positive_=0,pivot_=1,iteration_=0,mode_=1;
    std::vector<float> matrix_,b_,x_,dual_,z_;
    std::vector<int> index_;
    float& a(int row,int column) {return matrix_[column*(rows_+1)+row];}
    std::span<float> column(int n) {return {matrix_.data()+n*(rows_+1),std::size_t(rows_+1)};}
    void initialize(std::span<const float> matrix,std::span<const float> target);
    float positive_column_norm(int column_index);
    void apply_interpolation(float alpha);
    bool admit_next();
    void duals();
    int select() const;
    bool candidate(int position,Householder& transformation);
    void admit(int position,const Householder& transformation);
    void triangular();
    bool feasible();
    int interpolate();
    void remove(int position);
    void rotate_rows(int row,int column);
    void accept();
    NnlsResult finish();
};
}
