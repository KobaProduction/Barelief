// Current C ABI integration control; independent solver math is the reviewed dependency.
#include "nnls.h"
#include <mir_nnls_math/nnls.h>
#include <array>
#include <cstring>
#include <iostream>
namespace {
struct Work {
    std::array<float,6> a{1,0,999,0,1,777};
    std::array<float,2> b{2,3},x{9,8},w{7,6},zz{5,4};
    std::array<int,2> index{3,4};
    float residual=123;int mode=0;
};
int forward(Work& value) {return nnls(value.a.data(),3,2,2,value.b.data(),value.x.data(),&value.residual,value.w.data(),value.zz.data(),value.index.data(),&value.mode);}
int shared(Work& value) {return mir_nnls_math::solve_in_place(value.a.data(),3,2,2,value.b.data(),value.x.data(),&value.residual,value.w.data(),value.zz.data(),value.index.data(),&value.mode);}
template<class T> bool bits(const T& left,const T& right) {return std::memcmp(&left,&right,sizeof(T))==0;}
bool same(const Work& left,const Work& right) {
    return bits(left.a,right.a) && bits(left.b,right.b) && bits(left.x,right.x) && bits(left.w,right.w) &&
        bits(left.zz,right.zz) && bits(left.index,right.index) && bits(left.residual,right.residual) && left.mode==right.mode;
}
}
int main() {
    Work actual,reference;
    if(forward(actual)!=shared(reference) || !same(actual,reference))return 1;
    if(actual.mode!=1 || actual.x!=std::array<float,2>{2,3} || actual.residual!=0 || actual.a[2]!=999 || actual.a[5]!=777)return 2;
    std::cout<<"Current C nnls ABI forwards all mutable arrays/status/residual/padding to the one shared GPL target PASS\n";
}
