// SPDX-License-Identifier: GPL-3.0-or-later
// Float32 RDFT from aubio ad5cf975; see vendor/aubio_ooura/PIN.json.
#include <mir_reference_ports/aubio_ooura.h>
#include <mir_reference_ports/detail/aubio_ooura_plan.h>
#include <dsp_kernels/dsp.h>
#include <dsp_kernels/prepared_storage.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <stdexcept>
#include <type_traits>
#include "ooura_backend_symbols.h"

extern "C" void aubio_ooura_rdft(int,int,float*,int*,float*);

namespace mir_fourier {
namespace {
std::size_t index_count(std::size_t samples) noexcept {
    // aubio's conservative bit-reversal scratch count.
    return 3+std::size_t(std::sqrt(double(samples)));
}
std::size_t checked_size(std::size_t samples) {
    std::size_t bytes=0;
    if(!detail::AubioOouraPlan::required_bytes(samples,bytes))
        throw std::invalid_argument("Unsupported aubio Ooura plan size");
    return samples;
}
}

namespace detail {
bool AubioOouraPlan::required_bytes(std::size_t samples,std::size_t& output) noexcept {
    using namespace dsp_kernels::prepared_storage;
    if(samples<2 || samples>INT_MAX || !std::has_single_bit(samples))return false;
    std::size_t bytes=sizeof(AubioOouraPlan);
    if(!add_array(bytes,samples,sizeof(float)) || !add_array(bytes,samples/2,sizeof(float)) ||
       !add_array(bytes,index_count(samples),sizeof(int)))return false;
    output=bytes;
    return true;
}
AubioOouraPlan::AubioOouraPlan(std::size_t samples):
    samples_(checked_size(samples)),data_(std::make_unique<float[]>(samples_)),
    tables_(std::make_unique<float[]>(samples_/2)),indices_(std::make_unique<int[]>(index_count(samples_))) {
    // Both RDFT tables are materialized on zero data during preparation.
    rdft(1);
}
std::size_t AubioOouraPlan::owned_bytes() const noexcept {
    std::size_t bytes=0;
    required_bytes(samples_,bytes);
    return bytes;
}
void AubioOouraPlan::rdft(int direction) noexcept {
    aubio_ooura_rdft(int(samples_),direction,data_.get(),indices_.get(),tables_.get());
}
bool AubioOouraPlan::forward(std::span<const float> input) noexcept {
    if(input.size()!=samples_)return false;
    std::copy(input.begin(),input.end(),data_.get());
    rdft(1);
    return true;
}
template<class Real,class Imag>
void AubioOouraPlan::load_spectrum(Real real,Imag imaginary) noexcept {
    data_[0]=real(0);
    data_[1]=real(samples_/2);
    for(std::size_t bin=1;bin<samples_/2;++bin){
        data_[2*bin]=real(bin);
        data_[2*bin+1]=-imaginary(bin);
    }
}
bool AubioOouraPlan::inverse_interleaved(std::span<const float> input) noexcept {
    if(input.size()!=samples_+2 || input[1]!=0 || input[samples_+1]!=0)return false;
    load_spectrum([&](std::size_t bin){return input[2*bin];},[&](std::size_t bin){return input[2*bin+1];});
    inverse();
    return true;
}
bool AubioOouraPlan::inverse_split(std::span<const float> input) noexcept {
    if(input.size()!=samples_)return false;
    load_spectrum([&](std::size_t bin){return input[bin];},[&](std::size_t bin){return input[samples_-bin];});
    inverse();
    return true;
}
void AubioOouraPlan::inverse() noexcept {
    rdft(-1);
    const float scale=float(2./double(samples_));
    for(auto& value:std::span<float>(data_.get(),samples_))value*=scale;
}
float AubioOouraPlan::real(std::size_t bin) const noexcept {
    if(bin==samples_/2)return data_[1];
    return data_[2*bin];
}
float AubioOouraPlan::imaginary(std::size_t bin) const noexcept {
    if(!bin || bin==samples_/2)return 0.f;
    return -data_[2*bin+1];
}
void AubioOouraPlan::write_interleaved(std::span<float> output) const noexcept {
    for(std::size_t bin=0;bin<=samples_/2;++bin){
        output[2*bin]=real(bin);
        output[2*bin+1]=imaginary(bin);
    }
}
void AubioOouraPlan::write_split(std::span<float> output) const noexcept {
    output[0]=real(0);
    output[samples_/2]=real(samples_/2);
    for(std::size_t bin=1;bin<samples_/2;++bin){
        output[bin]=real(bin);
        output[samples_-bin]=imaginary(bin);
    }
}
void AubioOouraPlan::write_time(std::span<float> output) const noexcept {
    std::copy_n(data_.get(),samples_,output.begin());
}
bool AubioOouraPlan::finite() const noexcept {
    return std::all_of(data_.get(),data_.get()+samples_,[](float value){return std::isfinite(value);});
}
}

namespace {
using namespace dsp_kernels;
using detail::AubioOouraPlan;
bool is_forward(FourierBackendRequest request) noexcept {
    return request.transform==FourierBackendTransform::RealForward;
}
bool is_real(FourierBackendRequest request) noexcept {
    return is_forward(request) || request.transform==FourierBackendTransform::RealInverse;
}
template<class Interface> class Backend final:public Interface {
    static constexpr bool native=std::is_same_v<Interface,NativeFourierBackend>;
public:
    explicit Backend(FourierBackendRequest request):request_(request),plan_(request.samples) {}
    static bool storage(FourierBackendRequest,std::size_t maximum,FourierBackendResources&) noexcept;
    static std::unique_ptr<Backend> make(FourierBackendRequest request,std::size_t maximum) {
        FourierBackendResources bound;
        if(!storage(request,maximum,bound))return {};
        return std::make_unique<Backend>(request);
    }
    bool process(std::span<const float> input,std::span<float> output) noexcept override {
        return execute(input,output,false);
    }
    bool process_ieee(std::span<const float> input,std::span<float> output) noexcept override {
        if constexpr(native)return execute(input,output,true);
        return false;
    }
    FourierBackendResources resources() const noexcept override {
        const auto bytes=sizeof(Backend)-sizeof(AubioOouraPlan)+plan_.owned_bytes();
        return {bytes,bytes,0,16384};
    }
    std::unique_ptr<FourierBackend> clone() const override {return std::make_unique<Backend>(request_);}
private:
    bool execute(std::span<const float>,std::span<float>,bool ieee) noexcept;
    FourierBackendRequest request_;
    AubioOouraPlan plan_;
};
template<class Interface>
bool Backend<Interface>::storage(FourierBackendRequest request,std::size_t maximum,FourierBackendResources& output) noexcept {
    std::size_t bytes=0;
    if(request.samples>maximum || !is_real(request) || !AubioOouraPlan::required_bytes(request.samples,bytes))return false;
    if(!prepared_storage::add_bytes(bytes,sizeof(Backend)-sizeof(AubioOouraPlan)))return false;
    output={bytes,bytes,0,16384};
    return true;
}
template<class Interface>
bool Backend<Interface>::execute(std::span<const float> input,std::span<float> output,bool ieee) noexcept {
    const auto valid=ieee?fourier_backend_call_buffers_valid(request_,input,output):fourier_backend_call_valid(request_,input,output);
    if(!valid)return false;
    const auto forward=is_forward(request_);
    if(!(forward?plan_.forward(input):plan_.inverse_interleaved(input)))return false;
    if(!ieee && !plan_.finite())return false;
    if(forward)plan_.write_interleaved(output);
    else plan_.write_time(output);
    return true;
}
class FiniteFactory final:public FourierBackendFactory {
    static constexpr auto maximum=std::min(max_fft_samples,std::size_t(16384));
public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    const char* id() const noexcept override {return "aubio_ooura_fft8g_float32";}
    bool query(FourierBackendRequest request,FourierBackendResources& output) const noexcept override {
        return Backend<FourierBackend>::storage(request,maximum,output);
    }
    std::unique_ptr<FourierBackend> prepare(FourierBackendRequest request) const override {
        return Backend<FourierBackend>::make(request,maximum);
    }
};
}

const char* AubioOouraBackendFactory::id() const noexcept {return "aubio-native-ooura-f32";}
bool AubioOouraBackendFactory::query(dsp_kernels::FourierBackendRequest request,
    dsp_kernels::FourierBackendResources& output) const noexcept {
    return Backend<NativeFourierBackend>::storage(request,maximum_,output);
}
std::unique_ptr<NativeFourierBackend> AubioOouraBackendFactory::prepare_native(dsp_kernels::FourierBackendRequest request) const {
    return Backend<NativeFourierBackend>::make(request,maximum_);
}
const dsp_kernels::FourierBackendFactory& finite_aubio_ooura_backend_factory() noexcept {
    static const FiniteFactory factory;
    return factory;
}
}
