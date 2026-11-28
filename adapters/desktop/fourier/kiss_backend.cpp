// SPDX-License-Identifier: BSD-3-Clause
// Adapter for pinned KISS FFT130; vendor/PIN.json records source and storage patch.
#include "kiss_backend.h"
#include "kiss_backend_symbols.h"
#include <dsp_kernels/dsp.h>
#include <dsp_kernels/prepared_storage.h>
#include <mir_reference_ports/native_fourier_backend.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <limits>
#include <new>
#include <type_traits>
extern "C" {
#include "kiss_fft.h"
#include "kiss_fftr.h"
}

namespace desktop_fourier {
namespace {
using namespace dsp_kernels;
using mir_fourier::NativeFourierBackend;
static_assert(std::is_same_v<kiss_fft_scalar,float>);
static_assert(sizeof(kiss_fft_cpx)==2*sizeof(float));

bool real_transform(FourierBackendTransform t) noexcept {
    return t==FourierBackendTransform::RealForward || t==FourierBackendTransform::RealInverse;
}
bool inverse_transform(FourierBackendTransform t) noexcept {
    return t==FourierBackendTransform::RealInverse || t==FourierBackendTransform::ComplexInverse;
}
void* configure(FourierBackendRequest request,void* memory,std::size_t& bytes) noexcept {
    const int n=int(request.samples),inverse=int(inverse_transform(request.transform));
    if(real_transform(request.transform))return kiss_fftr_alloc(n,inverse,memory,&bytes);
    return kiss_fft_alloc(n,inverse,memory,&bytes);
}
struct Shape {std::size_t input=0,output=0,plan=0;};
bool shape(FourierBackendRequest request,std::size_t maximum,Shape& value) noexcept {
    const auto n=request.samples;
    if(n>maximum || n>INT_MAX || !fourier_backend_sizes(request,value.input,value.output))return false;
    // The pinned real allocator evaluates signed (N/2)*3 before division.
    if(real_transform(request.transform) && n/2>std::size_t(INT_MAX/3))return false;
    std::size_t bytes=0;
    configure(request,nullptr,bytes);
    constexpr auto alignment=alignof(std::max_align_t);
    if(!bytes || bytes>std::numeric_limits<std::size_t>::max()-(alignment-1))return false;
    value.plan=(bytes+alignment-1)/alignment*alignment;
    return true;
}
struct PlanDelete {
    void operator()(std::byte* p) const noexcept {::operator delete(p,std::align_val_t{alignof(std::max_align_t)});}
};

class KissPlan {
public:
    KissPlan(FourierBackendRequest request,Shape sizes):request_(request),sizes_(sizes) {}
    bool prepare();
    bool process(std::span<const float>,std::span<float>,bool ieee) noexcept;
    FourierBackendRequest request() const noexcept {return request_;}
    Shape sizes() const noexcept {return sizes_;}
private:
    void prepare_buffers();
    void load(std::span<const float>) noexcept;
    void execute() noexcept;
    void normalize() noexcept;
    bool finite() const noexcept;
    void publish(std::span<float>) const noexcept;
    FourierBackendRequest request_;
    Shape sizes_;
    std::unique_ptr<std::byte,PlanDelete> plan_;
    std::unique_ptr<float[]> real_input_,real_output_;
    std::unique_ptr<kiss_fft_cpx[]> complex_input_,complex_output_;
};

void KissPlan::prepare_buffers() {
    if(request_.transform==FourierBackendTransform::RealForward){
        real_input_=std::make_unique<float[]>(request_.samples);
        complex_output_=std::make_unique<kiss_fft_cpx[]>(request_.samples/2+1);
    }else if(request_.transform==FourierBackendTransform::RealInverse){
        complex_input_=std::make_unique<kiss_fft_cpx[]>(request_.samples/2+1);
        real_output_=std::make_unique<float[]>(request_.samples);
    }else{
        complex_input_=std::make_unique<kiss_fft_cpx[]>(request_.samples);
        complex_output_=std::make_unique<kiss_fft_cpx[]>(request_.samples);
    }
}
bool KissPlan::prepare() {
    plan_.reset(static_cast<std::byte*>(::operator new(sizes_.plan,std::align_val_t{alignof(std::max_align_t)})));
    auto bytes=sizes_.plan;
    if(!configure(request_,plan_.get(),bytes))return false;
    prepare_buffers();
    return true;
}
void KissPlan::load(std::span<const float> input) noexcept {
    if(real_input_){std::copy(input.begin(),input.end(),real_input_.get());return;}
    for(std::size_t i=0;i<input.size()/2;++i)complex_input_[i]={input[2*i],input[2*i+1]};
}
void KissPlan::execute() noexcept {
    if(request_.transform==FourierBackendTransform::RealForward)
        kiss_fftr(reinterpret_cast<kiss_fftr_cfg>(plan_.get()),real_input_.get(),complex_output_.get());
    else if(request_.transform==FourierBackendTransform::RealInverse)
        kiss_fftri(reinterpret_cast<kiss_fftr_cfg>(plan_.get()),complex_input_.get(),real_output_.get());
    else kiss_fft(reinterpret_cast<kiss_fft_cfg>(plan_.get()),complex_input_.get(),complex_output_.get());
}
void KissPlan::normalize() noexcept {
    if(!inverse_transform(request_.transform))return;
    const float divisor=float(request_.samples);
    if(real_output_)for(std::size_t i=0;i<request_.samples;++i)real_output_[i]/=divisor;
    else for(std::size_t i=0;i<request_.samples;++i){complex_output_[i].r/=divisor;complex_output_[i].i/=divisor;}
}
bool KissPlan::finite() const noexcept {
    if(real_output_)return std::all_of(real_output_.get(),real_output_.get()+sizes_.output,[](float v){return std::isfinite(v);});
    return std::all_of(complex_output_.get(),complex_output_.get()+sizes_.output/2,
        [](kiss_fft_cpx v){return std::isfinite(v.r) && std::isfinite(v.i);});
}
void KissPlan::publish(std::span<float> output) const noexcept {
    if(real_output_){std::copy_n(real_output_.get(),output.size(),output.begin());return;}
    for(std::size_t i=0;i<output.size()/2;++i){output[2*i]=complex_output_[i].r;output[2*i+1]=complex_output_[i].i;}
}
bool KissPlan::process(std::span<const float> input,std::span<float> output,bool ieee) noexcept {
    const auto valid=ieee?fourier_backend_call_buffers_valid(request_,input,output):fourier_backend_call_valid(request_,input,output);
    if(!valid)return false;
    load(input);
    execute();
    normalize();
    if(!ieee && !finite())return false;
    publish(output);
    return true;
}

template<class Interface> class Backend final:public Interface {
    static constexpr bool native=std::is_same_v<Interface,NativeFourierBackend>;
public:
    Backend(FourierBackendRequest request,Shape sizes):plan_(request,sizes) {}
    static bool storage(FourierBackendRequest,Shape,FourierBackendResources&) noexcept;
    static std::unique_ptr<Backend> make(FourierBackendRequest request,Shape sizes) {
        auto result=std::make_unique<Backend>(request,sizes);
        if(!result->plan_.prepare())return {};
        return result;
    }
    bool process(std::span<const float> input,std::span<float> output) noexcept override {
        return plan_.process(input,output,false);
    }
    bool process_ieee(std::span<const float> input,std::span<float> output) noexcept override {
        if constexpr(native)return plan_.process(input,output,true);
        return false;
    }
    FourierBackendResources resources() const noexcept override {
        FourierBackendResources result;
        storage(plan_.request(),plan_.sizes(),result);
        return result;
    }
    std::unique_ptr<FourierBackend> clone() const override {return make(plan_.request(),plan_.sizes());}
private:
    KissPlan plan_;
};
template<class Interface>
bool Backend<Interface>::storage(FourierBackendRequest request,Shape s,FourierBackendResources& output) noexcept {
    using namespace prepared_storage;
    auto bytes=sizeof(Backend);
    if(!add_bytes(bytes,s.plan) || !add_array(bytes,s.input,sizeof(float)) || !add_array(bytes,s.output,sizeof(float)))return false;
    // KISS recursion is bounded by bit_width(N); its generic butterfly scratch is plan-owned.
    const auto stack=native?std::size_t(std::bit_width(request.samples)+4)*1024:16384;
    output={bytes,bytes,0,stack};
    return true;
}
template<class Interface>
bool query(FourierBackendRequest request,std::size_t maximum,FourierBackendResources& output) noexcept {
    Shape sizes;
    return shape(request,maximum,sizes) && Backend<Interface>::storage(request,sizes,output);
}
template<class Interface>
std::unique_ptr<Backend<Interface>> prepare(FourierBackendRequest request,std::size_t maximum) {
    Shape sizes;
    FourierBackendResources bound;
    if(!shape(request,maximum,sizes) || !Backend<Interface>::storage(request,sizes,bound))return {};
    return Backend<Interface>::make(request,sizes);
}

class Factory final:public FourierBackendFactory {
    static constexpr auto maximum=std::min(max_fft_samples,std::size_t(16384));
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    const char* id() const noexcept override {return "kiss_fft130_float32";}
    bool query(FourierBackendRequest request,FourierBackendResources& output) const noexcept override {
        return desktop_fourier::query<FourierBackend>(request,maximum,output);
    }
    std::unique_ptr<FourierBackend> prepare(FourierBackendRequest request) const override {
        return desktop_fourier::prepare<FourierBackend>(request,maximum);
    }
};
class NativeFactory final:public mir_fourier::NativeFourierBackendFactory {
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    explicit NativeFactory(std::size_t maximum):maximum_(maximum) {}
    const char* id() const noexcept override {return "mir_kiss_fft130_native_float32";}
    bool query(FourierBackendRequest request,FourierBackendResources& output) const noexcept override {
        return desktop_fourier::query<NativeFourierBackend>(request,maximum_,output);
    }
    std::unique_ptr<NativeFourierBackend> prepare_native(FourierBackendRequest request) const override {
        return desktop_fourier::prepare<NativeFourierBackend>(request,maximum_);
    }
private:
    std::size_t maximum_;
};
}
const dsp_kernels::FourierBackendFactory& kiss_backend_factory() noexcept {
    static const Factory factory;
    return factory;
}
std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> make_native_kiss_backend(std::size_t maximum_samples) {
    if(!maximum_samples || maximum_samples>INT_MAX)return {};
    return std::make_shared<NativeFactory>(maximum_samples);
}
}
