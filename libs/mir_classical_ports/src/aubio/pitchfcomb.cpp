// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2004, 2005  Mario Lang <mlang@delysid.org>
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


#define MAX_PEAKS 8

typedef struct
{
  smpl_t bin;
  smpl_t db;
} aubio_fpeak_t;

struct _aubio_pitchfcomb_t
{
  uint_t fftSize;
  uint_t stepSize;
  uint_t rate;
  OwnedVector winput;
  OwnedVector win;
  OwnedSpectrum fftOut;
  OwnedVector fftLastPhase;
  OwnedFourier fft;
};

aubio_pitchfcomb_t *
new_aubio_pitchfcomb (uint_t bufsize, uint_t hopsize)
{
  auto owner=std::make_unique<aubio_pitchfcomb_t>();
  aubio_pitchfcomb_t* p=owner.get();
  p->fftSize = bufsize;
  p->stepSize = hopsize;
  p->fft = new_aubio_fft (bufsize);
  if (!p->fft) goto beach;
  p->winput = new_fvec (bufsize);
  p->fftOut = new_cvec (bufsize);
  p->fftLastPhase = new_fvec (bufsize);
  p->win = new_aubio_window ("hanning", bufsize);
  return owner.release();

beach:
  
  return NULL;
}

/* input must be stepsize long */
namespace {
void fcomb_window(aubio_pitchfcomb_t* p,const fvec_t* input) noexcept {
    for(uint_t k=0;k<input->length;++k)p->winput->data[k]=p->win->data[k]*input->data[k];
    aubio_fft_do(p->fft,p->winput,p->fftOut);
}
aubio_fpeak_t fcomb_bin(aubio_pitchfcomb_t* p,uint_t k,smpl_t phase_difference) noexcept {
    smpl_t magnitude=20.*LOG10(2.*p->fftOut->norm[k]/smpl_t(p->fftSize));
    smpl_t phase=p->fftOut->phas[k],tmp=phase-p->fftLastPhase->data[k];p->fftLastPhase->data[k]=phase;
    tmp-=smpl_t(k)*phase_difference;tmp=aubio_unwrap2pi(tmp);tmp=p->fftSize/smpl_t(p->stepSize)*tmp/TWO_PI;
    return {smpl_t(k)+tmp,magnitude};
}
void fcomb_push(aubio_fpeak_t* peaks,aubio_fpeak_t candidate) noexcept {
    if(candidate.bin>0. && candidate.db>peaks[0].db){std::memmove(peaks+1,peaks,sizeof(aubio_fpeak_t)*(MAX_PEAKS-1));peaks[0]=candidate;}
}
void fcomb_harmonic(const aubio_fpeak_t* peaks,uint_t l,uint_t& maxharm,uint_t& selected) noexcept {
    for(sint_t harmonic=5;harmonic>1;--harmonic){
        if(peaks[0].bin/peaks[l].bin<harmonic+.02 && peaks[0].bin/peaks[l].bin>harmonic-.02){
            if(harmonic>sint_t(maxharm) && peaks[0].db<peaks[l].db/2){maxharm=harmonic;selected=l;}
        }
    }
}
uint_t fcomb_select(const aubio_fpeak_t* peaks) noexcept {
    uint_t maxharm=0,selected=0;
    for(uint_t l=1;l<MAX_PEAKS && peaks[l].bin>0.;++l)fcomb_harmonic(peaks,l,maxharm,selected);
    return selected;
}
}
void aubio_pitchfcomb_do(aubio_pitchfcomb_t* p,const fvec_t* input,fvec_t* output) {
    smpl_t difference=TWO_PI*smpl_t(p->stepSize)/smpl_t(p->fftSize);aubio_fpeak_t peaks[MAX_PEAKS];
    for(auto& peak:peaks){peak.db=-200.;peak.bin=0.;}
    fcomb_window(p,input);
    for(uint_t k=0;k<=p->fftSize/2;++k)fcomb_push(peaks,fcomb_bin(p,k,difference));
    uint_t selected=fcomb_select(peaks);output->data[0]=peaks[selected].bin;
    if(peaks[selected].bin>5000.)output->data[0]=0.;
}


void del_aubio_pitchfcomb(aubio_pitchfcomb_t* p) {delete p;}

namespace {
bool compatible_fcomb(const aubio_pitchfcomb_t* a,const aubio_pitchfcomb_t* b) noexcept {return a->winput.compatible(b->winput) && a->win.compatible(b->win) && a->fftOut.compatible(b->fftOut) && a->fftLastPhase.compatible(b->fftLastPhase) && a->fft.compatible(b->fft);}
void controls_fcomb(aubio_pitchfcomb_t* a,const aubio_pitchfcomb_t* b) noexcept {a->fftSize=b->fftSize;a->stepSize=b->stepSize;a->rate=b->rate;}
void buffers_fcomb(aubio_pitchfcomb_t* a,const aubio_pitchfcomb_t* b) noexcept {a->winput.copy_from(b->winput);a->win.copy_from(b->win);a->fftOut.copy_from(b->fftOut);a->fftLastPhase.copy_from(b->fftLastPhase);a->fft.copy_from(b->fft);}
}
aubio_pitchfcomb_t* clone_aubio_pitchfcomb_t(const aubio_pitchfcomb_t* source) {return new aubio_pitchfcomb_t(*source);}
bool copy_aubio_pitchfcomb_t(aubio_pitchfcomb_t* a,const aubio_pitchfcomb_t* b) noexcept {if(!compatible_fcomb(a,b))return false;controls_fcomb(a,b);buffers_fcomb(a,b);return true;}
std::size_t bytes_aubio_pitchfcomb_t(const aubio_pitchfcomb_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->winput)+owned_bytes(p->win)+owned_bytes(p->fftOut)+owned_bytes(p->fftLastPhase)+owned_bytes(p->fft);return result;}
std::size_t required_aubio_pitchfcomb_t(uint_t n) noexcept {return sizeof(aubio_pitchfcomb_t)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+sizeof(fvec_t)+(n)*sizeof(float)+fft_required_bytes(n)+sizeof(cvec_t)+2*(n/2+1)*sizeof(float);}

void reconstruct_aubio_pitchfcomb_t(aubio_pitchfcomb_t* p) noexcept {fvec_zeros(p->winput);fvec_zeros(p->fftLastPhase);std::fill_n(p->fftOut->norm,p->fftOut->length,0.f);std::fill_n(p->fftOut->phas,p->fftOut->length,0.f);}

}
