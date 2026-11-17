// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
#include "yin_search.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2003-2009 Paul Brossier <piem@aubio.org>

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


struct _aubio_pitchyin_t
{
  OwnedVector yin;
  smpl_t tol;
  uint_t peak_pos;
};


aubio_pitchyin_t *
new_aubio_pitchyin (uint_t bufsize)
{
  auto owner=std::make_unique<aubio_pitchyin_t>();
  aubio_pitchyin_t* o=owner.get();
  o->yin = new_fvec (bufsize / 2);
  o->tol = 0.15;
  o->peak_pos = 0;
  return owner.release();
}

void del_aubio_pitchyin(aubio_pitchyin_t* p) {delete p;}


/* all the above in one */
void aubio_pitchyin_do(aubio_pitchyin_t* p,const fvec_t* input,fvec_t* output) {
    fvec_t* yin=p->yin;YinCumulative cumulative;yin->data[0]=1.;
    for(uint_t tau=1;tau<yin->length;++tau){
        yin->data[tau]=yin_difference(input,yin->length,tau);cumulative.normalize(yin,tau);
        if(yin_candidate(yin,tau,p->tol)){p->peak_pos=tau-3;output->data[0]=fvec_quadratic_peak_pos(yin,p->peak_pos);return;}
    }
    p->peak_pos=fvec_min_elem(yin);output->data[0]=fvec_quadratic_peak_pos(yin,p->peak_pos);
}

smpl_t
aubio_pitchyin_get_confidence (aubio_pitchyin_t * o) {
  return 1. - o->yin->data[o->peak_pos];
}

uint_t
aubio_pitchyin_set_tolerance (aubio_pitchyin_t * o, smpl_t tol)
{
  o->tol = tol;
  return 0;
}

smpl_t
aubio_pitchyin_get_tolerance (aubio_pitchyin_t * o)
{
  return o->tol;
}

namespace {
bool compatible_yin(const aubio_pitchyin_t* a,const aubio_pitchyin_t* b) noexcept {return a->yin.compatible(b->yin);}
void controls_yin(aubio_pitchyin_t* a,const aubio_pitchyin_t* b) noexcept {a->tol=b->tol;a->peak_pos=b->peak_pos;}
void buffers_yin(aubio_pitchyin_t* a,const aubio_pitchyin_t* b) noexcept {a->yin.copy_from(b->yin);}
}
aubio_pitchyin_t* clone_aubio_pitchyin_t(const aubio_pitchyin_t* source) {return new aubio_pitchyin_t(*source);}
bool copy_aubio_pitchyin_t(aubio_pitchyin_t* a,const aubio_pitchyin_t* b) noexcept {if(!compatible_yin(a,b))return false;controls_yin(a,b);buffers_yin(a,b);return true;}
std::size_t bytes_aubio_pitchyin_t(const aubio_pitchyin_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->yin);return result;}
std::size_t required_aubio_pitchyin_t(uint_t n) noexcept {return sizeof(aubio_pitchyin_t)+sizeof(fvec_t)+(n/2)*sizeof(float);}

void reconstruct_aubio_pitchyin_t(aubio_pitchyin_t* p) noexcept {fvec_zeros(p->yin);p->peak_pos=0;}

}
