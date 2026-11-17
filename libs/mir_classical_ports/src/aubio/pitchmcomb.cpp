// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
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


#define CAND_SWAP(a,b) { register aubio_spectralcandidate_t *t=(a);(a)=(b);(b)=t; }

typedef struct _aubio_spectralpeak_t aubio_spectralpeak_t;
typedef struct _aubio_spectralcandidate_t aubio_spectralcandidate_t;
uint_t aubio_pitchmcomb_get_root_peak (aubio_spectralpeak_t * peaks,
    uint_t length);
uint_t aubio_pitchmcomb_quadpick (aubio_spectralpeak_t * spectral_peaks,
    const fvec_t * X);
void aubio_pitchmcomb_spectral_pp (aubio_pitchmcomb_t * p, const fvec_t * oldmag);
void aubio_pitchmcomb_combdet (aubio_pitchmcomb_t * p, const fvec_t * newmag);
/* not used but useful : sort by amplitudes (or anything else)
 * sort_pitchpeak(peaks, length);
 */

/** sort spectral_candidate against their comb ene */
void aubio_pitchmcomb_sort_cand_ene (aubio_spectralcandidate_t ** candidates,
    uint_t nbins);

struct _aubio_pitchmcomb_t
{
  ~_aubio_pitchmcomb_t();
  smpl_t threshold;                        /**< offset threshold [0.033 or 0.01]     */
  smpl_t alpha;                            /**< normalisation exponent [9]           */
  smpl_t cutoff;                           /**< low-pass filter cutoff [0.34, 1]     */
  smpl_t tol;                              /**< tolerance [0.05]                     */
  // smpl_t tau;                              /**< frequency precision [44100/4096]     */
  uint_t win_post;                         /**< median filter window length          */
  uint_t win_pre;                          /**< median filter window                 */
  uint_t ncand;                            /**< maximum number of candidates (combs) */
  uint_t npartials;                        /**< maximum number of partials per combs */
  uint_t count;                            /**< picked picks                         */
  uint_t goodcandidate;                    /**< best candidate                       */
  uint_t spec_partition;                   /**< spectrum partition to consider       */
  SourceArray<aubio_spectralpeak_t> peaks;             /**< up to length win/spec_partition      */
  SourceArray<aubio_spectralcandidate_t*> candidates;  /** up to five candidates                 */
  /* some scratch pads */
  /** \bug  (unnecessary copied from fftgrain?) */
  OwnedVector newmag;                          /**< vec to store mag                     */
  OwnedVector scratch;                         /**< vec to store modified mag            */
  OwnedVector scratch2;                        /**< vec to compute moving median         */
  OwnedVector theta;                          /**< vec to store phase                     */
  smpl_t phasediff;
  smpl_t phasefreq;
  /** threshfn: name or handle of fn for computing adaptive threshold [median] */
  /** aubio_thresholdfn_t thresholdfn; */
  /** picker: name or handle of fn for picking event times [quadpick] */
  /** aubio_pickerfn_t pickerfn; */
};

/** spectral peak object */
struct _aubio_spectralpeak_t
{
  uint_t bin;     /**< bin [0-(length-1)] */
  smpl_t ebin;    /**< estimated bin */
  smpl_t mag;     /**< peak magnitude */
};

/** spectral candidates array object */
struct _aubio_spectralcandidate_t
{
  smpl_t ebin;    /**< interpolated bin */
  SourceArray<smpl_t> ecomb;  /**< comb */
  smpl_t ene;     /**< candidate energy */
  smpl_t len;     /**< length */
};


_aubio_pitchmcomb_t::~_aubio_pitchmcomb_t() {if(candidates)for(uint_t i=0;i<ncand;++i)delete candidates[i];}

