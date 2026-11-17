// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <vector>
#include <limits>
#define HAVE_NOOPT 1
#define UNUSED
#define ELEM_SWAP(a,b) std::swap(a,b)
#define SQR(x) ((x)*(x))
#define ABS fabsf
#define POW powf
#define SQRT sqrtf
#define COS cosf
#define SIN sinf
#define ATAN2 atan2f
// Pinned oracle/source C99 profile: aubio_priv.h __STRICT_ANSI__ redirects
// floorf to floor. Preserve double argument evaluation before flooring.
#define FLOOR(x) std::floor(double(x))
#define ROUND(x) FLOOR((x)+.5)
#define LOG logf
#define LOG10 log10f
#define EXP expf
#define PI (3.14159265358979323846)
#define TWO_PI (PI*2.)
#define MAX(a,b) ((a)>(b)?(a):(b))
#define MIN(a,b) ((a)<(b)?(a):(b))
#define DB2LIN(g) (POW(10.,(g)*.05f))
#define AUBIO_NEW(T) (new T{})
#define AUBIO_ARRAY(T,n) (new T[n]{})
#define AUBIO_MEMCPY std::memcpy
#define AUBIO_MEMSET std::memset
namespace mir_fourier::detail {class AubioOouraPlan;}
namespace mir_classical_ports::aubio::detail {
using smpl_t=float;using lsmp_t=double;using uint_t=unsigned int;using sint_t=int;using char_t=char;
// Views do not retain inputs. Owned storage is explicit for cold prepared stages.
struct fvec_t {
    uint_t length=0;float* data=nullptr;
    std::vector<float> storage;
    fvec_t()=default;
    explicit fvec_t(uint_t n):length(n),storage(n){data=storage.data();}
    fvec_t(uint_t n,float* ptr):length(n),data(ptr){}
};
struct cvec_t {
    uint_t length=0;float* norm=nullptr;float* phas=nullptr;
    std::vector<float> magnitudes,phases;
    cvec_t()=default;
    explicit cvec_t(uint_t n):length(n/2+1),magnitudes(length),phases(length){norm=magnitudes.data();phas=phases.data();}
};
fvec_t* new_fvec(uint_t);
void del_fvec(fvec_t*);
cvec_t* new_cvec(uint_t);
void del_cvec(cvec_t*);
fvec_t* new_aubio_window(const char*,uint_t);
using aubio_fft_t=mir_fourier::detail::AubioOouraPlan;
aubio_fft_t* new_aubio_fft(uint_t);
void del_aubio_fft(aubio_fft_t*);
fvec_t* clone_native(const fvec_t*);
cvec_t* clone_native(const cvec_t*);
aubio_fft_t* clone_native(const aubio_fft_t*);
bool compatible_native(const fvec_t*,const fvec_t*) noexcept;
bool compatible_native(const cvec_t*,const cvec_t*) noexcept;
bool compatible_native(const aubio_fft_t*,const aubio_fft_t*) noexcept;
bool copy_native(fvec_t*,const fvec_t*) noexcept;
bool copy_native(cvec_t*,const cvec_t*) noexcept;
bool copy_native(aubio_fft_t*,const aubio_fft_t*) noexcept;
std::size_t owned_bytes(const fvec_t*) noexcept;
std::size_t owned_bytes(const cvec_t*) noexcept;
std::size_t owned_bytes(const aubio_fft_t*) noexcept;
std::size_t fft_required_bytes(uint_t) noexcept;
void aubio_fft_do_complex(aubio_fft_t*,const fvec_t*,fvec_t*);
void aubio_fft_rdo_complex(aubio_fft_t*,const fvec_t*,fvec_t*);
void aubio_fft_do(aubio_fft_t*,const fvec_t*,cvec_t*);
struct _aubio_pitchyin_t;using aubio_pitchyin_t=_aubio_pitchyin_t;
struct _aubio_pitchyinfast_t;using aubio_pitchyinfast_t=_aubio_pitchyinfast_t;
struct _aubio_pitchyinfft_t;using aubio_pitchyinfft_t=_aubio_pitchyinfft_t;
struct _aubio_pitchspecacf_t;using aubio_pitchspecacf_t=_aubio_pitchspecacf_t;
struct _aubio_pitchfcomb_t;using aubio_pitchfcomb_t=_aubio_pitchfcomb_t;
struct _aubio_spectralpeak_t;using aubio_spectralpeak_t=_aubio_spectralpeak_t;
struct _aubio_pitchmcomb_t;using aubio_pitchmcomb_t=_aubio_pitchmcomb_t;
struct _aubio_spectralcandidate_t;using aubio_spectralcandidate_t=_aubio_spectralcandidate_t;
struct _aubio_pitchschmitt_t;using aubio_pitchschmitt_t=_aubio_pitchschmitt_t;
smpl_t
fvec_sum (fvec_t * s);
uint_t
fvec_min_elem (fvec_t * s);
smpl_t
fvec_alpha_norm (fvec_t * o, smpl_t alpha);
void fvec_rev(fvec_t *s);
uint_t fvec_peakpick(const fvec_t * onset, uint_t pos);
void
fvec_add (fvec_t * o, smpl_t val);
smpl_t
aubio_level_lin (const fvec_t * f);
smpl_t
fvec_min (fvec_t * s);
smpl_t fvec_quadratic_peak_pos (const fvec_t * x, uint_t pos);
void fvec_set_all (fvec_t *s, smpl_t val);
void fvec_zeros(fvec_t *s);
void fvec_copy(const fvec_t *s, fvec_t *t);
smpl_t fvec_median (fvec_t * input);
smpl_t
fvec_local_hfc (fvec_t * v);
void fvec_adapt_thres(fvec_t * vec, fvec_t * tmp,
    uint_t post, uint_t pre);
void
fvec_min_removal (fvec_t * v);
smpl_t
fvec_moving_thres (fvec_t * vec, fvec_t * tmpvec,
    uint_t post, uint_t pre, uint_t pos);
void fvec_weighted_copy(const fvec_t *in, const fvec_t *weight, fvec_t *out);
void
fvec_alpha_normalise (fvec_t * o, smpl_t alpha);
smpl_t
aubio_miditofreq (smpl_t midi);
smpl_t
aubio_unwrap2pi (smpl_t phase);
struct aubio_specdesc_t;
smpl_t
cvec_sum (const cvec_t * s);
smpl_t
cvec_mean (const cvec_t * s);
smpl_t
cvec_centroid (const cvec_t * spec);
smpl_t
cvec_moment (const cvec_t * spec, uint_t order);
void
aubio_specdesc_centroid (aubio_specdesc_t * o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_spread (aubio_specdesc_t * o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_skewness (aubio_specdesc_t * o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_kurtosis (aubio_specdesc_t * o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_slope (aubio_specdesc_t * o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_decrease (aubio_specdesc_t *o UNUSED, const cvec_t * spec,
    fvec_t * desc);
void
aubio_specdesc_rolloff (aubio_specdesc_t *o UNUSED, const cvec_t * spec,
    fvec_t *desc);

aubio_pitchyin_t *
new_aubio_pitchyin (uint_t bufsize);
void
del_aubio_pitchyin (aubio_pitchyin_t * o);
void
aubio_pitchyin_do (aubio_pitchyin_t * o, const fvec_t * input, fvec_t * out);
smpl_t
aubio_pitchyin_get_confidence (aubio_pitchyin_t * o);
uint_t
aubio_pitchyin_set_tolerance (aubio_pitchyin_t * o, smpl_t tol);
smpl_t
aubio_pitchyin_get_tolerance (aubio_pitchyin_t * o);
aubio_pitchyinfast_t *
new_aubio_pitchyinfast (uint_t bufsize);
void
del_aubio_pitchyinfast (aubio_pitchyinfast_t * o);
void
aubio_pitchyinfast_do (aubio_pitchyinfast_t * o, const fvec_t * input, fvec_t * out);
smpl_t
aubio_pitchyinfast_get_confidence (aubio_pitchyinfast_t * o);
uint_t
aubio_pitchyinfast_set_tolerance (aubio_pitchyinfast_t * o, smpl_t tol);
smpl_t
aubio_pitchyinfast_get_tolerance (aubio_pitchyinfast_t * o);
aubio_pitchyinfft_t *
new_aubio_pitchyinfft (uint_t samplerate, uint_t bufsize);
void
aubio_pitchyinfft_do (aubio_pitchyinfft_t * p, const fvec_t * input, fvec_t * output);
void
del_aubio_pitchyinfft (aubio_pitchyinfft_t * p);
smpl_t
aubio_pitchyinfft_get_confidence (aubio_pitchyinfft_t * o);
uint_t
aubio_pitchyinfft_set_tolerance (aubio_pitchyinfft_t * p, smpl_t tol);
smpl_t
aubio_pitchyinfft_get_tolerance (aubio_pitchyinfft_t * p);
aubio_pitchspecacf_t *
new_aubio_pitchspecacf (uint_t bufsize);
void
aubio_pitchspecacf_do (aubio_pitchspecacf_t * p, const fvec_t * input, fvec_t * output);
void
del_aubio_pitchspecacf (aubio_pitchspecacf_t * p);
smpl_t
aubio_pitchspecacf_get_confidence (const aubio_pitchspecacf_t * o);
uint_t
aubio_pitchspecacf_set_tolerance (aubio_pitchspecacf_t * p, smpl_t tol);
smpl_t
aubio_pitchspecacf_get_tolerance (const aubio_pitchspecacf_t * p);
aubio_pitchfcomb_t *
new_aubio_pitchfcomb (uint_t bufsize, uint_t hopsize);
void
aubio_pitchfcomb_do (aubio_pitchfcomb_t * p, const fvec_t * input, fvec_t * output);
void
del_aubio_pitchfcomb (aubio_pitchfcomb_t * p);
void
aubio_pitchmcomb_do (aubio_pitchmcomb_t * p, const cvec_t * fftgrain, fvec_t * output);
void
aubio_pitchmcomb_spectral_pp (aubio_pitchmcomb_t * p, const fvec_t * newmag);
void
aubio_pitchmcomb_combdet (aubio_pitchmcomb_t * p, const fvec_t * newmag);
uint_t
aubio_pitchmcomb_quadpick (aubio_spectralpeak_t * spectral_peaks, const fvec_t * X);
uint_t
aubio_pitchmcomb_get_root_peak (aubio_spectralpeak_t * peaks, uint_t length);
aubio_pitchmcomb_t *
new_aubio_pitchmcomb (uint_t bufsize, uint_t hopsize);
void
del_aubio_pitchmcomb (aubio_pitchmcomb_t * p);
aubio_pitchschmitt_t *
new_aubio_pitchschmitt (uint_t size);
void
aubio_pitchschmitt_do (aubio_pitchschmitt_t * p, const fvec_t * input,
    fvec_t * output);
smpl_t
aubio_schmittS16LE (aubio_pitchschmitt_t * p, uint_t nframes,
    signed short int *indata);
void
del_aubio_pitchschmitt (aubio_pitchschmitt_t * p);
aubio_pitchyin_t* clone_aubio_pitchyin_t(const aubio_pitchyin_t*);
bool copy_aubio_pitchyin_t(aubio_pitchyin_t*,const aubio_pitchyin_t*) noexcept;
std::size_t bytes_aubio_pitchyin_t(const aubio_pitchyin_t*) noexcept;
std::size_t required_aubio_pitchyin_t(uint_t) noexcept;
aubio_pitchyinfast_t* clone_aubio_pitchyinfast_t(const aubio_pitchyinfast_t*);
bool copy_aubio_pitchyinfast_t(aubio_pitchyinfast_t*,const aubio_pitchyinfast_t*) noexcept;
std::size_t bytes_aubio_pitchyinfast_t(const aubio_pitchyinfast_t*) noexcept;
std::size_t required_aubio_pitchyinfast_t(uint_t) noexcept;
aubio_pitchyinfft_t* clone_aubio_pitchyinfft_t(const aubio_pitchyinfft_t*);
bool copy_aubio_pitchyinfft_t(aubio_pitchyinfft_t*,const aubio_pitchyinfft_t*) noexcept;
std::size_t bytes_aubio_pitchyinfft_t(const aubio_pitchyinfft_t*) noexcept;
std::size_t required_aubio_pitchyinfft_t(uint_t) noexcept;
aubio_pitchspecacf_t* clone_aubio_pitchspecacf_t(const aubio_pitchspecacf_t*);
bool copy_aubio_pitchspecacf_t(aubio_pitchspecacf_t*,const aubio_pitchspecacf_t*) noexcept;
std::size_t bytes_aubio_pitchspecacf_t(const aubio_pitchspecacf_t*) noexcept;
std::size_t required_aubio_pitchspecacf_t(uint_t) noexcept;
aubio_pitchfcomb_t* clone_aubio_pitchfcomb_t(const aubio_pitchfcomb_t*);
bool copy_aubio_pitchfcomb_t(aubio_pitchfcomb_t*,const aubio_pitchfcomb_t*) noexcept;
std::size_t bytes_aubio_pitchfcomb_t(const aubio_pitchfcomb_t*) noexcept;
std::size_t required_aubio_pitchfcomb_t(uint_t) noexcept;
aubio_pitchmcomb_t* clone_aubio_pitchmcomb_t(const aubio_pitchmcomb_t*);
bool copy_aubio_pitchmcomb_t(aubio_pitchmcomb_t*,const aubio_pitchmcomb_t*) noexcept;
std::size_t bytes_aubio_pitchmcomb_t(const aubio_pitchmcomb_t*) noexcept;
std::size_t required_aubio_pitchmcomb_t(uint_t) noexcept;
aubio_pitchschmitt_t* clone_aubio_pitchschmitt_t(const aubio_pitchschmitt_t*);
bool copy_aubio_pitchschmitt_t(aubio_pitchschmitt_t*,const aubio_pitchschmitt_t*) noexcept;
std::size_t bytes_aubio_pitchschmitt_t(const aubio_pitchschmitt_t*) noexcept;
std::size_t required_aubio_pitchschmitt_t(uint_t) noexcept;
void reconstruct_aubio_pitchyin_t(aubio_pitchyin_t*) noexcept;
void reconstruct_aubio_pitchyinfast_t(aubio_pitchyinfast_t*) noexcept;
void reconstruct_aubio_pitchyinfft_t(aubio_pitchyinfft_t*) noexcept;
void reconstruct_aubio_pitchspecacf_t(aubio_pitchspecacf_t*) noexcept;
void reconstruct_aubio_pitchfcomb_t(aubio_pitchfcomb_t*) noexcept;
void reconstruct_aubio_pitchschmitt_t(aubio_pitchschmitt_t*) noexcept;
void reconstruct_aubio_pitchmcomb_t(aubio_pitchmcomb_t*) noexcept;
}
