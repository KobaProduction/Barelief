// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mir_nnls_math/nnls.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
extern "C" int original_nnls(float*,int,int,int,float*,float*,float*,float*,float*,int*,int*);
namespace mir_nnls_test {
struct State {
    std::vector<float> a,b,x,w,z;
    std::vector<int> index;
    float residual=123.5f;
    int mode=-23,code=-11;
    State(int rows,int columns,int leading,int kind):a(leading*columns,77.f),b(rows),x(columns,-5.f),w(columns,9.f),z(rows,33.f),index(columns,-7) {
        fill_matrix(rows,columns,leading,kind);fill_target(rows,kind);make_degenerate(rows,columns,leading,kind);
    }
    void fill_matrix(int rows,int columns,int leading,int kind) {
        for (int j=0;j<columns;++j) for (int i=0;i<rows;++i) a[j*leading+i]=kind==0?float(i==j):float(std::sin((j+3)*(i+5)*.213)*.6+.4);
    }
    void fill_target(int rows,int kind) {
        for (int i=0;i<rows;++i) b[i]=kind==2?-1.f:float(std::sin(i*.23)+1);
    }
    void make_degenerate(int rows,int columns,int leading,int kind) {
        if (kind==3) for (int j=0;j<columns;++j) for (int i=0;i<rows;++i) a[j*leading+i]=0;
        if (kind==4 && columns>1) for (int i=0;i<rows;++i) a[leading+i]=a[i]*1.000001f;
    }
    template<class Function> void run(Function function,int rows,int columns,int leading) {
        code=function(a.data(),leading,rows,columns,b.data(),x.data(),&residual,w.data(),z.data(),index.data(),&mode);
    }
};
// f2c source rebases the matrix by lda+1 and each other array by one.
template<class T> class PaddedOriginalBuffer {
public:
    explicit PaddedOriginalBuffer(const std::vector<T>& values,std::size_t prefix=1)
        :storage_(prefix+values.size()+1),prefix_(prefix) {
        std::copy(values.begin(),values.end(),storage_.begin()+prefix_);
    }
    T* data() noexcept {return storage_.data()+prefix_;}
    void copy_to(std::vector<T>& values) const {
        std::copy_n(storage_.begin()+prefix_,values.size(),values.begin());
    }
private:
    std::vector<T> storage_;
    std::size_t prefix_;
};
inline void run_original(State& state,int rows,int columns,int leading) {
    PaddedOriginalBuffer matrix(state.a,std::size_t(leading)+1);
    PaddedOriginalBuffer target(state.b),activation(state.x),dual(state.w),scratch(state.z);
    PaddedOriginalBuffer index(state.index);
    state.code=original_nnls(matrix.data(),leading,rows,columns,target.data(),activation.data(),
                            &state.residual,dual.data(),scratch.data(),index.data(),&state.mode);
    matrix.copy_to(state.a);
    target.copy_to(state.b);
    activation.copy_to(state.x);
    dual.copy_to(state.w);
    scratch.copy_to(state.z);
    index.copy_to(state.index);
}
template<class T> bool same(const std::vector<T>& a,const std::vector<T>& b) {
    return a.size()==b.size() && (a.empty() || std::memcmp(a.data(),b.data(),a.size()*sizeof(T))==0);
}
inline int mutation(int rows,int columns,int kind) {
    int leading=rows+3;
    State native(rows,columns,leading,kind),original=native;
    native.run(mir_nnls_math::solve_in_place,rows,columns,leading);
    run_original(original,rows,columns,leading);
    bool equal=native.code==original.code && native.mode==original.mode && native.residual==original.residual
        && same(native.a,original.a) && same(native.b,original.b) && same(native.x,original.x)
        && same(native.w,original.w) && same(native.z,original.z) && native.index==original.index;
    if (!equal) std::cerr<<"NNLS mutation "<<rows<<' '<<columns<<' '<<kind
        <<" A"<<same(native.a,original.a)<<" B"<<same(native.b,original.b)<<" X"<<same(native.x,original.x)
        <<" W"<<same(native.w,original.w)<<" Z"<<same(native.z,original.z)<<" index"<<(native.index==original.index)<<'\n';
    return equal?0:1;
}
}