void
aubio_pitchmcomb_do (aubio_pitchmcomb_t * p, const cvec_t * fftgrain, fvec_t * output)
{
  uint_t j;
  smpl_t instfreq;
  fvec_t *newmag = (fvec_t *) p->newmag;
  //smpl_t hfc; //fe=instfreq(theta1,theta,ops); //theta1=theta;
  /* copy incoming grain to newmag */
  for (j = 0; j < newmag->length; j++)
    newmag->data[j] = fftgrain->norm[j];
  /* detect only if local energy > 10. */
  //if (aubio_level_lin (newmag) * newmag->length > 10.) {
  //hfc = fvec_local_hfc(newmag); //not used
  aubio_pitchmcomb_spectral_pp (p, newmag);
  aubio_pitchmcomb_combdet (p, newmag);
  //aubio_pitchmcomb_sort_cand_freq(p->candidates,p->ncand);
  //return p->candidates[p->goodcandidate]->ebin;
  j = (uint_t) FLOOR (p->candidates[p->goodcandidate]->ebin + .5);
  instfreq = aubio_unwrap2pi (fftgrain->phas[j]
      - p->theta->data[j] - j * p->phasediff);
  instfreq *= p->phasefreq;
  /* store phase for next run */
  for (j = 0; j < p->theta->length; j++) {
    p->theta->data[j] = fftgrain->phas[j];
  }
  //return p->candidates[p->goodcandidate]->ebin;
  output->data[0] =
      FLOOR (p->candidates[p->goodcandidate]->ebin + .5) + instfreq;
  /*} else {
     return -1.;
     } */
}


namespace {
void mcomb_peak_magnitudes(aubio_spectralpeak_t* peaks,const fvec_t* magnitude,uint_t count) noexcept {
    for(uint_t j=0;j<count;++j)peaks[j].mag=magnitude->data[peaks[j].bin];
    for(uint_t j=count;j<magnitude->length;++j)peaks[j].mag=0.;
}
}
void aubio_pitchmcomb_spectral_pp(aubio_pitchmcomb_t* p,const fvec_t* magnitude) {
    fvec_t* values=p->scratch;fvec_t* temporary=p->scratch2;fvec_copy(magnitude,values);
    fvec_min_removal(values);fvec_alpha_normalise(values,p->alpha);fvec_adapt_thres(values,temporary,p->win_post,p->win_pre);fvec_add(values,-p->threshold);
    aubio_spectralpeak_t* peaks=p->peaks;uint_t count=aubio_pitchmcomb_quadpick(peaks,values);
    mcomb_peak_magnitudes(peaks,magnitude,count);p->peaks=peaks;p->count=count;
}


namespace {
struct CombSearch {uint_t length=0,position=0;};
void mcomb_grid(aubio_spectralcandidate_t* candidate,const aubio_spectralpeak_t* root,uint_t l,uint_t n,uint_t maximum,CombSearch& search) noexcept {
    smpl_t scaler=1./(l+1.);candidate->ene=0.;candidate->len=0.;candidate->ebin=scaler*root->ebin;
    if(candidate->ebin!=0.)search.length=uint_t(FLOOR(n/candidate->ebin));search.length=maximum<search.length?maximum:search.length;
    for(uint_t k=0;k<search.length;++k)candidate->ecomb[k]=candidate->ebin*(k+1.);
    for(uint_t k=search.length;k<n;++k)candidate->ecomb[k]=0.;
}
smpl_t mcomb_nearest(aubio_spectralpeak_t* peaks,uint_t count,smpl_t target,uint_t& position) noexcept {
    smpl_t closest=100000.;
    for(uint_t d=0;d<count;++d){smpl_t distance=ABS(target-peaks[d].ebin);if(distance<=closest){position=d;closest=distance;}}
    return closest;
}
void mcomb_partial(aubio_spectralcandidate_t* candidate,uint_t k,aubio_spectralpeak_t* peaks,uint_t count,const fvec_t* magnitude,CombSearch& search) noexcept {
    smpl_t distance=mcomb_nearest(peaks,count,candidate->ecomb[k],search.position);
    if(17.*distance<candidate->ecomb[k]){
        candidate->ecomb[k]=peaks[search.position].ebin;
        candidate->ene+=POW(magnitude->data[uint_t(FLOOR(candidate->ecomb[k]+.5))],.25);
        candidate->len+=1./search.length;
    }else candidate->ecomb[k]=0.;
}
void mcomb_energy(aubio_spectralcandidate_t* candidate,aubio_pitchmcomb_t* p,const fvec_t* magnitude,CombSearch& search) noexcept {
    for(uint_t k=0;k<search.length;++k)mcomb_partial(candidate,k,p->peaks,p->count,magnitude,search);
}
}
void aubio_pitchmcomb_combdet(aubio_pitchmcomb_t* p,const fvec_t* magnitude) {
    aubio_spectralpeak_t* peaks=p->peaks;uint_t root=aubio_pitchmcomb_get_root_peak(peaks,p->count),selected=0;smpl_t energy=0.;CombSearch search;
    for(uint_t l=0;l<p->ncand;++l){
        auto* candidate=p->candidates[l];mcomb_grid(candidate,&peaks[root],l,magnitude->length,p->npartials,search);mcomb_energy(candidate,p,magnitude,search);
        if(energy<candidate->ene){selected=l;energy=candidate->ene;}
    }
    p->goodcandidate=selected;
}


