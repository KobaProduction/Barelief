// SPDX-License-Identifier: Zlib
// LibXtract failsafe_f0 @92721a48: explicit instance lifecycle and prepared scratch.
#include "pcm_pitch_workspace.h"
#include <mir_classical_ports/libxtract/pipeline.h>
#include <new>
namespace mir_classical_ports::libxtract {
namespace {
void zeroed(std::vector<double>& storage,int n){storage.resize(n);std::fill(storage.begin(),storage.end(),0.);}
}
int PcmPipeline::failsafe_f0(const double* data,int N,const void* argv,double* result) try {
    int rv=f0(data,N,argv,result);if(rv!=XTRACT_NO_RESULT)return rv;
    double sr=0.;rv=detail::sample_rate(N,argv,result,sr);if(rv)return rv;
    return spectral_fallback(data,N,sr,result);
}catch(const std::bad_alloc&){return XTRACT_MALLOC_FAILED;}
int PcmPipeline::spectral_fallback(const double* data,int N,double sr,double* result){
    zeroed(spectrum_buffer_,N);zeroed(peaks_buffer_,N);
    double args[2]{sr/N,10.};int rv=spectrum_.magnitude(data,N,args[0],spectrum_buffer_.data());
    if(rv==XTRACT_SUCCESS)rv=xtract_peak_spectrum(spectrum_buffer_.data(),N>>1,args,peaks_buffer_.data());
    if(rv==XTRACT_SUCCESS){args[0]=0.;rv=xtract_lowest_value(peaks_buffer_.data()+(N>>1),N>>1,args,result);}
    if(rv==XTRACT_NO_RESULT)*result=0.;return rv;
}
}
