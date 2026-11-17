/* Part of LibXtract
 *
 * SPDX-FileCopyrightText: 2007 Jamie Bullock
 * SPDX-License-Identifier: Zlib
 */

/** \file xtract_macros_private.h: defines useful internal macros */

#ifndef BARELIEF_MIR_XTRACT_CONSTANTS_H
#define BARELIEF_MIR_XTRACT_CONSTANTS_H

#include <math.h>
#include <stdio.h>

#define XTRACT_SQ(a) ((a) * (a))
#define XTRACT_POW3(a) ((a) * (a) * (a))
#define XTRACT_POW4(a) ((a) * (a) * (a) * (a))
#define XTRACT_MIN(a, b) ((a) < (b) ? (a) : (b))
#define XTRACT_MAX(a, b) ((a) > (b) ? (a) : (b))
#define XTRACT_VERY_SMALL_NUMBER 2e-42
#define XTRACT_LOG_LIMIT XTRACT_VERY_SMALL_NUMBER
#define XTRACT_LOG_LIMIT_DB -96.0
#define XTRACT_DB_SCALE_OFFSET 96.0
#define XTRACT_VERY_BIG_NUMBER 2e42
#define XTRACT_LN_2 0.69314718055994531
#define XTRACT_SR_UPPER_LIMIT 192000.0
#define XTRACT_SR_LOWER_LIMIT 22050.0
#define XTRACT_SR_DEFAULT 44100.0
#define XTRACT_FUNDAMENTAL_DEFAULT 440.0

/* Clipping thresholds for the xtract_f0 time-domain tracker, as fractions of
 * the block's peak amplitude. Centre clipping spectrally flattens the signal
 * to suppress vocal-tract/formant structure (Sondhi 1968; Rabiner 1977, which
 * uses the same 0.3 centre-clip level); peak clipping caps large excursions. */
#define XTRACT_F0_PEAK_CLIP 0.8
#define XTRACT_F0_CENTRE_CLIP 0.3

#define XTRACT_CHECK_nyquist \
    if (!nyquist)            \
    nyquist = XTRACT_SR_DEFAULT / 2
#define XTRACT_CHECK_q \
    if (!q)            \
    q = XTRACT_SR_DEFAULT / N
#define XTRACT_GET_MAX max = result[m] > max ? result[m] : max
#define XTRACT_SET_FREQUENCY result[M + m] = n * q
#define XTRACT_IS_ODD(x) (x % 2 != 0 ? 1 : 0)
#define XTRACT_SR_LIMIT SR_UPPER_LIMIT
#define XTRACT_FFT_BANDS_MIN 16
#define XTRACT_FFT_BANDS_MAX 65536
#define XTRACT_FFT_BANDS_DEF 1024
#define XTRACT_SPEC_BW_MIN 0.168   /* Minimum spectral bandwidth \
                      (= SR_LOWER_LIMIT / FFT_BANDS_MAX*/
#define XTRACT_SPEC_BW_MAX 12000.0 /* SR_UPPER_LIMIT / FFT_BANDS_MIN */
#define XTRACT_SPEC_BW_DEF 43.066  /* SR_DEFAULT / FFT_BANDS_DEF */
#define XTRACT_ARRAY_ELEMENTS(_array) (sizeof(_array) / sizeof(_array[0]))
#define XTRACT_HPS_HARMONICS_MIN 2
#define XTRACT_HPS_HARMONICS_MAX 16
#define XTRACT_HPS_HARMONICS_DEF 3

#ifndef M_PI
#define M_PI 3.14159265358979323846264338327
#endif


#endif
