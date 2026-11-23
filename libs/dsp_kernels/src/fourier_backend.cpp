#include <dsp_kernels/fourier_backend.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <exception>
#include <limits>
#include <new>
#include <utility>
#include <cstring>

namespace dsp_kernels {
namespace {
bool real_transform(FourierBackendTransform kind) noexcept {
    return kind==FourierBackendTransform::RealForward || kind==FourierBackendTransform::RealInverse;
}
template<class T> bool disjoint(std::span<const T> input,std::span<T> output) noexcept {
    const std::less<const T*> before;
    return !before(input.data(),output.data()+output.size()) || !before(output.data(),input.data()+input.size());
}
bool admitted(FourierBackendResources actual,FourierBackendResources bound) noexcept {
    return actual.cold_peak_bytes>=actual.owned_bytes && actual.owned_bytes<=bound.owned_bytes && actual.cold_peak_bytes<=bound.cold_peak_bytes &&
        actual.shared_bytes<=bound.shared_bytes && actual.hot_stack_bytes<=bound.hot_stack_bytes;
}
std::size_t identity_bytes(const char* id) noexcept {return id && *id?std::strlen(id)+1:0;}
std::unique_ptr<char[]> copy_identity(const char* id,std::size_t bytes) {
    if(!bytes)return {};
    auto result=std::make_unique<char[]>(bytes);std::copy_n(id,bytes,result.get());return result;
}
bool charge_identity(FourierBackendResources& resources,std::size_t bytes) noexcept {
    const auto maximum=std::numeric_limits<std::size_t>::max();
    if(bytes>maximum-resources.owned_bytes || bytes>maximum-resources.cold_peak_bytes)return false;
    resources.owned_bytes+=bytes;resources.cold_peak_bytes+=bytes;return true;
}
[[noreturn]] void clone_failed() {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    throw std::bad_alloc();
#else
    std::terminate();
#endif
}
}
bool fourier_backend_sizes(FourierBackendRequest request,std::size_t& input,std::size_t& output) noexcept {
    const auto n=request.samples;
    if(!n || n>(std::numeric_limits<std::size_t>::max()-2)/2 ||
       unsigned(request.transform)>unsigned(FourierBackendTransform::ComplexInverse))return false;
    const bool real=real_transform(request.transform);
    if(request.real_packing==FourierRealPacking::EvenHalfSpectrum){
        if(real && (n<2 || n%2))return false;
    }else if(!real || request.real_packing!=FourierRealPacking::FlexibleHalfSpectrum)return false;
    input=real?n:2*n;output=real?2*(n/2+1):2*n;
    if(request.transform==FourierBackendTransform::RealInverse)std::swap(input,output);
    return true;
}
namespace {
template<class T>
bool valid_buffers(FourierBackendRequest request,std::span<const T> input,std::span<T> output) noexcept {
    std::size_t in=0,out=0;
    return fourier_backend_sizes(request,in,out) && input.size()==in && output.size()==out && disjoint(input,output);
}
template<class T>
bool valid_call(FourierBackendRequest request,std::span<const T> input,std::span<T> output) noexcept {
    if(!valid_buffers(request,input,output))return false;
    if(!std::all_of(input.begin(),input.end(),[](T value){return std::isfinite(value);}))return false;
    return request.transform!=FourierBackendTransform::RealInverse ||
        (input[1]==0 && (request.samples%2 || input.back()==0));
}
}
bool fourier_backend_call_buffers_valid(FourierBackendRequest request,std::span<const float> input,std::span<float> output) noexcept {
    return valid_buffers(request,input,output);
}
bool fourier_backend_call_buffers_valid(FourierBackendRequest request,std::span<const double> input,std::span<double> output) noexcept {
    return valid_buffers(request,input,output);
}
bool fourier_backend_call_valid(FourierBackendRequest request,std::span<const float> input,std::span<float> output) noexcept {
    return valid_call(request,input,output);
}
bool fourier_backend_call_valid(FourierBackendRequest request,std::span<const double> input,std::span<double> output) noexcept {
    return valid_call(request,input,output);
}
PreparedFourierBackend::PreparedFourierBackend(const PreparedFourierBackend& other) {
    if(other.backend_){
        backend_=other.backend_->clone();if(!backend_)clone_failed();
        profile_id_=copy_identity(other.profile_id_.get(),other.profile_id_bytes_);
        profile_id_bytes_=other.profile_id_bytes_;request_=other.request_;float64_=other.float64_;
    }
}
PreparedFourierBackend& PreparedFourierBackend::operator=(const PreparedFourierBackend& other) {
    if(this!=&other){PreparedFourierBackend next(other);*this=std::move(next);}return *this;
}
bool PreparedFourierBackend::query(FourierBackendRequest request,const FourierBackendFactory& factory,FourierBackendResources& output) noexcept {
    return query_precision(request,factory,false,output);
}
bool PreparedFourierBackend::query64(FourierBackendRequest request,const FourierBackendFactory& factory,FourierBackendResources& output) noexcept {
    return query_precision(request,factory,true,output);
}
bool PreparedFourierBackend::query_precision(FourierBackendRequest request,const FourierBackendFactory& factory,
    bool float64,FourierBackendResources& output) noexcept {
    std::size_t input=0,result=0;
    if(!fourier_backend_sizes(request,input,result))return false;
    FourierBackendResources resources;
    const bool supported=float64?factory.query64(request,resources):factory.query(request,resources);
    if(!supported || resources.cold_peak_bytes<resources.owned_bytes || !charge_identity(resources,identity_bytes(factory.id())))return false;
    output=resources;return true;
}
void PreparedFourierBackend::clear() noexcept {
    backend_.reset();profile_id_.reset();profile_id_bytes_=0;request_={};float64_=false;
}
bool PreparedFourierBackend::configure(FourierBackendRequest request,const FourierBackendFactory& factory,
    bool float64,FourierBackendResources bound) {
    const auto* name=factory.id();const auto bytes=identity_bytes(name);
    auto candidate=float64?factory.prepare64(request):factory.prepare(request);
    if(!candidate)return false;
    auto actual=candidate->resources();if(!charge_identity(actual,bytes) || !admitted(actual,bound))return false;
    auto identity=copy_identity(name,bytes);
    backend_=std::move(candidate);profile_id_=std::move(identity);profile_id_bytes_=bytes;
    request_=request;float64_=float64;return true;
}
bool PreparedFourierBackend::prepare(FourierBackendRequest request,const FourierBackendFactory& factory) {
    return prepare_precision(request,factory,false);
}
bool PreparedFourierBackend::prepare64(FourierBackendRequest request,const FourierBackendFactory& factory) {
    return prepare_precision(request,factory,true);
}
bool PreparedFourierBackend::prepare_precision(FourierBackendRequest request,const FourierBackendFactory& factory,bool float64) {
    clear();FourierBackendResources bound;
    return query_precision(request,factory,float64,bound) && configure(request,factory,float64,bound);
}
bool PreparedFourierBackend::state_compatible(const PreparedFourierBackend& other) const noexcept {
    if(ready()!=other.ready())return false;
    if(!ready())return true;
    return request_==other.request_ && float64_==other.float64_ && !profile_id().empty() &&
        profile_id()==other.profile_id() && supports_ieee()==other.supports_ieee() && supports_ieee64()==other.supports_ieee64();
}
bool PreparedFourierBackend::process(std::span<const float> input,std::span<float> output) noexcept {
    return backend_ && !float64_ && backend_->process(input,output);
}
bool PreparedFourierBackend::process_split(std::span<const float> real,std::span<const float> imaginary,
    std::span<float> staging,std::span<float> output) noexcept {
    if(!backend_ || float64_ || real_transform(request_.transform) || real.size()!=request_.samples ||
        (!imaginary.empty() && imaginary.size()!=real.size()))return false;
    if(!fourier_backend_call_buffers_valid(request_,staging,output) || !disjoint(real,staging) ||
        (!imaginary.empty() && !disjoint(imaginary,staging)))return false;
    for(std::size_t i=0;i<real.size();++i){
        staging[2*i]=real[i];
        staging[2*i+1]=imaginary.empty()?0.f:imaginary[i];
    }
    return backend_->process(staging,output);
}
bool PreparedFourierBackend::process(std::span<const double> input,std::span<double> output) noexcept {
    return backend_ && float64_ && backend_->process(input,output);
}
FourierBackendResources PreparedFourierBackend::resources() const noexcept {
    if(!backend_)return {};
    auto result=backend_->resources();
    if(!charge_identity(result,profile_id_bytes_)){
        const auto maximum=std::numeric_limits<std::size_t>::max();return {maximum,maximum,maximum,maximum};
    }
    return result;
}
}
