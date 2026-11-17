// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
namespace {
smpl_t threshold_sample(const fvec_t* values,uint_t i) noexcept {return i<values->length?values->data[i]:0.f;}
void threshold_beginning(const fvec_t* values,fvec_t* scratch,uint_t post,uint_t pre,uint_t pos) noexcept {
    uint_t k=0;for(;k<post+1-pos;++k)scratch->data[k]=0.;
    for(;k<post+pre+1;++k)scratch->data[k]=threshold_sample(values,k+pos-post);
}
void threshold_middle(const fvec_t* values,fvec_t* scratch,uint_t post,uint_t pre,uint_t pos) noexcept {
    for(uint_t k=0;k<post+pre+1;++k)scratch->data[k]=values->data[k+pos-post];
}
void threshold_ending(const fvec_t* values,fvec_t* scratch,uint_t post,uint_t pre,uint_t pos) noexcept {
    uint_t k=0;for(;k<values->length-pos+post;++k)scratch->data[k]=threshold_sample(values,k+pos-post);
    for(;k<post+pre+1;++k)scratch->data[k]=0.;
}
}
smpl_t fvec_moving_thres(fvec_t* values,fvec_t* scratch,uint_t post,uint_t pre,uint_t pos) {
    if(pos<post+1)threshold_beginning(values,scratch,post,pre,pos);
    else if(pos+pre<values->length)threshold_middle(values,scratch,post,pre,pos);
    else threshold_ending(values,scratch,post,pre,pos);
    return fvec_median(scratch);
}

}
