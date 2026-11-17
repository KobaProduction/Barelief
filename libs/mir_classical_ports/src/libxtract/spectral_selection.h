// SPDX-License-Identifier: Zlib
// Native LibXtract peak/harmonic source stages @92721a48, Jamie Bullock.
#pragma once
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract::detail {
inline double maximum_non_dc(const double* values,int n) noexcept {
    double maximum=0.;for(int i=1;i<n;++i)if(values[i]>maximum)maximum=values[i];return maximum;
}
inline void interpolate_peak(const double* data,int n,int i,double q,double* result) noexcept {
    double y=data[i-1],y2=data[i],y3=data[i+1];
    double p=.5*(y-y3)/(data[i-1]-2*y2+data[i+1]);
    result[n+i]=q*(i+1+p);result[i]=y2-.25*(y-y3)*p;
}
inline void select_peak(const double* data,int n,int i,double threshold,double q,double* result) noexcept {
    if(data[i]>=threshold && data[i]>data[i-1] && i+1<n && data[i]>data[i+1])interpolate_peak(data,n,i,q,result);
    else result[i]=result[n+i]=0.;
}
inline void select_harmonic(const double* data,int m,int i,double f0,double threshold,double* result) noexcept {
    double frequency=data[m+i];
    if(frequency){
        double ratio=frequency/f0,nearest=round(ratio),distance=fabs(nearest-ratio);
        if(distance>threshold)result[i]=result[m+i]=0.;else{result[i]=data[i];result[m+i]=frequency;}
    }else result[i]=result[m+i]=0.;
}
struct CentroidMass {double weighted=0.,amplitude=0.;};
inline CentroidMass centroid_mass(const double* data,int m) noexcept {
    CentroidMass sum;for(int i=0;i<m;++i){sum.weighted+=data[m+i]*data[i];sum.amplitude+=data[i];}return sum;
}
struct VarianceMass {double amplitude=0.,sum=0.;};
inline VarianceMass variance_mass(const double* data,int m,double center) noexcept {
    VarianceMass sum;for(int i=0;i<m;++i){sum.amplitude+=data[i];sum.sum+=XTRACT_SQ(data[m+i]-center)*data[i];}return sum;
}
}
