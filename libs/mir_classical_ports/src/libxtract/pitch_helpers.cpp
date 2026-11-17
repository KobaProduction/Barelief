// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48, Jamie Bullock. Local C++ dependency decomposition.
#include "private.h"
namespace mir_classical_ports::libxtract {
double hps_score(const double *data, const int i, const int off, const int R)
{
    double score = 0.0;
    int r;

    for (r = 1; r <= R; ++r)
    {
        const double magnitude = data[r * (i + off) - off];

        score += log(magnitude < XTRACT_LOG_LIMIT ? XTRACT_LOG_LIMIT : magnitude);
    }

    return score;
}
void mcleod_interpolate(const double *nsdf, const int tau, double *offset, double *height)
{
    const double a = nsdf[tau - 1];
    const double b = nsdf[tau];
    const double c = nsdf[tau + 1];
    const double denom = a - 2.0 * b + c;

    if (denom == 0.0)
    {
        *offset = 0.0;
        *height = b;
        return;
    }

    *offset = 0.5 * (a - c) / denom;
    *height = XTRACT_MIN(b - 0.125 * (a - c) * (a - c) / denom, 1.0);
}
double mcleod_peak_height(const double *nsdf, const int tau)
{
    double offset, height;

    mcleod_interpolate(nsdf, tau, &offset, &height);

    return height;
}
int mcleod_lags(const int N)
{
    return XTRACT_MIN(N / 2 + 1, N - 1);
}
void mcleod_nsdf(const double *data, const int N, const int lags, double *nsdf)
{
    int tau, n;

    for (tau = 0; tau <= lags; tau++)
    {
        double r_tau = 0.0;
        double m_tau = 0.0;

        for (n = 0; n < N - tau; n++)
        {
            r_tau += data[n] * data[n + tau];
            m_tau += data[n] * data[n] + data[n + tau] * data[n + tau];
        }
        nsdf[tau] = (m_tau > 0.0) ? 2.0 * r_tau / m_tau : 0.0;
    }
}
int mcleod_next_key_maximum(const double *nsdf, const int lags, int *scan, int *peak)
{
    int tau = *scan;

    while (tau < lags && !(nsdf[tau] > 0.0 && nsdf[tau - 1] <= 0.0))
        tau++;

    if (tau >= lags)
    {
        *scan = lags;
        return 0;
    }

    *peak = tau;
    while (++tau < lags && nsdf[tau] > 0.0)
    {
        if (nsdf[tau] > nsdf[*peak])
            *peak = tau;
    }
    *scan = tau;

    return !(*peak == lags - 1 && nsdf[lags] > nsdf[*peak]);
}
int mcleod_highest_key_maximum(const double *nsdf, const int lags, double *highest)
{
    int scan = 1, peak, found = 0;

    *highest = 0.0;
    while (mcleod_next_key_maximum(nsdf, lags, &scan, &peak))
    {
        *highest = XTRACT_MAX(*highest, mcleod_peak_height(nsdf, peak));
        found = 1;
    }

    return found;
}
int mcleod_pitch_peak(const double *nsdf, const int lags, int *peak)
{
    const double threshold = 0.8;
    double highest, cutoff;
    int scan = 1;

    if (!mcleod_highest_key_maximum(nsdf, lags, &highest) || highest < 0.01)
        return 0;

    cutoff = threshold * highest;
    while (mcleod_next_key_maximum(nsdf, lags, &scan, peak))
    {
        if (mcleod_peak_height(nsdf, *peak) >= cutoff)
            return 1;
    }

    return 0;
}
}
