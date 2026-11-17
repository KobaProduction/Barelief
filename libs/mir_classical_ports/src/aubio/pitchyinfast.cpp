// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
#include "yin_search.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2003-2017 Paul Brossier <piem@aubio.org>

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

/* This algorithm was developed by A. de Cheveigné and H. Kawahara and
 * published in:
 *
 * de Cheveigné, A., Kawahara, H. (2002) "YIN, a fundamental frequency
 * estimator for speech and music", J. Acoust. Soc. Am. 111, 1917-1930.
 *
 * see http://recherche.ircam.fr/equipes/pcm/pub/people/cheveign.html
 */


struct _aubio_pitchyinfast_t
{
  OwnedVector yin;
  smpl_t tol;
  uint_t peak_pos;
  OwnedVector tmpdata;
  OwnedVector sqdiff;
  OwnedVector kernel;
  OwnedVector samples_fft;
  OwnedVector kernel_fft;
  OwnedFourier fft;
};

aubio_pitchyinfast_t *
new_aubio_pitchyinfast (uint_t bufsize)
{
  auto owner=std::make_unique<aubio_pitchyinfast_t>();
  aubio_pitchyinfast_t* o=owner.get();
  o->yin = new_fvec (bufsize / 2);
  o->tmpdata = new_fvec (bufsize);
  o->sqdiff = new_fvec (bufsize / 2);
  o->kernel = new_fvec (bufsize);
  o->samples_fft = new_fvec (bufsize);
  o->kernel_fft = new_fvec (bufsize);
  o->fft = new_aubio_fft (bufsize);
  if (!o->yin || !o->tmpdata || !o->tmpdata || !o->sqdiff
      || !o->kernel || !o->samples_fft || !o->kernel || !o->fft)
  {
    
    return NULL;
  }
  o->tol = 0.15;
  o->peak_pos = 0;
  return owner.release();
}

void del_aubio_pitchyinfast(aubio_pitchyinfast_t* p) {delete p;}

/* all the above in one */
namespace {
void yinfast_power(aubio_pitchyinfast_t* p,const fvec_t* input) noexcept {
    fvec_t* squares=p->tmpdata;uint_t w=p->yin->length;
    fvec_weighted_copy(input,input,squares);fvec_t slice(w,squares->data);p->sqdiff->data[0]=fvec_sum(&slice);
    for(uint_t tau=1;tau<w;++tau){p->sqdiff->data[tau]=p->sqdiff->data[tau-1];p->sqdiff->data[tau]-=squares->data[tau-1];p->sqdiff->data[tau]+=squares->data[w+tau-1];}
    fvec_add(p->sqdiff,p->sqdiff->data[0]);
}
void yinfast_kernel(aubio_pitchyinfast_t* p,const fvec_t* input) noexcept {
    aubio_fft_do_complex(p->fft,input,p->samples_fft);uint_t w=p->yin->length;
    fvec_t slice(w,input->data),kernel(w,p->kernel->data+1);fvec_copy(&slice,&kernel);fvec_rev(&kernel);
    aubio_fft_do_complex(p->fft,p->kernel,p->kernel_fft);
}
void yinfast_product(aubio_pitchyinfast_t* p) noexcept {
    fvec_t* product=p->tmpdata;uint_t b=p->tmpdata->length,w=p->yin->length;
    product->data[0]=p->kernel_fft->data[0]*p->samples_fft->data[0];
    for(uint_t tau=1;tau<w;++tau){product->data[tau]=p->kernel_fft->data[tau]*p->samples_fft->data[tau];product->data[tau]-=p->kernel_fft->data[b-tau]*p->samples_fft->data[b-tau];}
    product->data[w]=p->kernel_fft->data[w]*p->samples_fft->data[w];
    for(uint_t tau=1;tau<w;++tau){product->data[b-tau]=p->kernel_fft->data[b-tau]*p->samples_fft->data[tau];product->data[b-tau]+=p->kernel_fft->data[tau]*p->samples_fft->data[b-tau];}
}
void yinfast_difference(aubio_pitchyinfast_t* p) noexcept {
    yinfast_product(p);aubio_fft_rdo_complex(p->fft,p->tmpdata,p->samples_fft);uint_t w=p->yin->length;
    for(uint_t tau=0;tau<w;++tau)p->yin->data[tau]=p->sqdiff->data[tau]-2.*p->samples_fft->data[tau+w];
}
}
void aubio_pitchyinfast_do(aubio_pitchyinfast_t* p,const fvec_t* input,fvec_t* output) {
    yinfast_power(p,input);yinfast_kernel(p,input);yinfast_difference(p);fvec_zeros(output);
    p->peak_pos=yin_search(p->yin,p->tol);output->data[0]=fvec_quadratic_peak_pos(p->yin,p->peak_pos);
}


