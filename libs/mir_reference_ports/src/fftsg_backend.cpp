// SPDX-License-Identifier: Zlib
// Real Double FFTSG from LibXtract @92721a48; original C and pin in vendor.
#include <mir_reference_ports/fftsg_backend.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>

extern "C" void barelief_xtract_ooura_rdft(int,int,double*,int*,double*);

namespace mir_fourier {
namespace {
using namespace dsp_kernels;
std::size_t index_count(std::size_t size) noexcept {
    return 2+std::size_t(std::sqrt(double(size/2)));
}
std::size_t table_count(std::size_t size) noexcept {return (size/2)*5/4;}
bool admitted(FourierBackendRequest request) noexcept {
    return request.transform==FourierBackendTransform::RealForward && request.samples>=2 &&
        request.samples<=INT_MAX && std::has_single_bit(request.samples);
}
class Plan final:public FourierBackend {
    FourierBackendRequest request_;
    std::unique_ptr<int[]> indices_;
    std::unique_ptr<double[]> tables_,samples_;
public:
    explicit Plan(FourierBackendRequest request):
        request_(request),indices_(std::make_unique<int[]>(index_count(request.samples))),
        tables_(std::make_unique<double[]>(table_count(request.samples))),
        samples_(std::make_unique<double[]>(request.samples)) {transform();}
    static bool storage(FourierBackendRequest,FourierBackendResources&) noexcept;
    bool process(std::span<const float>,std::span<float>) noexcept override {return false;}
    bool process(std::span<const double>,std::span<double>) noexcept override;
    bool supports_ieee64() const noexcept override {return true;}
    bool process_ieee(std::span<const double>,std::span<double>) noexcept override;
    FourierBackendResources resources() const noexcept override {
        FourierBackendResources output;
        storage(request_,output);
        return output;
    }
    std::unique_ptr<FourierBackend> clone() const override {return std::make_unique<Plan>(request_);}
private:
    void transform() noexcept;
    void calculate(std::span<const double>) noexcept;
    void publish(std::span<double>) const noexcept;
};
bool Plan::storage(FourierBackendRequest request,FourierBackendResources& output) noexcept {
    using namespace prepared_storage;
    if(!admitted(request))return false;
    const auto n=request.samples;
    std::size_t bytes=sizeof(Plan);
    if(!add_array(bytes,index_count(n),sizeof(int)) || !add_array(bytes,table_count(n),sizeof(double)) ||
       !add_array(bytes,n,sizeof(double)))return false;
    output={bytes,bytes,0,16384};
    return true;
}
void Plan::transform() noexcept {
    barelief_xtract_ooura_rdft(int(request_.samples),1,samples_.get(),indices_.get(),tables_.get());
}
void Plan::calculate(std::span<const double> input) noexcept {
    std::copy(input.begin(),input.end(),samples_.get());
    transform();
}
void Plan::publish(std::span<double> output) const noexcept {
    const auto n=request_.samples;
    output[0]=samples_[0];output[1]=0.;
    output[n]=samples_[1];output[n+1]=0.;
    for(std::size_t k=1;k<n/2;++k){
        output[2*k]=samples_[2*k];output[2*k+1]=-samples_[2*k+1];
    }
}
bool Plan::process(std::span<const double> input,std::span<double> output) noexcept {
    if(!fourier_backend_call_valid(request_,input,output))return false;
    calculate(input);
    if(!std::all_of(samples_.get(),samples_.get()+request_.samples,[](double x){return std::isfinite(x);}))return false;
    publish(output);
    return true;
}
bool Plan::process_ieee(std::span<const double> input,std::span<double> output) noexcept {
    if(!fourier_backend_call_buffers_valid(request_,input,output))return false;
    calculate(input);
    publish(output);
    return true;
}
class Factory final:public FourierBackendFactory {
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    const char* id() const noexcept override {return "libxtract_fftsg_float64";}
    bool query(FourierBackendRequest,FourierBackendResources&) const noexcept override {return false;}
    std::unique_ptr<FourierBackend> prepare(FourierBackendRequest) const override {return {};}
    bool query64(FourierBackendRequest request,FourierBackendResources& output) const noexcept override {
        return Plan::storage(request,output);
    }
    std::unique_ptr<FourierBackend> prepare64(FourierBackendRequest request) const override {
        FourierBackendResources bound;
        if(!Plan::storage(request,bound))return {};
        return std::make_unique<Plan>(request);
    }
};
}
const dsp_kernels::FourierBackendFactory& fftsg64_backend_factory() noexcept {
    static const Factory factory;
    return factory;
}
}
