#pragma once
#include <mir_classical_ports/libxtract/features.h>
#include "native_constants.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cfloat>
#include <cstdint>
#include <climits>
#include <vector>
using std::isfinite;
namespace mir_classical_ports::libxtract {
double hps_score(const double *data, const int i, const int off, const int R);
void mcleod_interpolate(const double *nsdf, const int tau, double *offset, double *height);
double mcleod_peak_height(const double *nsdf, const int tau);
int mcleod_lags(const int N);
void mcleod_nsdf(const double *data, const int N, const int lags, double *nsdf);
int mcleod_next_key_maximum(const double *nsdf, const int lags, int *scan, int *peak);
int mcleod_highest_key_maximum(const double *nsdf, const int lags, double *highest);
int mcleod_pitch_peak(const double *nsdf, const int lags, int *peak);
int xtract_lowest_value(const double*,int,const void*,double*);
int xtract_spectral_variance(const double*,int,const void*,double*);
inline int xtract_argv_int(double v){return (v>=-2147483648. && v<2147483648.)?int(v):0;}
}