/** T=quadpick(X): return indices of elements of X which are peaks and positive
 * exact peak positions are retrieved by quadratic interpolation
 *
 * \bug peak-picking too picky, sometimes counts too many peaks ?
 */
uint_t
aubio_pitchmcomb_quadpick (aubio_spectralpeak_t * spectral_peaks, const fvec_t * X)
{
  uint_t j, ispeak, count = 0;
  for (j = 1; j < X->length - 1; j++) {
    ispeak = fvec_peakpick (X, j);
    if (ispeak) {
      count += ispeak;
      spectral_peaks[count - 1].bin = j;
      spectral_peaks[count - 1].ebin = fvec_quadratic_peak_pos (X, j);
    }
  }
  return count;
}

/* get predominant partial */
uint_t
aubio_pitchmcomb_get_root_peak (aubio_spectralpeak_t * peaks, uint_t length)
{
  uint_t i, pos = 0;
  smpl_t tmp = 0.;
  for (i = 0; i < length; i++)
    if (tmp <= peaks[i].mag) {
      pos = i;
      tmp = peaks[i].mag;
    }
  return pos;
}


namespace {
void mcomb_defaults(aubio_pitchmcomb_t* p,uint_t n,uint_t hop) noexcept {
    p->spec_partition=2;p->ncand=5;p->npartials=5;p->cutoff=1.;p->threshold=.01;p->win_post=8;p->win_pre=7;p->alpha=9.;p->goodcandidate=0;
    p->phasefreq=n/hop/TWO_PI;p->phasediff=TWO_PI*hop/n;
}
void mcomb_buffers(aubio_pitchmcomb_t* p,uint_t size) {
    p->newmag=new_fvec(size);p->scratch=new_fvec(size);p->theta=new_fvec(size);p->scratch2=new_fvec(p->win_post+p->win_pre+1);
    p->peaks=AUBIO_ARRAY(aubio_spectralpeak_t,size);p->candidates=AUBIO_ARRAY(aubio_spectralcandidate_t*,p->ncand);
}
aubio_spectralcandidate_t* mcomb_candidate(uint_t size) {
    auto value=std::make_unique<aubio_spectralcandidate_t>();value->ecomb=AUBIO_ARRAY(smpl_t,size);return value.release();
}
}
aubio_pitchmcomb_t* new_aubio_pitchmcomb(uint_t n,uint_t hop) {
    auto owner=std::make_unique<aubio_pitchmcomb_t>();auto* p=owner.get();mcomb_defaults(p,n,hop);uint_t size=n/p->spec_partition+1;
    mcomb_buffers(p,size);for(uint_t i=0;i<p->ncand;++i)p->candidates[i]=mcomb_candidate(size);return owner.release();
}



void del_aubio_pitchmcomb(aubio_pitchmcomb_t* p) {delete p;}

