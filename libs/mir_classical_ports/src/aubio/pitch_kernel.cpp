// SPDX-License-Identifier: GPL-3.0-or-later
#include <mir_classical_ports/aubio/pitch.h>
#include "native_internal.h"
#include <array>
#include <stdexcept>
namespace mir_classical_ports::aubio {
using namespace detail;
namespace {
struct Callbacks {
    void(*reconstruct)(void*);void(*destroy)(void*);void*(*clone)(const void*);bool(*copy)(void*,const void*);
    std::size_t(*bytes)(const void*);std::size_t(*required)(uint_t);
    void(*time)(void*,const fvec_t*,fvec_t*);void(*spectral)(void*,const cvec_t*,fvec_t*);
    float(*confidence)(const void*);float(*tolerance)(const void*);void(*set_tolerance)(void*,float);
};
struct Dispatch_schmitt {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchschmitt_t(static_cast<aubio_pitchschmitt_t*>(p));}
    static void destroy(void* p){del_aubio_pitchschmitt(static_cast<aubio_pitchschmitt_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchschmitt_t(static_cast<const aubio_pitchschmitt_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchschmitt_t(static_cast<aubio_pitchschmitt_t*>(a),static_cast<const aubio_pitchschmitt_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchschmitt_t(static_cast<const aubio_pitchschmitt_t*>(p));}
    static float confidence(const void*){return 0.f;}
    static float tolerance(const void*){return 1.f;}
    static void tolerance(void*,float){}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchschmitt_do(static_cast<aubio_pitchschmitt_t*>(p),x,y);}
};
struct Dispatch_fcomb {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchfcomb_t(static_cast<aubio_pitchfcomb_t*>(p));}
    static void destroy(void* p){del_aubio_pitchfcomb(static_cast<aubio_pitchfcomb_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchfcomb_t(static_cast<const aubio_pitchfcomb_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchfcomb_t(static_cast<aubio_pitchfcomb_t*>(a),static_cast<const aubio_pitchfcomb_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchfcomb_t(static_cast<const aubio_pitchfcomb_t*>(p));}
    static float confidence(const void*){return 0.f;}
    static float tolerance(const void*){return 1.f;}
    static void tolerance(void*,float){}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchfcomb_do(static_cast<aubio_pitchfcomb_t*>(p),x,y);}
};
struct Dispatch_mcomb {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchmcomb_t(static_cast<aubio_pitchmcomb_t*>(p));}
    static void destroy(void* p){del_aubio_pitchmcomb(static_cast<aubio_pitchmcomb_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchmcomb_t(static_cast<const aubio_pitchmcomb_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchmcomb_t(static_cast<aubio_pitchmcomb_t*>(a),static_cast<const aubio_pitchmcomb_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchmcomb_t(static_cast<const aubio_pitchmcomb_t*>(p));}
    static float confidence(const void*){return 0.f;}
    static float tolerance(const void*){return 1.f;}
    static void tolerance(void*,float){}
    static void spectral(void* p,const cvec_t* x,fvec_t* y){aubio_pitchmcomb_do(static_cast<aubio_pitchmcomb_t*>(p),x,y);}
};
struct Dispatch_yin {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchyin_t(static_cast<aubio_pitchyin_t*>(p));}
    static void destroy(void* p){del_aubio_pitchyin(static_cast<aubio_pitchyin_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchyin_t(static_cast<const aubio_pitchyin_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchyin_t(static_cast<aubio_pitchyin_t*>(a),static_cast<const aubio_pitchyin_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchyin_t(static_cast<const aubio_pitchyin_t*>(p));}
    static float confidence(const void* p){return aubio_pitchyin_get_confidence(const_cast<aubio_pitchyin_t*>(static_cast<const aubio_pitchyin_t*>(p)));}
    static float tolerance(const void* p){return aubio_pitchyin_get_tolerance(const_cast<aubio_pitchyin_t*>(static_cast<const aubio_pitchyin_t*>(p)));}
    static void tolerance(void* p,float v){aubio_pitchyin_set_tolerance(static_cast<aubio_pitchyin_t*>(p),v);}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchyin_do(static_cast<aubio_pitchyin_t*>(p),x,y);}
};
struct Dispatch_yinfast {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchyinfast_t(static_cast<aubio_pitchyinfast_t*>(p));}
    static void destroy(void* p){del_aubio_pitchyinfast(static_cast<aubio_pitchyinfast_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchyinfast_t(static_cast<const aubio_pitchyinfast_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchyinfast_t(static_cast<aubio_pitchyinfast_t*>(a),static_cast<const aubio_pitchyinfast_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchyinfast_t(static_cast<const aubio_pitchyinfast_t*>(p));}
    static float confidence(const void* p){return aubio_pitchyinfast_get_confidence(const_cast<aubio_pitchyinfast_t*>(static_cast<const aubio_pitchyinfast_t*>(p)));}
    static float tolerance(const void* p){return aubio_pitchyinfast_get_tolerance(const_cast<aubio_pitchyinfast_t*>(static_cast<const aubio_pitchyinfast_t*>(p)));}
    static void tolerance(void* p,float v){aubio_pitchyinfast_set_tolerance(static_cast<aubio_pitchyinfast_t*>(p),v);}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchyinfast_do(static_cast<aubio_pitchyinfast_t*>(p),x,y);}
};
struct Dispatch_yinfft {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchyinfft_t(static_cast<aubio_pitchyinfft_t*>(p));}
    static void destroy(void* p){del_aubio_pitchyinfft(static_cast<aubio_pitchyinfft_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchyinfft_t(static_cast<const aubio_pitchyinfft_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchyinfft_t(static_cast<aubio_pitchyinfft_t*>(a),static_cast<const aubio_pitchyinfft_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchyinfft_t(static_cast<const aubio_pitchyinfft_t*>(p));}
    static float confidence(const void* p){return aubio_pitchyinfft_get_confidence(const_cast<aubio_pitchyinfft_t*>(static_cast<const aubio_pitchyinfft_t*>(p)));}
    static float tolerance(const void* p){return aubio_pitchyinfft_get_tolerance(const_cast<aubio_pitchyinfft_t*>(static_cast<const aubio_pitchyinfft_t*>(p)));}
    static void tolerance(void* p,float v){aubio_pitchyinfft_set_tolerance(static_cast<aubio_pitchyinfft_t*>(p),v);}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchyinfft_do(static_cast<aubio_pitchyinfft_t*>(p),x,y);}
};
struct Dispatch_specacf {
    static void reconstruct(void* p) noexcept {reconstruct_aubio_pitchspecacf_t(static_cast<aubio_pitchspecacf_t*>(p));}
    static void destroy(void* p){del_aubio_pitchspecacf(static_cast<aubio_pitchspecacf_t*>(p));}
    static void* clone(const void* p){return clone_aubio_pitchspecacf_t(static_cast<const aubio_pitchspecacf_t*>(p));}
    static bool copy(void* a,const void* b){return copy_aubio_pitchspecacf_t(static_cast<aubio_pitchspecacf_t*>(a),static_cast<const aubio_pitchspecacf_t*>(b));}
    static std::size_t bytes(const void* p){return bytes_aubio_pitchspecacf_t(static_cast<const aubio_pitchspecacf_t*>(p));}
    static float confidence(const void* p){return aubio_pitchspecacf_get_confidence(const_cast<aubio_pitchspecacf_t*>(static_cast<const aubio_pitchspecacf_t*>(p)));}
    static float tolerance(const void* p){return aubio_pitchspecacf_get_tolerance(const_cast<aubio_pitchspecacf_t*>(static_cast<const aubio_pitchspecacf_t*>(p)));}
    static void tolerance(void* p,float v){aubio_pitchspecacf_set_tolerance(static_cast<aubio_pitchspecacf_t*>(p),v);}
    static void time(void* p,const fvec_t* x,fvec_t* y){aubio_pitchspecacf_do(static_cast<aubio_pitchspecacf_t*>(p),x,y);}
};
const Callbacks callbacks[]={
    {Dispatch_schmitt::reconstruct,Dispatch_schmitt::destroy,Dispatch_schmitt::clone,Dispatch_schmitt::copy,Dispatch_schmitt::bytes,required_aubio_pitchschmitt_t,Dispatch_schmitt::time,nullptr,Dispatch_schmitt::confidence,Dispatch_schmitt::tolerance,Dispatch_schmitt::tolerance},
    {Dispatch_fcomb::reconstruct,Dispatch_fcomb::destroy,Dispatch_fcomb::clone,Dispatch_fcomb::copy,Dispatch_fcomb::bytes,required_aubio_pitchfcomb_t,Dispatch_fcomb::time,nullptr,Dispatch_fcomb::confidence,Dispatch_fcomb::tolerance,Dispatch_fcomb::tolerance},
    {Dispatch_mcomb::reconstruct,Dispatch_mcomb::destroy,Dispatch_mcomb::clone,Dispatch_mcomb::copy,Dispatch_mcomb::bytes,required_aubio_pitchmcomb_t,nullptr,Dispatch_mcomb::spectral,Dispatch_mcomb::confidence,Dispatch_mcomb::tolerance,Dispatch_mcomb::tolerance},
    {Dispatch_yin::reconstruct,Dispatch_yin::destroy,Dispatch_yin::clone,Dispatch_yin::copy,Dispatch_yin::bytes,required_aubio_pitchyin_t,Dispatch_yin::time,nullptr,Dispatch_yin::confidence,Dispatch_yin::tolerance,Dispatch_yin::tolerance},
    {Dispatch_yinfast::reconstruct,Dispatch_yinfast::destroy,Dispatch_yinfast::clone,Dispatch_yinfast::copy,Dispatch_yinfast::bytes,required_aubio_pitchyinfast_t,Dispatch_yinfast::time,nullptr,Dispatch_yinfast::confidence,Dispatch_yinfast::tolerance,Dispatch_yinfast::tolerance},
    {Dispatch_yinfft::reconstruct,Dispatch_yinfft::destroy,Dispatch_yinfft::clone,Dispatch_yinfft::copy,Dispatch_yinfft::bytes,required_aubio_pitchyinfft_t,Dispatch_yinfft::time,nullptr,Dispatch_yinfft::confidence,Dispatch_yinfft::tolerance,Dispatch_yinfft::tolerance},
    {Dispatch_specacf::reconstruct,Dispatch_specacf::destroy,Dispatch_specacf::clone,Dispatch_specacf::copy,Dispatch_specacf::bytes,required_aubio_pitchspecacf_t,Dispatch_specacf::time,nullptr,Dispatch_specacf::confidence,Dispatch_specacf::tolerance,Dispatch_specacf::tolerance},
};
bool geometry(PitchMethod method,std::size_t n,std::size_t hop,unsigned fs) noexcept {
    if(std::size_t(method)>=std::size(callbacks) || n<1 || n>INT32_MAX || !hop || hop>n || !fs || fs>INT32_MAX)return false;
    if(method!=PitchMethod::Schmitt && n<2)return false;
    return method==PitchMethod::Schmitt || method==PitchMethod::Yin || !(n&(n-1));
}
void* create(PitchMethod method,unsigned n,unsigned hop,unsigned fs) {
    switch(method){
        case PitchMethod::Schmitt:return new_aubio_pitchschmitt(n);
        case PitchMethod::Fcomb:return new_aubio_pitchfcomb(n,hop);
        case PitchMethod::Mcomb:return new_aubio_pitchmcomb(n,hop);
        case PitchMethod::Yin:return new_aubio_pitchyin(n);
        case PitchMethod::Yinfast:return new_aubio_pitchyinfast(n);
        case PitchMethod::Yinfft:return new_aubio_pitchyinfft(fs,n);
        case PitchMethod::Specacf:return new_aubio_pitchspecacf(n);
    }
    return nullptr;
}
}
struct PitchKernel::State {
    PitchMethod method;std::size_t frame,hop;unsigned fs;const Callbacks* calls;void* object;
    State(PitchMethod m,std::size_t n,std::size_t h,unsigned rate):method(m),frame(n),hop(h),fs(rate),calls(&callbacks[std::size_t(m)]),object(create(m,unsigned(n),unsigned(h),rate)){
        if(!object)throw std::invalid_argument("native pitch configuration rejected");
    }
    State(const State& other):method(other.method),frame(other.frame),hop(other.hop),fs(other.fs),calls(other.calls),object(calls->clone(other.object)){}
    ~State(){calls->destroy(object);}
};
bool pitch_method(std::string_view name,PitchMethod& out) noexcept {
    static constexpr std::pair<std::string_view,PitchMethod> names[]={{"schmitt",PitchMethod::Schmitt},{"fcomb",PitchMethod::Fcomb},{"mcomb",PitchMethod::Mcomb},{"yin",PitchMethod::Yin},{"yinfast",PitchMethod::Yinfast},{"yinfft",PitchMethod::Yinfft},{"specacf",PitchMethod::Specacf},{"default",PitchMethod::Yinfft}};
    for(auto item:names)if(item.first==name){out=item.second;return true;}return false;
}
PitchKernel::PitchKernel(PitchMethod m,std::size_t n,std::size_t h,unsigned fs){
    if(!geometry(m,n,h,fs))throw std::invalid_argument("invalid native pitch geometry");state_=std::make_unique<State>(m,n,h,fs);
}
PitchKernel::~PitchKernel()=default;
PitchKernel::PitchKernel(const PitchKernel& other):state_(std::make_unique<State>(*other.state_)){}
PitchKernel& PitchKernel::operator=(const PitchKernel& other){if(this!=&other){PitchKernel copy(other);state_.swap(copy.state_);}return *this;}
PitchKernel::PitchKernel(PitchKernel&&) noexcept=default;
PitchKernel& PitchKernel::operator=(PitchKernel&&) noexcept=default;
bool PitchKernel::copy_state_from(const PitchKernel& other) noexcept {
    auto& a=*state_;auto& b=*other.state_;
    if(a.method!=b.method || a.frame!=b.frame || a.hop!=b.hop || a.fs!=b.fs)return false;
    return a.calls->copy(a.object,b.object);
}
std::size_t PitchKernel::owned_bytes() const noexcept {return sizeof(*this)+sizeof(State)+state_->calls->bytes(state_->object);}
bool PitchKernel::required_bytes(PitchMethod m,std::size_t n,std::size_t h,unsigned fs,std::size_t& bytes) noexcept {
    if(!geometry(m,n,h,fs))return false;bytes=sizeof(PitchKernel)+sizeof(State)+callbacks[std::size_t(m)].required(unsigned(n));return true;
}
bool schmitt_input_cast_defined(std::span<const float> input) noexcept {
    for(float sample:input){const double scaled=double(sample)*32768.;
        if(!std::isfinite(scaled) || scaled<=-32769. || scaled>=32768.)return false;}
    return true;
}
bool PitchKernel::process_frame(std::span<const float> in,float& out) {
    if(in.size()!=state_->frame || !state_->calls->time || (state_->method==PitchMethod::Schmitt && !schmitt_input_cast_defined(in)))return false;
    fvec_t input(unsigned(in.size()),const_cast<float*>(in.data())),output(1,&out);state_->calls->time(state_->object,&input,&output);return true;
}
bool PitchKernel::process_spectrum(std::span<const float> mag,std::span<const float> phase,float& out) {
    if(!state_->calls->spectral || mag.size()!=state_->frame/2+1 || mag.size()!=phase.size())return false;
    cvec_t input;input.length=unsigned(mag.size());input.norm=const_cast<float*>(mag.data());input.phas=const_cast<float*>(phase.data());
    fvec_t output(1,&out);state_->calls->spectral(state_->object,&input,&output);return true;
}
void PitchKernel::reconstruct() noexcept {state_->calls->reconstruct(state_->object);}
float PitchKernel::confidence() const noexcept {return state_->calls->confidence(state_->object);}
float PitchKernel::tolerance() const noexcept {return state_->calls->tolerance(state_->object);}
void PitchKernel::set_tolerance(float v) noexcept {state_->calls->set_tolerance(state_->object,v);}
}
