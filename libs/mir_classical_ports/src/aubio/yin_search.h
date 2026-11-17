// SPDX-License-Identifier: GPL-3.0-or-later
// Reusable source YIN cumulative normalization/minimum search stages, aubio ad5cf975.
#pragma once
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
inline smpl_t yin_difference(const fvec_t* input,uint_t length,uint_t tau) noexcept {
    smpl_t result=0.;for(uint_t j=0;j<length;++j){smpl_t difference=input->data[j]-input->data[j+tau];result+=SQR(difference);}return result;
}
struct YinCumulative {
    smpl_t sum=0.;
    void normalize(fvec_t* yin,uint_t tau) noexcept {sum+=yin->data[tau];if(sum!=0)yin->data[tau]*=tau/sum;else yin->data[tau]=1.;}
};
inline bool yin_candidate(const fvec_t* yin,uint_t tau,smpl_t tolerance) noexcept {
    return tau>4 && yin->data[tau-3]<tolerance && yin->data[tau-3]<yin->data[tau-2];
}
inline uint_t yin_search(fvec_t* yin,smpl_t tolerance) noexcept {
    YinCumulative cumulative;yin->data[0]=1.;
    for(uint_t tau=1;tau<yin->length;++tau){cumulative.normalize(yin,tau);if(yin_candidate(yin,tau,tolerance))return tau-3;}
    return fvec_min_elem(yin);
}
}
