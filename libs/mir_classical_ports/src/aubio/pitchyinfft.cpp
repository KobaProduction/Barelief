// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
#include "yin_search.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2003-2013 Paul Brossier <piem@aubio.org>

  This file is part of aubio.

  aubio is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  aubio is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with aubio.  If not, see <http://www.gnu.org/licenses/>.

*/


/** pitch yinfft structure */
struct _aubio_pitchyinfft_t
{
  OwnedVector win;        /**< temporal weighting window */
  OwnedVector winput;     /**< windowed spectrum */
  OwnedVector sqrmag;     /**< square difference function */
  OwnedVector weight;     /**< spectral weighting window (psychoacoustic model) */
  OwnedVector fftout;     /**< Fourier transform output */
  OwnedFourier fft;   /**< fft object to compute square difference function */
  OwnedVector yinfft;     /**< Yin function */
  smpl_t tol;         /**< Yin tolerance */
  uint_t peak_pos;    /**< currently selected peak pos*/
  uint_t short_period; /** shortest period under which to check for octave error */
};

static const smpl_t freqs[] = {
     0.,    20.,    25.,   31.5,    40.,    50.,    63.,    80.,   100.,   125.,
   160.,   200.,   250.,   315.,   400.,   500.,   630.,   800.,  1000.,  1250.,
  1600.,  2000.,  2500.,  3150.,  4000.,  5000.,  6300.,  8000.,  9000., 10000.,
 12500., 15000., 20000., 25100., -1.
};

static const smpl_t weight[] = {
  -75.8,  -70.1,  -60.8,  -52.1,  -44.2,  -37.5,  -31.3,  -25.6,  -20.9,  -16.5,
  -12.6,  -9.60,  -7.00,  -4.70,  -3.00,  -1.80,  -0.80,  -0.20,  -0.00,   0.50,
   1.60,   3.20,   5.40,   7.80,   8.10,   5.30,  -2.40,  -11.1,  -12.8,  -12.2,
  -7.40,  -17.8,  -17.8,  -17.8
};

namespace {
smpl_t yinfft_weight(smpl_t frequency,uint_t& j) noexcept {
    constexpr uint_t last=sizeof(weight)/sizeof(weight[0])-1;
    while(j<last && frequency>freqs[j] && freqs[j]>0)++j;
    if(j==last && frequency>freqs[last])return DB2LIN(weight[last]);
    smpl_t a0=weight[j-1],f0=freqs[j-1],a1=weight[j],f1=freqs[j],value=0.;
    if(f0==f1)value=a0;
    else if(f0==0)value=(a1-a0)/f1*frequency+a0;
    else value=(a1-a0)/(f1-f0)*frequency+(a0-(a1-a0)/(f1/f0-1.));
    while(j<last && frequency>freqs[j])++j;return DB2LIN(value);
}
void yinfft_weights(aubio_pitchyinfft_t* p,uint_t rate,uint_t n) noexcept {
    uint_t j=1;
    for(uint_t i=0;i<p->weight->length;++i){smpl_t frequency=smpl_t(i)/smpl_t(n)*smpl_t(rate);p->weight->data[i]=yinfft_weight(frequency,j);}
}
void yinfft_buffers(aubio_pitchyinfft_t* p,uint_t n) {
    p->fftout=new_fvec(n);p->sqrmag=new_fvec(n);p->yinfft=new_fvec(n/2+1);
    p->tol=.85;p->peak_pos=0;p->win=new_aubio_window("hanningz",n);p->weight=new_fvec(n/2+1);
}
}
aubio_pitchyinfft_t* new_aubio_pitchyinfft(uint_t rate,uint_t n) {
    auto owner=std::make_unique<aubio_pitchyinfft_t>();auto* p=owner.get();
    p->winput=new_fvec(n);p->fft=new_aubio_fft(n);if(!p->fft)return nullptr;
    yinfft_buffers(p,n);yinfft_weights(p,rate,n);p->short_period=uint_t(ROUND(rate/1300.));return owner.release();
}


