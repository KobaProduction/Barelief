// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from Lawson/Hanson 1973 NNLS.FOR, through NNLS-Chroma nnls.c.
// One-based padded storage replaces the source's before-array pointer adjustments.
#include "nnls_active_set.h"
namespace mir_nnls_math::detail {
ActiveSet::ActiveSet(std::span<const float> matrix,int rows,int columns,std::span<const float> target)
    :rows_(rows),columns_(columns),last_(columns),matrix_((rows+1)*(columns+1)),
     b_(rows+1),x_(columns+1),dual_(columns+1),z_(rows+1),index_(columns+1) {
    initialize(matrix,target);
}
void ActiveSet::duals() {
    for (int position=first_;position<=last_;++position) {
        int j=index_[position];
        float sum=0;
        for (int row=pivot_;row<=rows_;++row) sum+=a(row,j)*b_[row];
        dual_[j]=sum;
    }
}
int ActiveSet::select() const {
    float maximum=0;
    int selected=0;
    for (int i=first_;i<=last_;++i)
        if (dual_[index_[i]]>maximum) {maximum=dual_[index_[i]];selected=i;}
    return selected;
}
bool ActiveSet::candidate(int position,Householder& transformation) {
    int j=index_[position];
    float saved=a(pivot_,j),norm=0;
    transformation.construct(column(j));
    norm=positive_column_norm(j);
    float independence=norm+std::abs(a(pivot_,j))*.01;
    if (independence-norm>0) {
        z_=b_;
        transformation.apply(column(j),z_);
        float proposed=z_[pivot_]/a(pivot_,j);
        if (proposed>0) return true;
    }
    a(pivot_,j)=saved;
    dual_[j]=0;
    return false;
}
void ActiveSet::admit(int position,const Householder& transformation) {
    int j=index_[position];
    b_=z_;
    index_[position]=index_[first_];index_[first_]=j;
    ++first_;positive_=pivot_;++pivot_;
    for (int i=first_;i<=last_;++i) transformation.apply(column(j),column(index_[i]));
    for (int row=pivot_;row<=rows_;++row) a(row,j)=0;
    dual_[j]=0;
}
void ActiveSet::triangular() {
    int previous=0;
    for (int l=1;l<=positive_;++l) {
        int ip=positive_+1-l;
        if (l!=1) for (int row=1;row<=ip;++row) z_[row]-=a(row,previous)*z_[ip+1];
        previous=index_[ip];
        z_[ip]/=a(ip,previous);
    }
}
int ActiveSet::interpolate() {
    float alpha=2;
    int selected=0;
    for (int ip=1;ip<=positive_;++ip) {
        int l=index_[ip];
        if (z_[ip]<=0) {
            float candidate=-x_[l]/(z_[ip]-x_[l]);
            if (alpha>candidate) {alpha=candidate;selected=ip;}
        }
    }
    if (alpha==2) return 0;
    apply_interpolation(alpha);
    return selected;
}
void ActiveSet::rotate_rows(int row,int column_index) {
    Rotation rotation;
    rotation.from(a(row-1,column_index),a(row,column_index));
    a(row-1,column_index)=rotation.sigma;a(row,column_index)=0;
    for (int l=1;l<=columns_;++l)
        if (l!=column_index) rotation.apply(a(row-1,l),a(row,l));
    rotation.apply(b_[row-1],b_[row]);
}
void ActiveSet::remove(int position) {
    int removed=index_[position];
    x_[removed]=0;
    for (int j=position+1;j<=positive_;++j) {
        int next=index_[j];index_[j-1]=next;
        rotate_rows(j,next);
    }
    pivot_=positive_;--positive_;--first_;index_[first_]=removed;
}
bool ActiveSet::feasible() {
    for (;;) {
        if (++iteration_>columns_*3) {mode_=3;return false;}
        int position=interpolate();
        if (!position) return true;
        remove(position);
        for (int i=1;i<=positive_;++i) if (x_[index_[i]]<=0) {remove(i);i=0;}
        z_=b_;
        triangular();
    }
}
void ActiveSet::accept() {
    for (int ip=1;ip<=positive_;++ip) x_[index_[ip]]=z_[ip];
}
NnlsResult ActiveSet::finish() {
    float residual=0;
    if (pivot_<=rows_)
        for (int i=pivot_;i<=rows_;++i) residual+=b_[i]*b_[i];
    else std::fill(dual_.begin(),dual_.end(),0);
    return {{x_.begin()+1,x_.end()},{dual_.begin()+1,dual_.end()},float(std::sqrt(residual)),mode_};
}
NnlsResult ActiveSet::solve() {
    if (rows_<=0 || columns_<=0) return {{},{},0,2};
    while (first_<=last_ && positive_<rows_) {
        if (!admit_next()) break;
        triangular();
        if (!feasible()) break;
        accept();
    }
    return finish();
}
}
namespace mir_nnls_math {
NnlsResult solve_nnls(std::span<const float> matrix,int rows,int columns,std::span<const float> target) {
    if (rows<=0 || columns<=0) return {{},{},0,2};
    return detail::ActiveSet(matrix,rows,columns,target).solve();
}
}