smpl_t
aubio_pitchyinfast_get_confidence (aubio_pitchyinfast_t * o) {
  return 1. - o->yin->data[o->peak_pos];
}

uint_t
aubio_pitchyinfast_set_tolerance (aubio_pitchyinfast_t * o, smpl_t tol)
{
  o->tol = tol;
  return 0;
}

smpl_t
aubio_pitchyinfast_get_tolerance (aubio_pitchyinfast_t * o)
{
  return o->tol;
}

namespace {
bool compatible_yinfast(const aubio_pitchyinfast_t* a,const aubio_pitchyinfast_t* b) noexcept {return a->yin.compatible(b->yin) && a->tmpdata.compatible(b->tmpdata) && a->sqdiff.compatible(b->sqdiff) && a->kernel.compatible(b->kernel) && a->samples_fft.compatible(b->samples_fft) && a->kernel_fft.compatible(b->kernel_fft) && a->fft.compatible(b->fft);}
void controls_yinfast(aubio_pitchyinfast_t* a,const aubio_pitchyinfast_t* b) noexcept {a->tol=b->tol;a->peak_pos=b->peak_pos;}
void buffers_yinfast(aubio_pitchyinfast_t* a,const aubio_pitchyinfast_t* b) noexcept {a->yin.copy_from(b->yin);a->tmpdata.copy_from(b->tmpdata);a->sqdiff.copy_from(b->sqdiff);a->kernel.copy_from(b->kernel);a->samples_fft.copy_from(b->samples_fft);a->kernel_fft.copy_from(b->kernel_fft);a->fft.copy_from(b->fft);}
}
aubio_pitchyinfast_t* clone_aubio_pitchyinfast_t(const aubio_pitchyinfast_t* source) {return new aubio_pitchyinfast_t(*source);}
bool copy_aubio_pitchyinfast_t(aubio_pitchyinfast_t* a,const aubio_pitchyinfast_t* b) noexcept {if(!compatible_yinfast(a,b))return false;controls_yinfast(a,b);buffers_yinfast(a,b);return true;}
std::size_t bytes_aubio_pitchyinfast_t(const aubio_pitchyinfast_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->yin)+owned_bytes(p->tmpdata)+owned_bytes(p->sqdiff)+owned_bytes(p->kernel)+owned_bytes(p->samples_fft)+owned_bytes(p->kernel_fft)+owned_bytes(p->fft);return result;}
std::size_t required_aubio_pitchyinfast_t(uint_t n) noexcept {return sizeof(aubio_pitchyinfast_t)+sizeof(fvec_t)+(n/2)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n/2)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+fft_required_bytes(n);}

void reconstruct_aubio_pitchyinfast_t(aubio_pitchyinfast_t* p) noexcept {fvec_zeros(p->yin);fvec_zeros(p->tmpdata);fvec_zeros(p->sqdiff);fvec_zeros(p->kernel);fvec_zeros(p->samples_fft);fvec_zeros(p->kernel_fft);p->peak_pos=0;}

}