namespace {
void yinfft_weighted_spectrum(aubio_pitchyinfft_t* p,const fvec_t* input) noexcept {
    fvec_weighted_copy(input,p->win,p->winput);aubio_fft_do_complex(p->fft,p->winput,p->fftout);
    fvec_t* fft=p->fftout;uint_t n=fft->length;
    p->sqrmag->data[0]=SQR(fft->data[0]);p->sqrmag->data[0]*=p->weight->data[0];
    for(uint_t i=1;i<n/2;++i){p->sqrmag->data[i]=SQR(fft->data[i])+SQR(fft->data[n-i]);p->sqrmag->data[i]*=p->weight->data[i];p->sqrmag->data[n-i]=p->sqrmag->data[i];}
    p->sqrmag->data[n/2]=SQR(fft->data[n/2]);p->sqrmag->data[n/2]*=p->weight->data[n/2];
}
void yinfft_cumulative(aubio_pitchyinfft_t* p) noexcept {
    smpl_t sum=0.;for(uint_t i=0;i<p->fftout->length/2+1;++i)sum+=p->sqrmag->data[i];sum*=2.;
    aubio_fft_do_complex(p->fft,p->sqrmag,p->fftout);p->yinfft->data[0]=1.;YinCumulative cumulative;
    for(uint_t tau=1;tau<p->yinfft->length;++tau){p->yinfft->data[tau]=sum-p->fftout->data[tau];cumulative.normalize(p->yinfft,tau);}
}
void yinfft_pick(aubio_pitchyinfft_t* p,uint_t tau,fvec_t* output) noexcept {
    if(tau>p->short_period){output->data[0]=fvec_quadratic_peak_pos(p->yinfft,tau);return;}
    uint_t halfperiod=FLOOR(tau/2+.5);p->peak_pos=p->yinfft->data[halfperiod]<p->tol?halfperiod:tau;
    output->data[0]=fvec_quadratic_peak_pos(p->yinfft,p->peak_pos);
}
}
void aubio_pitchyinfft_do(aubio_pitchyinfft_t* p,const fvec_t* input,fvec_t* output) {
    yinfft_weighted_spectrum(p,input);yinfft_cumulative(p);uint_t tau=fvec_min_elem(p->yinfft);
    if(p->yinfft->data[tau]<p->tol)yinfft_pick(p,tau,output);else{p->peak_pos=0;output->data[0]=0.;}
}


void del_aubio_pitchyinfft(aubio_pitchyinfft_t* p) {delete p;}

smpl_t
aubio_pitchyinfft_get_confidence (aubio_pitchyinfft_t * o) {
  return 1. - o->yinfft->data[o->peak_pos];
}

uint_t
aubio_pitchyinfft_set_tolerance (aubio_pitchyinfft_t * p, smpl_t tol)
{
  p->tol = tol;
  return 0;
}

smpl_t
aubio_pitchyinfft_get_tolerance (aubio_pitchyinfft_t * p)
{
  return p->tol;
}

namespace {
bool compatible_yinfft(const aubio_pitchyinfft_t* a,const aubio_pitchyinfft_t* b) noexcept {return a->win.compatible(b->win) && a->winput.compatible(b->winput) && a->sqrmag.compatible(b->sqrmag) && a->weight.compatible(b->weight) && a->fftout.compatible(b->fftout) && a->fft.compatible(b->fft) && a->yinfft.compatible(b->yinfft);}
void controls_yinfft(aubio_pitchyinfft_t* a,const aubio_pitchyinfft_t* b) noexcept {a->tol=b->tol;a->peak_pos=b->peak_pos;a->short_period=b->short_period;}
void buffers_yinfft(aubio_pitchyinfft_t* a,const aubio_pitchyinfft_t* b) noexcept {a->win.copy_from(b->win);a->winput.copy_from(b->winput);a->sqrmag.copy_from(b->sqrmag);a->weight.copy_from(b->weight);a->fftout.copy_from(b->fftout);a->fft.copy_from(b->fft);a->yinfft.copy_from(b->yinfft);}
}
aubio_pitchyinfft_t* clone_aubio_pitchyinfft_t(const aubio_pitchyinfft_t* source) {return new aubio_pitchyinfft_t(*source);}
bool copy_aubio_pitchyinfft_t(aubio_pitchyinfft_t* a,const aubio_pitchyinfft_t* b) noexcept {if(!compatible_yinfft(a,b))return false;controls_yinfft(a,b);buffers_yinfft(a,b);return true;}
std::size_t bytes_aubio_pitchyinfft_t(const aubio_pitchyinfft_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->win)+owned_bytes(p->winput)+owned_bytes(p->sqrmag)+owned_bytes(p->weight)+owned_bytes(p->fftout)+owned_bytes(p->fft)+owned_bytes(p->yinfft);return result;}
std::size_t required_aubio_pitchyinfft_t(uint_t n) noexcept {return sizeof(aubio_pitchyinfft_t)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+fft_required_bytes(n);}

void reconstruct_aubio_pitchyinfft_t(aubio_pitchyinfft_t* p) noexcept {fvec_zeros(p->winput);fvec_zeros(p->sqrmag);fvec_zeros(p->fftout);fvec_zeros(p->yinfft);p->peak_pos=0;}

}
