// SPDX-License-Identifier: Zlib
// LibXtract scalar.c/vector.c @92721a48, Jamie Bullock. C++ reusable stages.
#pragma once
#include "private.h"
namespace mir_classical_ports::libxtract::detail {
inline int zero_result(double* result,int status) noexcept {*result=0.;return status;}
inline bool paired_size(int n) noexcept {return n>=2 && !(n&1);}
inline int fundamental(int n,const void* argv,double* result,double& f) noexcept {
    if(!paired_size(n) || !argv)return zero_result(result,XTRACT_ARGUMENT_ERROR);
    f=*static_cast<const double*>(argv);
    if(!std::isfinite(f) || f<0.)return zero_result(result,XTRACT_ARGUMENT_ERROR);
    return f==0.?zero_result(result,XTRACT_NO_RESULT):XTRACT_SUCCESS;
}
struct PositiveLogs {
    double logarithms=0.,mass=0.;int count=0;
    void add(double value) noexcept {if(value>0.){logarithms+=log(value);mass+=value;++count;}}
};
inline PositiveLogs positive_logs(const double* data,int n) noexcept {
    PositiveLogs sums;for(int i=0;i<n;++i)sums.add(data[i]);return sums;
}
inline double reverse_sum(const double* data,int n) noexcept {double sum=0.;while(n--)sum+=data[n];return sum;}
struct SmoothnessTriplet {
    double previous=0.,current=0.,next=0.,total=0.;
    static double logarithm(double x) noexcept {return x<=0?XTRACT_LOG_LIMIT_DB:log(x);}
    void advance(const double* data,int i) noexcept {
        if(i==1){previous=logarithm(data[i-1]);current=logarithm(data[i]);}else{previous=current;current=next;}
        next=logarithm(data[i+1]);total+=fabs(20.*current-(20.*previous+20.*current+20.*next)/3.);
    }
};
struct EntropyMass {
    double total=0.,weighted_log=0.;
    void add(double x) noexcept {if(x>0.){total+=x;weighted_log+=x*log(x);}}
};
inline EntropyMass entropy_mass(const double* data,int n) noexcept {EntropyMass sum;for(int i=0;i<n;++i)sum.add(data[i]);return sum;}
struct HarmonicSums {
    double denominator=0.,partial[4]{},upper=0.;
    void add(double amplitude,double frequency,double fund) noexcept {
        if(!amplitude)return;
        denominator+=amplitude;int h=xtract_argv_int(floor(frequency/fund+.5));
        if(h>=1 && h<=4)partial[h-1]+=amplitude;
        if(h>=5)upper+=amplitude;
    }
};
inline HarmonicSums harmonic_sums(const double* data,int n,double fund) noexcept {
    HarmonicSums sums;for(int i=0;i<n;++i)sums.add(data[i],data[n+i],fund);return sums;
}
inline int harmonic_ratio(const double* data,int N,const void* argv,double* result,int part) noexcept {
    double fund=0.;int status=fundamental(N,argv,result,fund);if(status)return status;
    auto sums=harmonic_sums(data,N/2,fund);
    double numerator=part==1?sums.partial[0]:part==2?sums.partial[1]+sums.partial[2]+sums.partial[3]:sums.upper;
    if(sums.denominator==0. || numerator==0.)return zero_result(result,XTRACT_NO_RESULT);
    *result=numerator/sums.denominator;return XTRACT_SUCCESS;
}
struct PairedMoments {
    double frequency=0.,amplitude=0.,product=0.,squared_frequency=0.;
    void add(double f,double a) noexcept {frequency+=f;amplitude+=a;product+=f*a;squared_frequency+=f*f;}
};
inline PairedMoments reverse_moments(const double* data,int n) noexcept {
    PairedMoments sums;int count=n;while(count--)sums.add(data[n+count],data[count]);return sums;
}
struct InharmonicityMass {
    double numerator=0.,denominator=0.;
    void add(double amplitude,double frequency,double fund) noexcept {
        if(!amplitude)return;
        int h=xtract_argv_int(floor(frequency/fund+.5));
        numerator+=fabs(frequency-h*fund)*XTRACT_SQ(amplitude);denominator+=XTRACT_SQ(amplitude);
    }
};
}