namespace {
bool compatible_mcomb(const aubio_pitchmcomb_t* a,const aubio_pitchmcomb_t* b) noexcept {return a->newmag.compatible(b->newmag) && a->scratch.compatible(b->scratch) && a->scratch2.compatible(b->scratch2) && a->theta.compatible(b->theta) && a->peaks.compatible(b->peaks) && a->candidates.compatible(b->candidates);}
void controls_mcomb(aubio_pitchmcomb_t* a,const aubio_pitchmcomb_t* b) noexcept {a->threshold=b->threshold;a->alpha=b->alpha;a->cutoff=b->cutoff;a->tol=b->tol;a->win_post=b->win_post;a->win_pre=b->win_pre;a->ncand=b->ncand;a->npartials=b->npartials;a->count=b->count;a->goodcandidate=b->goodcandidate;a->spec_partition=b->spec_partition;a->phasediff=b->phasediff;a->phasefreq=b->phasefreq;}
void buffers_mcomb(aubio_pitchmcomb_t* a,const aubio_pitchmcomb_t* b) noexcept {a->newmag.copy_from(b->newmag);a->scratch.copy_from(b->scratch);a->scratch2.copy_from(b->scratch2);a->theta.copy_from(b->theta);a->peaks.copy_from(b->peaks);}
}
aubio_pitchmcomb_t* clone_aubio_pitchmcomb_t(const aubio_pitchmcomb_t* source) {
    auto copy=std::make_unique<aubio_pitchmcomb_t>(*source);
    for(uint_t i=0;i<copy->ncand;++i)copy->candidates[i]=nullptr;
    for(uint_t i=0;i<copy->ncand;++i)copy->candidates[i]=new aubio_spectralcandidate_t(*source->candidates[i]);
    return copy.release();
}
namespace {
bool compatible_candidates(const aubio_pitchmcomb_t* a,const aubio_pitchmcomb_t* b) noexcept {
    for(uint_t i=0;i<a->ncand;++i)if(!a->candidates[i]->ecomb.compatible(b->candidates[i]->ecomb))return false;return true;
}
void copy_candidate(aubio_spectralcandidate_t* a,const aubio_spectralcandidate_t* b) noexcept {
    a->ecomb.copy_from(b->ecomb);a->ebin=b->ebin;a->ene=b->ene;a->len=b->len;
}
}
bool copy_aubio_pitchmcomb_t(aubio_pitchmcomb_t* a,const aubio_pitchmcomb_t* b) noexcept {
    if(!compatible_mcomb(a,b) || !compatible_candidates(a,b))return false;controls_mcomb(a,b);buffers_mcomb(a,b);
    for(uint_t i=0;i<a->ncand;++i)copy_candidate(a->candidates[i],b->candidates[i]);return true;
}
std::size_t bytes_aubio_pitchmcomb_t(const aubio_pitchmcomb_t* p) noexcept {std::size_t result=sizeof(*p)+owned_bytes(p->newmag)+owned_bytes(p->scratch)+owned_bytes(p->scratch2)+owned_bytes(p->theta)+p->peaks.bytes()+p->candidates.bytes();for(uint_t i=0;i<p->ncand;++i)result+=sizeof(aubio_spectralcandidate_t)+p->candidates[i]->ecomb.bytes();return result;}
std::size_t required_aubio_pitchmcomb_t(uint_t n) noexcept {return sizeof(aubio_pitchmcomb_t)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+sizeof(fvec_t)+(16)*sizeof(float)+sizeof(fvec_t)+(n/2+1)*sizeof(float)+(n/2+1)*sizeof(aubio_spectralpeak_t)+5*sizeof(aubio_spectralcandidate_t*)+5*(sizeof(aubio_spectralcandidate_t)+(n/2+1)*sizeof(float));}

void reconstruct_aubio_pitchmcomb_t(aubio_pitchmcomb_t* p) noexcept {fvec_zeros(p->newmag);fvec_zeros(p->scratch);fvec_zeros(p->scratch2);fvec_zeros(p->theta);std::fill_n(static_cast<aubio_spectralpeak_t*>(p->peaks),p->newmag->length,aubio_spectralpeak_t{});p->count=0;p->goodcandidate=0;
    for(uint_t i=0;i<p->ncand;++i){auto* item=p->candidates[i];std::fill_n(static_cast<float*>(item->ecomb),p->newmag->length,0.f);item->ebin=0;item->ene=0;item->len=0;}}

}
