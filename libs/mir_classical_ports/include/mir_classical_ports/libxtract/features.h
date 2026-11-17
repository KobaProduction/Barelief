// SPDX-License-Identifier: Zlib
#pragma once
namespace mir_classical_ports::libxtract {
enum Status {XTRACT_SUCCESS=0,XTRACT_MALLOC_FAILED=1,XTRACT_BAD_ARGV=2,XTRACT_BAD_VECTOR_SIZE=3,XTRACT_BAD_STATE=4,XTRACT_DENORMAL_FOUND=5,XTRACT_NO_RESULT=6,XTRACT_FEATURE_NOT_IMPLEMENTED=7,XTRACT_ARGUMENT_ERROR=8};
int xtract_f0(const double *data, const int N, const void *argv, double *result);
int xtract_flatness(const double *data, const int N, const void *argv, double *result);
int xtract_flatness_db(const double *data, const int N, const void *argv, double *result);
int xtract_harmonic_spectrum(const double *data, const int N, const void *argv, double *result);
int xtract_hps(const double *data, const int N, const void *argv, double *result);
int xtract_mcleod_f0(const double *data, const int N, const void *argv, double *result);
int xtract_noisiness(const double *data, const int N, const void *argv, double *result);
int xtract_peak_spectrum(const double *data, const int N, const void *argv, double *result);
int xtract_rolloff(const double *data, const int N, const void *argv, double *result);
int xtract_smoothness(const double *data, const int N, const void *argv, double *result);
int xtract_spectral_centroid(const double *data, const int N, const void *argv, double *result);
int xtract_spectral_entropy(const double *data, const int N, const void *argv, double *result);
int xtract_spectral_inharmonicity(const double *data, const int N, const void *argv, double *result);
int xtract_spectral_slope(const double *data, const int N, const void *argv, double *result);
int xtract_spread(const double *data, const int N, const void *argv, double *result);
int xtract_tonality(const double *data, const int N, const void *argv, double *result);
int xtract_tristimulus_1(const double *data, const int N, const void *argv, double *result);
int xtract_tristimulus_2(const double *data, const int N, const void *argv, double *result);
int xtract_tristimulus_3(const double *data, const int N, const void *argv, double *result);
}
