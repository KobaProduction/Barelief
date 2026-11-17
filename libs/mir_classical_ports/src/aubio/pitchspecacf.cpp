// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2013 Paul Brossier <piem@aubio.org>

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


/** pitch specacf structure */
struct _aubio_pitchspecacf_t
{
  OwnedVector win;        /**< temporal weighting window */
  OwnedVector winput;     /**< windowed spectrum */
  OwnedFourier fft;   /**< fft object to compute*/
  OwnedVector fftout;     /**< Fourier transform output */
  OwnedVector sqrmag;     /**< square magnitudes */
  OwnedVector acf;        /**< auto correlation function */
  smpl_t tol;         /**< tolerance */
  smpl_t confidence;  /**< confidence */
};

aubio_pitchspecacf_t *
new_aubio_pitchspecacf (uint_t bufsize)
{
  auto owner=std::make_unique<aubio_pitchspecacf_t>();
  aubio_pitchspecacf_t* p=owner.get();
  p->fft = new_aubio_fft (bufsize);
  if (!p->fft) goto beach;
  p->win = new_aubio_window ("hanningz", bufsize);
  p->winput = new_fvec (bufsize);
  p->fftout = new_fvec (bufsize);
  p->sqrmag = new_fvec (bufsize);
  p->acf = new_fvec (bufsize / 2 + 1);
  p->tol = 1.;
  p->confidence = 0.;
  return owner.release();

beach:
  
  return NULL;
}

namespace {
void specacf_squared(aubio_pitchspecacf_t* p,const fvec_t* input) noexcept {
    for(uint_t l=0;l<input->length;++l)p->winput->data[l]=p->win->data[l]*input->data[l];
    aubio_fft_do_complex(p->fft,p->winput,p->fftout);
    for(uint_t l=0;l<input->length/2+1;++l)p->sqrmag->data[l]=SQR(p->fftout->data[l]);
}
}
void aubio_pitchspecacf_do(aubio_pitchspecacf_t* p,const fvec_t* input,fvec_t* output) {
    specacf_squared(p,input);aubio_fft_do_complex(p->fft,p->sqrmag,p->fftout);
    for(uint_t l=0;l<p->fftout->length/2+1;++l)p->acf->data[l]=p->fftout->data[l];
    uint_t tau=fvec_min_elem(p->acf);output->data[0]=fvec_quadratic_peak_pos(p->acf,tau)*2.;
}

void del_aubio_pitchspecacf(aubio_pitchspecacf_t* p) {delete p;}

smpl_t
aubio_pitchspecacf_get_confidence (const aubio_pitchspecacf_t * o) {
  // no confidence for now
  return o->confidence;
}

uint_t
aubio_pitchspecacf_set_tolerance (aubio_pitchspecacf_t * p, smpl_t tol)
{
  p->tol = tol;
  return 0;
}

smpl_t
aubio_pitchspecacf_get_tolerance (const aubio_pitchspecacf_t * p)
{
  return p->tol;
}

namespace {
bool compatible_specacf(const aubio_pitchspecacf_t* a,const aubio_pitchspecacf_t* b) noexcept {return a->win.compatible(b->win) && a->winput.compatible(b->winput) && a->fft.compatible(b->fft) && a->fftout.compatible(b->fftout) && a->sqrmag.compatible(b->sqrmag) && a->acf.compatible(b->acf);}
void controls_specacf(aubio_pitchspecacf_t* a,const aubio_pitchspecacf_t* b) noexcept {a->tol=b->tol;a->confidence=b->confidence;}
void buffers_specacf(aubio_pitchspecacf_t* a,const aubio_pitchspecacf_t* b) noexcept {a->win.copy_from(b->win);a->winput.copy_from(b->winput);a->fft.copy_from(b->fft);a->fftout.copy_from(b->fftout);a->sqrmag.copy_from(b->sqrmag);a->acf.copy_from(b->acf);}
}
aubio_pitchspecacf_t* clone_aubio_pitchspecacf_t(const aubio_pitchspecacf_t* source) {return new aubio_pitchspecacf_t(*source);}
bool copy_aubio_pitchspecacf_t(aubio_pitchspecacf_t* a,const aubio_pitchspecacf_t* b) noexcept {if(!compatible_specacf(a,b))return false;controls_specacf(a,b);buffers_specacf(a,b);return true;}
std::size_t bytes_aubio_pitchspecacf_t(const aubio_pitchspecacf_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->win)+owned_bytes(p->winput)+owned_bytes(p->fft)+owned_bytes(p->fftout)+owned_bytes(p->sqrmag)+owned_bytes(p->acf);return result;}
std::size_t required_aubio_pitchspecacf_t(uint_t n) noexcept {return sizeof(aubio_pitchspecacf_t)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+fft_required_bytes(n);}

void reconstruct_aubio_pitchspecacf_t(aubio_pitchspecacf_t* p) noexcept {fvec_zeros(p->winput);fvec_zeros(p->fftout);fvec_zeros(p->sqrmag);fvec_zeros(p->acf);p->confidence=0;}

}
