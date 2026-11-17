// SPDX-License-Identifier: GPL-2.0-or-later
// Derived from Lawson/Hanson NNLS.FOR via NNLS-Chroma nnls.c.
#pragma once
#include <algorithm>
#include <cmath>
#include <span>
namespace mir_nnls_math::detail {
struct Householder {
    int pivot,lower,rows;
    float up=0;
    float largest(std::span<const float> u) const {
        float magnitude=std::abs(u[pivot]);
        for (int j=lower;j<=rows;++j) magnitude=std::max(std::abs(u[j]),magnitude);
        return magnitude;
    }
    float scaled_square_sum(std::span<const float> u,float inverse) const {
        float term=u[pivot]*inverse,sum=term*term;
        for (int j=lower;j<=rows;++j) {term=u[j]*inverse;sum+=term*term;}
        return sum;
    }
    float projection(std::span<const float> u,std::span<const float> c) const {
        float sum=c[pivot]*up;
        for (int i=lower;i<=rows;++i) sum+=c[i]*u[i];
        return sum;
    }
    bool construct(std::span<float> u) {
        if (pivot<=0 || pivot>=lower || lower>rows) return false;
        float magnitude=largest(u);
        if (magnitude<=0) return false;
        float inverse=1.0/magnitude;
        magnitude*=std::sqrt(scaled_square_sum(u,inverse));
        if (u[pivot]>0) magnitude=-magnitude;
        up=u[pivot]-magnitude;
        u[pivot]=magnitude;
        return true;
    }
    void apply(std::span<const float> u,std::span<float> c) const {
        if (pivot<=0 || pivot>=lower || lower>rows) return;
        float b=up*u[pivot];
        if (b>=0) return;
        b=1.0/b;
        float sum=projection(u,c);
        if (sum==0) return;
        sum*=b;
        c[pivot]+=sum*up;
        for (int i=lower;i<=rows;++i) c[i]+=sum*u[i];
    }
};
struct Rotation {
    float cosine=0,sine=1,sigma=0;
    void from(float a,float b) {
        float ratio=0,scale=0,inverse=0;
        if (std::abs(a)>std::abs(b)) {
            ratio=b/a;scale=std::sqrt(ratio*ratio+1.);inverse=1./scale;
            cosine=a>=0?inverse:-inverse;sine=cosine*ratio;sigma=std::abs(a)*scale;
        } else if (b!=0) {
            ratio=a/b;scale=std::sqrt(ratio*ratio+1.);inverse=1./scale;
            sine=b>=0?inverse:-inverse;cosine=sine*ratio;sigma=std::abs(b)*scale;
        }
    }
    void apply(float& a,float& b) const {
        float previous=a;
        a=cosine*previous+sine*b;
        b=-sine*previous+cosine*b;
    }
};
}
