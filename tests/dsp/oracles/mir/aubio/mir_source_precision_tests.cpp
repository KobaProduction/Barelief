// SPDX-License-Identifier: MIT
#include <rhythm_reference_ports/pcm_onset_sequence.h>
#include <mir_classical_ports/aubio/fourier.h>
#include <mir_classical_ports/aubio/spectral.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <windows.h>
extern "C" {
#include "types.h"
#include "fvec.h"
#include "cvec.h"
#include "spectral/phasevoc.h"
#include "spectral/specdesc.h"
#include "lvec.h"
#include "temporal/filter.h"
#include "onset/onset.h"
}
#include "mir_source_registered_paths.h"
#ifdef MIR_AUBIO_SOURCE_PREPARED_ROUTES
#include "mir_source_prepared_peer.h"
#endif
namespace {std::size_t allocations=0;}
void* operator new(std::size_t count){++allocations;if(auto* p=std::malloc(count?count:1))return p;throw std::bad_alloc();}
void operator delete(void* p) noexcept{std::free(p);}
void operator delete(void* p,std::size_t) noexcept{std::free(p);}
namespace {
void check(bool value,int line){if(!value){std::fprintf(stderr,"source precision check %d\n",line);std::exit(1);}}
#define CHECK(x) check(bool(x),__LINE__)
struct Api {
    HMODULE library;
    explicit Api(const char* path):library(LoadLibraryA(path)){CHECK(library);}
    ~Api(){FreeLibrary(library);}
    template<class T> T load(const char* name){const auto symbol=GetProcAddress(library,name);CHECK(symbol);return reinterpret_cast<T>(symbol);}
};
void exact(std::span<const float> expected,std::span<const float> actual){
    CHECK(expected.size()==actual.size());
    for(std::size_t i=0;i<expected.size();++i)CHECK(std::bit_cast<std::uint32_t>(expected[i])==std::bit_cast<std::uint32_t>(actual[i]));
}
void block(Api& api,aubio_filter_t* original,dsp_kernels::PreparedRecursiveFilter64& native,dsp_kernels::PreparedRecursiveFilter64& copy,unsigned index) {
    const auto process=api.load<decltype(&aubio_filter_do)>("aubio_filter_do");
    std::array<float,127> expected,actual,cloned;
    for(std::size_t i=0;i<expected.size();++i)expected[i]=float(std::sin(double(index*127+i)*.193)*1.37+std::cos(double(i)*.29)*.001);
    actual=expected;cloned=expected;fvec_t frame{unsigned(expected.size()),expected.data()};process(original,&frame);
    const auto before=allocations;
    CHECK(native.process_ieee(actual,actual) && copy.process_ieee(cloned,cloned));CHECK(allocations==before);
    exact(expected,actual);exact(actual,cloned);
}
void double_filter(Api& api) {
    static_assert(sizeof(lsmp_t)==sizeof(double));
    const auto create=api.load<decltype(&new_aubio_filter)>("new_aubio_filter");const auto destroy=api.load<decltype(&del_aubio_filter)>("del_aubio_filter");
    const auto feedforward=api.load<decltype(&aubio_filter_get_feedforward)>("aubio_filter_get_feedforward");const auto feedback=api.load<decltype(&aubio_filter_get_feedback)>("aubio_filter_get_feedback");
    auto* original=create(3);CHECK(original);
    const std::array<double,3> b{.15998789,.31997577,.15998789},a{1.,.23484048,0.};
    std::copy(b.begin(),b.end(),feedforward(original)->data);std::copy(a.begin(),a.end(),feedback(original)->data);
    dsp_kernels::PreparedRecursiveFilter64 native,copy;CHECK(native.prepare(b,a,2.e-42) && copy.prepare(b,a,2.e-42));
    std::size_t bound=0;CHECK(native.storage_bytes(3,3,bound) && native.workspace_bytes()<=bound);
    for(unsigned index=0;index<4;++index){const auto before=allocations;CHECK(copy.copy_state_from(native) && allocations==before);block(api,original,native,copy,index);}
    dsp_kernels::PreparedRecursiveFilter64 mismatch;const std::array<double,1> identity{1};CHECK(mismatch.prepare(identity,identity));
    const auto state=std::vector<double>(native.state().begin(),native.state().end());const auto before=allocations;
    CHECK(!native.copy_state_from(mismatch) && allocations==before);CHECK(std::equal(state.begin(),state.end(),native.state().begin()));
    destroy(original);
}
void same(float expected,float actual,const char* name,unsigned frame,const char* lane){
    CHECK(std::isfinite(expected) && std::isfinite(actual));
    const bool matched=std::abs(expected-actual)<=2e-6f+1e-5f*std::abs(expected);
    if(!matched)std::fprintf(stderr,"%s frame%u %s expected%.9g actual%.9g\n",name,frame,lane,expected,actual);
    CHECK(matched);
}
void onset(Api& api,const char* name,rhythm_reference_ports::OnsetRecipe method,rhythm_reference_ports::SourceOnsetDescriptorCallback callback=nullptr){
    const auto create=api.load<decltype(&new_aubio_onset)>("new_aubio_onset");const auto destroy=api.load<decltype(&del_aubio_onset)>("del_aubio_onset");
    const auto process=api.load<decltype(&aubio_onset_do)>("aubio_onset_do");const auto last=api.load<decltype(&aubio_onset_get_last)>("aubio_onset_get_last");
    const auto descriptor=api.load<decltype(&aubio_onset_get_descriptor)>("aubio_onset_get_descriptor");const auto reset=api.load<decltype(&aubio_onset_reset)>("aubio_onset_reset");
    auto* original=create(name,512,128,44100);CHECK(original);auto factory=mir_classical_ports::aubio::make_ooura_backend(512);
    rhythm_reference_ports::PcmOnsetSequenceConfig config;config.method=method;config.spectrum.window_samples=512;config.spectrum.hop_samples=128;config.sample_rate=44100;config.source_descriptor=callback;
    rhythm_reference_ports::PreparedPcmOnsetSequence native;CHECK(native.prepare_source(config,factory.get()));
    CHECK(last(original)==native.last_onset_sample_source());
    std::array<float,128> samples{};float expected=0;fvec_t input{128,samples.data()},output{1,&expected};
    for(unsigned frame=0;frame<32;++frame){
        for(unsigned i=0;i<128;++i)samples[i]=frame%7==0?float(std::sin(double(frame*128+i)*.137)):0.f;
        if(frame==16){reset(original);native.reset();CHECK(last(original)==native.last_onset_sample_source());}
        process(original,&input,&output);rhythm_reference_ports::PcmOnsetObservation observed;
        CHECK(native.process_hop_source(samples,observed));CHECK((expected>0)==observed.onset.detected);
        same(expected,observed.onset.peak_position,name,frame,"peak");same(descriptor(original),observed.descriptor,name,frame,"descriptor");
        CHECK(last(original)==native.last_onset_sample_source());
    }
    destroy(original);
}
void spectrum(Api& api){
    const auto create=api.load<decltype(&new_aubio_pvoc)>("new_aubio_pvoc");const auto destroy=api.load<decltype(&del_aubio_pvoc)>("del_aubio_pvoc");
    const auto process=api.load<decltype(&aubio_pvoc_do)>("aubio_pvoc_do");const auto desc_create=api.load<decltype(&new_aubio_specdesc)>("new_aubio_specdesc");
    const auto desc_process=api.load<decltype(&aubio_specdesc_do)>("aubio_specdesc_do");const auto desc_destroy=api.load<decltype(&del_aubio_specdesc)>("del_aubio_specdesc");
    auto* pvoc=create(512,128);auto* descriptor=desc_create("specdiff",512);CHECK(pvoc && descriptor);
    auto factory=mir_classical_ports::aubio::make_ooura_backend(512);rhythm_reference_ports::PreparedHopSpectrum native;rhythm_reference_ports::HopSpectrumConfig config;config.window_samples=512;config.hop_samples=128;
    CHECK(native.prepare_source(config,{},factory.get()));rhythm_reference_ports::PreparedOnsetDescriptor exact_input;CHECK(exact_input.prepare(257,rhythm_reference_ports::OnsetRecipe::SpectralDifference));
    std::array<float,128> pcm{};std::array<float,257> expected_magnitude{},expected_phase{},actual_magnitude{},actual_phase{};
    cvec_t expected_spectrum{257,expected_magnitude.data(),expected_phase.data()};fvec_t input{128,pcm.data()};float expected=0;fvec_t output{1,&expected};
    for(unsigned frame=0;frame<32;++frame){
        for(unsigned i=0;i<128;++i)pcm[i]=frame%7==0?float(std::sin(double(frame*128+i)*.137)):0.f;
        process(pvoc,&input,&expected_spectrum);CHECK(native.process_hop_source(pcm,actual_magnitude,actual_phase));
        desc_process(descriptor,&expected_spectrum,&output);float actual=0;CHECK(exact_input.process_source(expected_magnitude,expected_phase,actual));
        same(expected,actual,"specdiff-exact-polar-input",frame,"descriptor");
        if(frame==30){
            unsigned different=0;
            for(unsigned i=0;i<257;++i)if(expected_magnitude[i]!=actual_magnitude[i]){
                if(different<5)std::fprintf(stderr,"frame30 bin%u norm original%.9g native%.9g originalBits%08x nativeBits%08x\\n",i,expected_magnitude[i],actual_magnitude[i],std::bit_cast<unsigned>(expected_magnitude[i]),std::bit_cast<unsigned>(actual_magnitude[i]));++different;
            }
            std::fprintf(stderr,"frame30 exact-polar descriptor%.9g native%.9g magDifferent%u/257\\n",expected,actual,different);
        }
    }
    desc_destroy(descriptor);destroy(pvoc);
}
template<mir_classical_ports::aubio::SpectralStatistic Method>
bool source_statistic(std::span<const float> magnitude,std::span<const float>,float& output) noexcept {
    return mir_classical_ports::aubio::spectral_statistic(Method,magnitude,output);
}
void all_statistics(Api& api){
    using Statistic=mir_classical_ports::aubio::SpectralStatistic;
    const std::array names{"centroid","spread","skewness","kurtosis","slope","decrease","rolloff"};
    const std::array<rhythm_reference_ports::SourceOnsetDescriptorCallback,7> callbacks{
        source_statistic<Statistic::Centroid>,source_statistic<Statistic::Spread>,source_statistic<Statistic::Skewness>,
        source_statistic<Statistic::Kurtosis>,source_statistic<Statistic::Slope>,source_statistic<Statistic::Decrease>,source_statistic<Statistic::Rolloff>};
    for(unsigned method=0;method<names.size();++method)onset(api,names[method],rhythm_reference_ports::OnsetRecipe::Energy,callbacks[method]);
}
void all_onsets(Api& api){
    const std::array names{"energy","hfc","complex","phase","wphase","mkl","kl","specflux","specdiff"};
    for(unsigned method=0;method<names.size();++method)onset(api,names[method],rhythm_reference_ports::OnsetRecipe(method));
}
void registered_mode(Api& api,std::string_view mode){
    if(mode=="registered" || mode=="registered-statistics"){
        source_registered::run(api,mode=="registered-statistics");
        return;
    }
#ifdef MIR_AUBIO_SOURCE_PREPARED_ROUTES
    if(mode=="prepared-routes" || mode=="prepared-full-onset-ports"){
        source_registered::PreparedPeer peer(allocations);
        source_registered::prepared_routes(api,peer,mode=="prepared-full-onset-ports");
        return;
    }
#endif
    CHECK(mode=="spectrum");
    spectrum(api);
}
}
int main(int argc,char** argv){
    CHECK(argc==2 || argc==3);
    Api api(argv[1]);
    if(argc==3){registered_mode(api,argv[2]);return 0;}
    double_filter(api);
    all_onsets(api);
    all_statistics(api);
    std::puts("Source Double coefficients/state bitwise508samples with noalloc copy/process;9+7fullonset recipes x32hops sourceOoura reset/exactpresence/UInt32get_last frozenF32budget PASS");
}
