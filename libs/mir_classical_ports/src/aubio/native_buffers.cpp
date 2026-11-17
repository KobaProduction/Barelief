// SPDX-License-Identifier: GPL-3.0-or-later
// aubio fft.c/mathutils.c @ad5cf975, Paul Brossier. Source layout and polar projection.
#include "native_internal.h"
#include <mir_reference_ports/detail/aubio_ooura_plan.h>
#include <memory>
namespace mir_classical_ports::aubio::detail {
fvec_t* new_fvec(uint_t n) {return n?new fvec_t(n):nullptr;}
void del_fvec(fvec_t* p) {delete p;}
cvec_t* new_cvec(uint_t n) {return new cvec_t(n);}
void del_cvec(cvec_t* p) {delete p;}
fvec_t* new_aubio_window(const char* type,uint_t n) {
    auto* result=new_fvec(n);if(!result)return nullptr;
    for(uint_t i=0;i<n;++i){
        if(std::strcmp(type,"hanning")==0)result->data[i]=.5-(.5*COS(TWO_PI*i/n));
        else result->data[i]=.5*(1.-COS(TWO_PI*i/n));
    }
    return result;
}
aubio_fft_t* new_aubio_fft(uint_t n) {
    if(!fft_required_bytes(n))return nullptr;
    return new aubio_fft_t(n);
}
void del_aubio_fft(aubio_fft_t* p) {delete p;}
std::size_t fft_required_bytes(uint_t n) noexcept {
    std::size_t bytes=0;
    aubio_fft_t::required_bytes(n,bytes);
    return bytes;
}
std::size_t owned_bytes(const fvec_t* p) noexcept {return p?sizeof(*p)+p->storage.capacity()*sizeof(float):0;}
std::size_t owned_bytes(const cvec_t* p) noexcept {return p?sizeof(*p)+(p->magnitudes.capacity()+p->phases.capacity())*sizeof(float):0;}
std::size_t owned_bytes(const aubio_fft_t* p) noexcept {return p?p->owned_bytes():0;}
fvec_t* clone_native(const fvec_t* p) {auto out=std::make_unique<fvec_t>(p->length);std::copy_n(p->data,p->length,out->data);return out.release();}
cvec_t* clone_native(const cvec_t* p) {auto out=std::make_unique<cvec_t>(2*(p->length-1));std::copy_n(p->norm,p->length,out->norm);std::copy_n(p->phas,p->length,out->phas);return out.release();}
aubio_fft_t* clone_native(const aubio_fft_t* p) {return new aubio_fft_t(p->size());}
bool compatible_native(const fvec_t* a,const fvec_t* b) noexcept {return (!a || !b)?a==b:a->length==b->length;}
bool compatible_native(const cvec_t* a,const cvec_t* b) noexcept {return (!a || !b)?a==b:a->length==b->length;}
bool compatible_native(const aubio_fft_t* a,const aubio_fft_t* b) noexcept {return (!a || !b)?a==b:a->size()==b->size();}
bool copy_native(fvec_t* a,const fvec_t* b) noexcept {if(!compatible_native(a,b))return false;if(a)std::copy_n(b->data,b->length,a->data);return true;}
bool copy_native(cvec_t* a,const cvec_t* b) noexcept {if(!compatible_native(a,b))return false;if(a){std::copy_n(b->norm,b->length,a->norm);std::copy_n(b->phas,b->length,a->phas);}return true;}
bool copy_native(aubio_fft_t* a,const aubio_fft_t* b) noexcept {
    // Tables depend only on N; transform scratch has no history to transfer.
    return compatible_native(a,b);
}

void aubio_fft_do_complex(aubio_fft_t* p,const fvec_t* input,fvec_t* output) {
    if(p->forward({input->data,input->length}))p->write_split({output->data,output->length});
}
void aubio_fft_rdo_complex(aubio_fft_t* p,const fvec_t* input,fvec_t* output) {
    if(p->inverse_split({input->data,input->length}))p->write_time({output->data,output->length});
}
namespace {
void project_endpoint(float value,float& magnitude,float& phase) noexcept {
    magnitude=ABS(value);phase=value<0?PI:0.;
}
}
void aubio_fft_do(aubio_fft_t* p,const fvec_t* input,cvec_t* output) {
    if(!p->forward({input->data,input->length}))return;
    const auto last=p->size()/2;
    project_endpoint(p->real(0),output->norm[0],output->phas[0]);
    project_endpoint(p->real(last),output->norm[last],output->phas[last]);
    for(std::size_t i=1;i<last;++i){
        const float real=p->real(i),imag=p->imaginary(i);
        output->norm[i]=SQRT(SQR(real)+SQR(imag));output->phas[i]=ATAN2(imag,real);
    }
}
}
